# Blackcoin Light-Wallet Integration & Staking Guide

**Last Updated:** 2026-12-16
**Audience:** Light-wallet developers (Coinomi, Electrum-BLK, custom clients) and ElectrumX operators.
**Reference implementation:** `blackcoin-more` v28.4.x (file references below are relative to that repository unless stated otherwise).

This document has two parts:

| Part | Scope | Status |
|---|---|---|
| **Phase 1** | Staking-reward detection, maturity, running totals, private watch-only tracking of a node's staking address | **Works today** with existing ElectrumX servers. No server or node changes needed. |
| **Phase 2** | Non-custodial staking from a desktop light client (kernel search + block signing on the client) | **Proposal.** Needs new ElectrumX methods that do not exist yet (see Section 7). |

> Every rule below was checked against `blackcoin-more` v28.4.x source. Items marked *(estimate)* or *(recommendation)* are not protocol rules.

---

## 1. Network Reference (Mainnet)

| Parameter | Value | Source |
|---|---|---|
| SLIP-44 coin type | `10` | `src/wallet/walletutil.cpp` |
| BIP32 extended key prefixes | `xpub` `0x0488B21E` / `xprv` `0x0488ADE4` (used for all script types) | `src/kernel/chainparams.cpp` |
| Base58 P2PKH / P2SH / WIF prefixes | `25` (`B…`) / `85` (`b…`) / `153` (`P…` compressed, `6…` uncompressed) | `src/kernel/chainparams.cpp` |
| Bech32 / Bech32m HRP | `blk` (`blk1q…` / `blk1p…`) | `src/kernel/chainparams.cpp` |
| PoS subsidy | `1.5 BLK` (`150,000,000` sat) + fees of included txs | `GetProofOfStakeSubsidy()`, `src/validation.cpp` |
| Target block spacing | `64 s` | `nTargetSpacing` |
| Stake timestamp granularity | `16 s` (`nStakeTimestampMask = 0xf`) | `src/kernel/chainparams.cpp` |
| Maturity (coinbase, coinstake, and stake inputs) | `500` blocks mainnet, `10` testnet | `nCoinbaseMaturity` |
| Max reorg depth | `500` blocks | `nMaxReorganizationDepth` |
| Minimum relay/protocol fee | `100,000 sat/kvB` (`0.001 BLK/kvB`), minimum `10,000 sat` (`0.0001 BLK`) per tx | `src/validation.h`, `src/consensus/tx_verify.cpp` |
| SegWit | Active since height `5,805,000` | checkpoints |
| `OP_RETURN` SignKey staking | Active since height `5,930,110` | checkpoints |
| Taproot | **Locked in** at height `6,150,000`; activates at **`6,165,000`** (BIP9 bit 2, 15,000-block window, 80% threshold) | `src/kernel/chainparams.cpp`, live `getdeploymentinfo` |
| Public ElectrumX servers | `electrum1.blackcoin.nl` t10001/s10002, `electrum2…` t20001/s20002, `electrum3…` t30001/s30002 (testnet: t10011/s10012, t20011/s20012, t30011/s30012); Electrum protocol up to **1.6** | `electrumx-blk` `coins.py` |

> [!IMPORTANT]
> **Blackcoin header time rule:** since Protocol V2, `GetMedianTimePast()` returns the **previous block's own timestamp**, not an 11-block median (`src/chain.h:312-316`). Any rule that says "greater than MTP" means "greater than the tip block's `nTime`".

### Extended-key note (Coinomi ↔ Electrum-BLK)
- `blackcoin-more` descriptors and Coinomi use the standard `xpub` prefix for every path (`m/44'/10'/0'`, `m/49'/10'/0'`, `m/84'/10'/0'`, `m/86'/10'/0'`).
- Electrum-BLK uses SLIP-132 prefixes (`zpub`/`Zpub` for native SegWit `p2wpkh`/`p2wsh`, `ypub`/`Ypub` for wrapped SegWit `p2wpkh-p2sh`/`p2wsh-p2sh`, `xpub` for legacy; testnet `vpub`/`Vpub`, `upub`/`Upub`, `tpub`). Same keys, different encoding. Convert prefixes when importing between wallets.
- Electrum-BLK allows both native SegWit (`p2wpkh`, default) and wrapped SegWit (`p2wpkh-p2sh` / `p2wsh-p2sh`) for normal wallets; only the four single-key types below are staked by `blackcoin-more`.

### Address types and staking

| Type | Prefix | `blackcoin-more` wallet stakes it? | Notes |
|---|---|---|---|
| Native SegWit P2WPKH | `blk1q…` (42 chars) | **Yes** | Default (`BECH32`) and recommended for staking addresses |
| Legacy P2PKH | `B…` | **Yes** | v28.4 keeps rewards on P2PKH. **v26.2 converts P2PKH kernels to P2PK**, so watch-only tracking of a `B…` address stops seeing those funds after they stake on v26.2 |
| Legacy P2PK | (no address) | **Yes** | v28.4 upgrades rewards to P2PKH of the same key (`src/wallet/staking.cpp:352-355`); v26.2 keeps them P2PK |
| Taproot P2TR | `blk1p…` (62 chars) | **Yes** (descriptor wallets) | Safe once Taproot activates at height `6,165,000`. Legacy wallets cannot generate `bech32m`; v26.2 blocks `getnewaddress "" bech32m` |
| Wrapped SegWit P2SH-P2WPKH | `b…` | **No** | Not a protocol limit: `CreateCoinStake()` only selects the four single-key types above (`src/wallet/staking.cpp:324`). Hidden in `blackcoin-more` Qt Receive dialog |
| Script-hash P2SH / P2WSH | `b…` / `blk1q…` (62 chars) | **No** | Not selected by `CreateCoinStake()` (`src/wallet/staking.cpp:324`). Note P2WSH shares the `blk1q…` prefix with P2WPKH (62 vs 42 chars) |

---

## 2. Phase 1: Reward Detection, Maturity, Running Totals (Works Today)

### 2.1 Transaction parsing (needed even for plain sends)

Blackcoin has two transaction formats (`src/primitives/transaction.h:232-302`):

```text
version < 2 (v1):  [version:4][nTime:4][ (0x00 0x01 if witness) ][vin][vout][ (witness) ][nLockTime:4]
version >= 2 (v2): [version:4]          [ (0x00 0x01 if witness) ][vin][vout][ (witness) ][nLockTime:4]
```

- `nTime` exists **only** in v1 transactions, is an **unsigned** `uint32` (LE), and sits **before** the SegWit marker/flag.
- The version check is **signed** (`(int32_t)version < 2`).
- **Sighash rule:** for v1 transactions (`(int32_t)version < 2`), `nTime` is also serialized immediately after `nVersion` inside **both** the legacy (`SigVersion::BASE`) and BIP143 SegWit v0 (`SigVersion::WITNESS_V0`) sighash preimages. For v2+ transactions (`version >= 2`), `nTime` is omitted from both.
- **Fee floor:** `blackcoin-more` enforces a minimum relay/protocol fee of `100,000 sat/kvB` and at least `10,000 sat` per transaction; light clients should clamp full-tx fee estimates to `>= 10,000 sat` (Electrum-BLK enforces `MIN_TX_FEE = 10,000` on full-tx estimates while keeping per-byte feerate calculations linear for coin selection).
- `electrumx-blk` (`DeserializerBlackcoinSegWit`) and Electrum-BLK (`transaction.py` + `script_interpreter.py`) implement these serialization, sighash, and fee rules.

### 2.2 Recognising a staking reward

Use the protocol definition, `CTransaction::IsCoinStake()` (`src/primitives/transaction.h:382-386`):

```text
is_coinstake(tx) :=
        len(tx.vin)  >= 1
    and not tx.vin[0].prevout.is_null()        # null = txid 00..00, index 0xffffffff
    and len(tx.vout) >= 2
    and tx.vout[0].value == 0
    and len(tx.vout[0].scriptPubKey) == 0
```

> [!WARNING]
> The `prevout.is_null()` check is **required**. A SegWit PoS **coinbase** also has an empty `vout[0]` plus a witness-commitment `vout[1]`, so without that check it would be misdetected as a coinstake.

Do **not** detect rewards by looking at `vout[1]`. Its contents changed over time:
- Older blocks: `vout[1]` is a P2PK output carrying the principal.
- Since height `5,930,110` (modern `blackcoin-more`): `vout[1]` is a 0-value `OP_RETURN <minter_pubkey> <4-byte nTime>` and the principal + reward are in `vout[2..]`.

### 2.3 Reward amount

```text
net_reward = sum(value of tx.vout paying the user's scripts)
           - sum(value of tx.vin spending the user's scripts)
```

Why this formula and not "1.5 BLK":
- The staker may **split** the output into two (`vout[2]` + `vout[3]`) above 500 BLK, and may **combine** extra small inputs of the same script (`src/wallet/staking.cpp:416-489`).
- Collected **fees** are added on top of 1.5 BLK.
- If the staker enabled `-donationpercentage`, an extra dev-fund output is added and the user's share is **less** than 1.5 BLK.
- The protocol only caps the total: `outputs − inputs ≤ 1.5 BLK + fees` (`src/validation.cpp:2469-2480`).

The client needs the parent transactions of the user's inputs to know input values. Electrum-style wallets already fetch these.

> [!NOTE]
> **Coinstake fee display:** because `sum(vout) > sum(vin)` for a coinstake, a naive `inputs − outputs` fee calculation produces a **negative** fee. Light clients should treat a coinstake's fee as `None` / `0` and display the positive net delta as the staking reward (Electrum-BLK does this in `wallet.py`).

### 2.4 Maturity

- **Protocol rule:** a coinbase or coinstake output can be spent once it has **500 confirmations** (`src/consensus/tx_verify.cpp:196`, `nSpendHeight − coin.nHeight ≥ 500`, with `nSpendHeight = tip + 1`).
- The `blackcoin-more` wallet is one block more conservative (`nCoinbaseMaturity + 1`, `src/wallet/wallet.cpp:3557`).
- UI recommendation: show coinstake outputs with `tx_height ≤ 0` or `< 500` confirmations as **Immature (n / 500)** and exclude them from the spendable balance until 500 confirmations.

### 2.5 Reorgs and orphaned stakes

- If a tracked coinstake leaves the main chain, it is gone permanently: coinstakes are never accepted into the mempool (`src/validation.cpp:808-810`), so it can't "re-confirm" later. Never offer or attempt to broadcast/rebroadcast a coinstake transaction.
- Remove it from running totals, or show it as **Orphaned**.
- Reorgs deeper than 500 blocks are rejected by nodes (and by `electrumx-blk` / Electrum-BLK via `REORG_LIMIT = 500` / `MAX_REORG_DEPTH = 500`).

### 2.6 Privacy for watch-only staking tracking

1. **Server side:** ElectrumX only sees **scripthashes** (`SHA256(scriptPubKey)`), never an `xpub`. Coinomi's **"Your Own Node"** setting (pointing at the user's own ElectrumX next to their staking node) keeps all queries off third-party servers. With a public server the operator can still link scripthashes queried from the same IP.
2. **On-chain:** staking necessarily reveals the staking UTXO's public key when the coinstake input is signed, and the reward goes back to the same script.

**Recommended UX:**
- Create a **dedicated staking address** (`blk1q…`) on the user's `blackcoin-more` node.
- The user sends funds from Coinomi to it.
- Coinomi follows **only that single address** as watch-only. Never send the main Coinomi `xpub` to a server or import it into a staking node.
- Day-to-day receiving stays on fresh Coinomi HD addresses.

### 2.7 Cold staking / delegation

- Blackcoin has **no** delegation/cold-staking opcode today. The staking UTXO's spending key must be available to the staker.
- Note: the key that signs the **block** (`minter_pubkey` in `vout[1]`) does not have to be the key of the staked UTXO (see Section 5.3). That does not give delegation by itself, because the coinstake **input** still has to be signed by the UTXO owner.

---

## 3. Phase 2 Overview: Client-Side Staking (Proposal)

The client runs the kernel check locally (one SHA-256d over 76 bytes per mature UTXO per 16-second slot) and contacts the server only when it wins.

```text
[blackmored v28.4+] --(once per block)--> getblockheader(tip): "modifier"
        |
[ElectrumX + proposed staking methods]  caches tip modifier (+ optional mempool template)
        |
[Desktop light client]  every 16 s, locally:
        1. kernel hash for each mature UTXO
        2. on a win: build coinbase + coinstake (+ mempool txs), sign coinstake input,
           sign block hash, serialize block
        3. submit the raw block --> ElectrumX --> blackmored submitblock --> P2P
```

What the client can already compute from 80-byte headers (Electrum-BLK `blockchain.py:775-914` does this today):
- next PoS `nBits` (from the last two PoS headers; on hybrid testnet, walking back past interleaved PoW blocks),
- tip hash, height, timestamp.

> [!NOTE]
> **Header-verification subtleties for SPV clients:**
> - **Hash algorithm:** unpack `nVersion` as **signed `int32`**: `version > 6` hashes with `SHA-256d`, while `version <= 6` hashes with `Scrypt(1024, 1, 1)` (BIP9 versions like `0x20000000` are positive `int32 > 6`).
> - **V1 → V2 boundary (mainnet block `319,001`):** block `319,001` already has a V2 timestamp (`1407053632 > 1407053625`), but its `nBits` (`0x1d01e8de`) was calculated from pre-V2 parent `319,000` under `POS_LIMIT` (`2^236`), not `POS_LIMITV2` (`2^208`). Per-header ceiling validation must use `POS_LIMIT` (matching `HasValidProofOfWork()`), while `get_target()` enforces `POS_LIMITV2` using the **previous** block's timestamp.
> - **2016-block chunk checkpoints:** Electrum-style clients align chunk sync to `2016`-block boundaries (`(height + 1) % 2016 == 0`); milestone checkpoints between boundaries should be verified during chunk/header connection without advancing `max_checkpoint()` mid-chunk.

What it **cannot** compute from headers and must get from the server:
- **`nStakeModifier`.** For a PoS block it is `SHA256d(coinstake.vin[0].prevout.hash || previous modifier)` (`src/pos.cpp:33-41`, `src/validation.cpp:2508`), which needs block bodies. `blackcoin-more` v28.4 exposes it as `"modifier"` in `getblockheader` (`src/rpc/blockchain.cpp:197`). v26.2 does **not** emit it, so the server node must run v28.4+.
- **Mempool contents**, if the client wants to include transactions and earn fees.

*(Recommendation)* Phase 2 targets always-on desktop clients. Phones and hardware wallets are a poor fit: the key must stay unlocked and the client must react within each 16-second slot.

---

## 4. Kernel Check (Exact)

Source: `CheckStakeKernelHash()`, `src/pos.cpp:78-128`; called from `CheckProofOfStake()` (`src/pos.cpp:131-195`).

### 4.1 Inputs

| Field | Encoding in preimage | Where to get it |
|---|---|---|
| `nStakeModifier` | 32 bytes, internal byte order (`bytes.fromhex(rpc_hex)[::-1]`) | Tip block's `"modifier"` (server) |
| `blockFromTime` | `uint32` LE | **v1 UTXO:** the funding tx's own `nTime`. **v2+ UTXO:** timestamp of the block that confirmed it. See below. |
| `prevout.hash` | 32 bytes, internal byte order (`bytes.fromhex(txid)[::-1]`) | Local UTXO |
| `prevout.n` | `uint32` LE | Local UTXO |
| `nTimeTx` | `uint32` LE | Candidate block time (16-second-aligned) |
| `value` | integer satoshis (not hashed) | Local UTXO |
| `nBits` | compact target (not hashed) | Next PoS `nBits` |

> [!IMPORTANT]
> **`blockFromTime` rule:** the node uses `coin.nTime ? coin.nTime : blockFrom->nTime` (`src/pos.cpp:191`). `coin.nTime` is the funding transaction's `nTime` for v1 transactions and `0` for v2+ (`src/coins.cpp:126-128`). Using the block timestamp for a v1 UTXO produces a different hash, and the block is rejected with `stake-check-kernel-failed`.

### 4.2 Reference code (Python; port directly to TS/Rust/Go)

```python
import hashlib, struct

U256 = (1 << 256) - 1

def sha256d(b: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()

def compact_to_target(nbits: int) -> int:
    size = nbits >> 24
    word = nbits & 0x007fffff
    return word >> (8 * (3 - size)) if size <= 3 else word << (8 * (size - 3))

def block_from_time(funding_tx_version: int, funding_tx_ntime: int, confirming_block_time: int) -> int:
    if funding_tx_version < 2 and funding_tx_ntime:
        return funding_tx_ntime
    return confirming_block_time

def check_kernel(modifier_hex: str, block_from: int, txid_hex: str, vout_n: int,
                 n_time_tx: int, value_sats: int, nbits: int) -> bool:
    if n_time_tx < block_from or value_sats <= 0:
        return False
    preimage = (bytes.fromhex(modifier_hex)[::-1]
                + struct.pack("<I", block_from)
                + bytes.fromhex(txid_hex)[::-1]
                + struct.pack("<II", vout_n, n_time_tx))       # 76 bytes total
    hash_pos = int.from_bytes(sha256d(preimage), "little")
    target = (compact_to_target(nbits) * value_sats) & U256  # arith_uint256 wraps at 2^256
    return hash_pos <= target
```

The `& U256` mask reproduces the node's 256-bit wraparound exactly. It only matters for very large single UTXOs at minimum difficulty, but keeps results bit-identical.

### 4.3 Eligibility and timestamp rules

| Rule | Value | Source |
|---|---|---|
| UTXO maturity | `tip_height + 1 − utxo_height ≥ 500` (i.e. ≥ 500 confirmations) | `src/pos.cpp:148` |
| Slot alignment | `nTime & 0xf == 0` | `CheckCoinStakeTimestamp()`, `src/pos.cpp:44-51` |
| Strictly after tip | `nTime > tip.nTime` | `src/validation.cpp:4060` + `src/chain.h:312-316` |
| Not too far ahead | `nTime ≤ node_adjusted_time + 15` | `FutureDrift()`, `src/validation.cpp:144-151` |
| Kernel vs funding time | `nTime ≥ blockFromTime` | `src/pos.cpp:80` |
| Coinstake time | equals block time (v2 coinstake: `nTime` not serialized, block time is used) | `src/validation.cpp:3846` |

Practical consequence: only the **current** 16-second slot can be used, so check each mature UTXO once per slot. If another staker (for example one whose clock runs a few seconds fast) already filled the next slot, skip to the following one.

---

## 5. Building a Valid PoS Block

Sources: `CheckBlock()` (`src/validation.cpp:3798-3903`), `ContextualCheckBlock()` (`src/validation.cpp:4091+`), `ConnectBlock()` (`src/validation.cpp:2345-2512`), `CreateCoinStake()` (`src/wallet/staking.cpp:248-532`), `SignBlock()` (`src/node/miner.cpp:676-718`).

### 5.1 Header (80 bytes, serialized exactly like Bitcoin)

| Field | Value |
|---|---|
| `nVersion` | ≥ 7 (Protocol V2). Use BIP9 form `0x20000000` OR'd with signalling bits (e.g. `0x20000004` while signalling Taproot). |
| `hashPrevBlock` | tip hash |
| `hashMerkleRoot` | standard Bitcoin merkle root over txids |
| `nTime` | winning 16-second-aligned time |
| `nBits` | next **PoS** target (`bad-diffbits` otherwise) |
| `nNonce` | **`0`**: not checked by the node; on mainnet Electrum-BLK (`blockchain.py:335-343`) treats all heights `> LAST_POW_BLOCK` (`10,000`) as PoS, while on hybrid testnet (`LAST_POW_BLOCK = 0x7fffffff`) and older clients a v7+ header is classified as PoS only when `nonce == 0`, so always set `0`. |

- Block hash = `SHA256d(80-byte header)` for `nVersion > 6` (`src/primitives/block.cpp:14-19`). This is the hash that gets signed.
- `nFlags` is **not** part of the hash and **not** sent to `submitblock`.

### 5.2 `vtx[0]` — coinbase

- Version 2 recommended.
- `vin[0]`: null prevout, `scriptSig` starting with the BIP34 height push (`CScript() << height << OP_0`; `bad-cb-height` otherwise).
- `vout[0]`: **empty** (value `0`, empty script).
- `vout[1]`: SegWit witness commitment `OP_RETURN 0xaa21a9ed<32 bytes>`, **only if** any tx in the block carries witness data (e.g. a P2WPKH coinstake input). The commitment covers the wtxids of **all** transactions, coinstake included (coinbase wtxid counts as zero).
- Exactly **1** output without a commitment, exactly **2** with one (`bad-cb-not-empty` otherwise).
- Witness reserved value (32 zero bytes in the coinbase witness): `submitblock` adds it automatically if missing (`src/rpc/mining.cpp:988-991`).

### 5.3 `vtx[1]` — coinstake

- Version 2 recommended (no `nTime` serialized; the block time is used).
- `vin[0]`: the winning UTXO, signed normally for its script type. Its script is checked with standard script verification (SegWit/Taproot flags as activated).
- `vin[1..]` *(optional)*: extra inputs. The `blackcoin-more` wallet only combines inputs with the **same script**, max 10 inputs, while the total is below 250 BLK.
- `vout[0]`: empty marker (value `0`, empty script).
- `vout[1]`: block-signing key carrier, value `0`:
  ```text
  OP_RETURN <minter_pubkey: 33B compressed or 65B uncompressed> <nTime: 4 bytes LE>
  ```
  - `CheckBlockSignature()` (`src/validation.cpp:3663-3701`) reads the **first push after `OP_RETURN`** and verifies `vchBlockSig` against it. Legacy P2PK `vout[1]` is also accepted.
  - The 4-byte time is appended by `blackcoin-more` (`src/wallet/staking.cpp:364-375`) so coinstake txids differ per slot. It is not checked.
  - `minter_pubkey` does **not** need to belong to the staked UTXO. `blackcoin-more` uses a separate P2PKH wallet key.
- `vout[2..]`: principal + reward back to the user (`blackcoin-more` pays to the kernel's script; P2PK kernels are paid to P2PKH of the same key).
- Reward cap: `sum(outputs) − sum(inputs) ≤ 1.5 BLK + fees of vtx[2..]` (`bad-cs-amount`). Since Protocol V3.2, the whole block must also not create more than the subsidy (`bad-blk-inflation`).

### 5.4 `vtx[2..]` — optional mempool transactions

- They must be valid against the current UTXO set, so take them from the node rather than validating on the client.
- No v1 tx with `tx.nTime > block nTime` (`bad-tx-time`).
- `blackcoin-more` reserves `12,000` weight units for the coinstake when selecting transactions (`src/node/miner.cpp:195`).
- An empty block (coinbase + coinstake only, fees = 0) is valid.

### 5.5 Block signature and serialization

```text
vchBlockSig = DER ECDSA signature of block_hash (32 bytes, internal order) by minter_pubkey's private key

raw_block = header(80) || varint(n_tx) || tx_0 || tx_1 || … (with witness) || varint(len(sig)) || sig
```

Submit with `submitblock <hex>`. The node decodes with plain network serialization (`src/core_read.cpp:220-235`) and runs full validation. Return values follow BIP22: `null` = accepted, otherwise `"duplicate"`, `"inconclusive"`, or a reject reason such as `bad-diffbits`, `bad-cs-time`, `bad-blk-signature`, `stake-check-kernel-failed`.

---

## 6. Using the Existing `checkkernel` RPC (Prototype Only)

`checkkernel '[{"txid":"…","vout":n}]' [createblocktemplate]` (`src/wallet/rpc/staking.cpp`):
- Is a **wallet** RPC (needs a loaded wallet, can be empty).
- Only tests the **current** masked slot.
- Returns `found`, `kernel {txid, vout, time}`, and with `true` also `blocktemplate`, `blocktemplatefees`, `blocktemplatesignkey`.

> [!WARNING]
> The returned `blocktemplate` is built by `CreateNewBlock()` **without a wallet**, i.e. on the PoW code path (`src/node/miner.cpp:218-222`, `src/wallet/rpc/staking.cpp:370`). It is **not** submittable as-is. A client must:
> 1. Replace `nBits` with the **PoS** target (the template carries the PoW target).
> 2. Empty `vtx[0].vout[0]` (the template pays `fees + 10,000 BLK` there, because `GetBlockSubsidy()` defaults to PoW).
> 3. Insert its own coinstake as `vtx[1]`.
> 4. Recompute the witness commitment (the template's commitment was computed before the coinstake existed), or drop it if no tx has witness data.
> 5. Recompute `hashMerkleRoot`, set `nNonce = 0`, sign, and serialize as in Section 5.5.

Other notes:
- `blocktemplatesignkey` is a key from the **node's** wallet. A non-custodial client should use its **own** `minter_pubkey`.
- Unlike legacy BlackHalo / v1.2.x, `submitblock` in `blackcoin-more` (v26.2 and v28.4) **ignores its second argument** and expects a complete, signed block.
- `-stakecache=1` caches per-outpoint kernel data for `checkkernel`, capped at 10,000 entries. It is a speed cache only.

---

## 7. Proposed ElectrumX Extension (Not Implemented Yet)

`electrumx-blk` (`electrumx-blk` branch, ElectrumX `2.0.1` base, Python `>= 3.12`) is updated and verified live on mainnet and testnet with `blackcoin-more` v28.4.2:
- Parses v1/v2 + SegWit + Taproot transactions and blocks via `DeserializerBlackcoinSegWit`, uses signed `int32` version checks (`> 6` → `SHA-256d`, `<= 6` → `Scrypt`), and enforces `REORG_LIMIT = 500`.
- Uses `BlackcoinDaemon` (custom `estimatefee` returning `ESTIMATE_FEE = 0.001` BLK/kvB and `mempool_info` handling Blackcoin's absence of `incrementalrelayfee`) and `MEMPOOL_HISTOGRAM_REFRESH_SECS = 120`.
- Uses `BlackcoinElectrumX` capped at Electrum protocol **`1.6`** (`PROTOCOL_MAX = (1, 6)`) and `REQUIRED_DAEMON_INDEXES = ("txindex",)` because `blackcoin-more` does not implement Bitcoin Core's `txospenderindex` (required by protocol `1.7` `blockchain.transaction.get_spending`). Operators only need `-txindex=1` on `blackmored`.
- Supports both RocksDB (`rocksdb-ng`, recommended for fresh SSD syncs) and LevelDB (`plyvel`), with `uvloop` and `orjson` extras.
- Note on client IP bucketing: public servers `electrum1..3.blackcoin.nl` may share hosting subnets; Electrum-BLK uses `/32` (IPv4) and `/128` (IPv6) buckets in `interface.py` so clients can connect to all servers concurrently.

It currently has **no** staking-related methods and no `submitblock` forwarding.

Proposed minimal additions:

| Method | Returns / Does | Daemon call |
|---|---|---|
| `blockchain.staking.tip_info()` | `{height, hash, time, modifier, next_pos_bits}`, cached once per block | `getblockheader <tip>` (v28.4+ for `modifier`) |
| `blockchain.staking.submit_block(hex)` | Forwards a finished block, returns the BIP22 result | `submitblock` |
| `blockchain.staking.get_template(n_time)` *(optional)* | Cached mempool txs valid for `n_time` + total fees | Needs a new node RPC (below) |

Also needed: a coinstake-aware notification so clients learn about their own orphaned stakes quickly. The existing `blockchain.headers.subscribe` covers new tips.

**Proposed node RPC:** a wallet-free `getpostemplate` on `blackmored` returning PoS `nBits`, tip `modifier`, and a mempool tx list filtered for a given block time with coinstake weight reserved. This removes the need for a loaded wallet and avoids the PoW-template rewrite in Section 6.

---

## 8. Latency & Orphan Risk *(estimates)*

- An orphan happens when two stakers produce a block for the **same** slot and the other block reaches most peers first.
- With 64-second spacing and 16-second slots, about one in four slots has a winner. Assuming winners are Poisson-distributed, roughly **14%** of winning slots have a second winner. *(estimate)*
- In the other ~86%, extra client latency costs nothing.
- In a tie, every ~100 ms of extra delay versus the competing staker lowers the chance of winning the race.

| Step | Local full node | Light client via ElectrumX *(estimate)* |
|---|---|---|
| Kernel search | < 1 ms | ~1 ms |
| Template | < 1 ms (local) | 0 ms if pre-pushed, else +1 round trip |
| Sign | < 1 ms | few ms |
| Submit + relay | ~45 ms observed on testnet | +1 round trip, then same relay |

Mitigations *(recommendations)*:
- Use a nearby ElectrumX server (< 100 ms round trip).
- Keep the clock NTP-synced.
- Pre-push the template before each slot boundary.
- Submit to 2–3 servers in parallel.
- Fall back to an empty block if the template is late.

Watch-only Phase 1 tracking is unaffected by latency.

---

## 9. Status of Reference Implementations

| Component | Today | Gap |
|---|---|---|
| `blackcoin-more` v28.4.x | Full staking, `getblockheader` with `modifier`, `checkkernel`, `submitblock`, `-txindex=1` sufficient for `electrumx-blk` | No wallet-free PoS template RPC; no `txospenderindex` (ElectrumX protocol `1.7`) |
| `blackcoin-more` v26.2.x | Staking, `checkkernel`, `submitblock` | `getblockheader` lacks `modifier`; converts P2PKH stake rewards to P2PK |
| `electrumx-blk` (`electrumx-blk` branch, ElectrumX `2.0.1` base) | `DeserializerBlackcoinSegWit`, `BlackcoinDaemon`, `BlackcoinElectrumX` (protocol `1.6`), `txindex`-only check, signed-int32 header hashing, `REORG_LIMIT = 500`, Python `>= 3.12`, RocksDB/LevelDB + `uvloop`/`orjson`, verified live on mainnet & testnet with v28.4.2 | No staking methods (Section 7) |
| Electrum-BLK (`develop`, Electrum 4.9.0 base) | Full header verification (PoS `nBits`, buffered hybrid PoW/PoS scan, 16 s mask, V2 boundary ceiling, `MAX_REORG_DEPTH = 500`, 2016-block checkpoints through `6,148,799` mainnet / `3,074,399` testnet, throttled `--full-sync` verified end-to-end on mainnet & testnet); v1/v2 SegWit tx & BIP143/legacy sighash; `Transaction.is_coinstake()`, 500-block maturity, `fee = None` for coinstakes, `MIN_TX_FEE = 10,000 sat`; native + wrapped SegWit; KeepKey/Trezor/Ledger aligned; Lightning/Swaps/Nostr/2FA disabled; `/32`/`/128` server bucketing | No Phase 2 client-side staking (kernel search / block submission) |
