# Blackcoin Light-Wallet & Coinomi Staking Integration Guide

**Last Updated:** 2026-12-15  
**Target Audience:** Light-wallet developers (Coinomi, Electrum, and custom clients in Python, Node.js/TypeScript, Rust, Go, Swift/Kotlin, or WASM) and ElectrumX server operators.  
**Reference Node:** `blackcoin-more` (`v28.4.x`)

This document is a unified technical specification covering two complementary stages of Blackcoin Proof-of-Stake (PoS) wallet integration:

1. **Phase 1 (Immediate — Watch-Only Staking Tracking & Rewards UI):** Guided node staking with canonical staking-reward detection, running reward totals, 500-block maturity handling, and private watch-only tracking over ElectrumX (including Coinomi's **"Your Own Node"** flow).
2. **Phase 2 (Optional Next Step — Non-Custodial Client-Side Staking):** Direct PoS staking from a light client connected to ElectrumX + `blackmored`, keeping **99.9% of computation on the client** and **100% of private keys local** with near-zero server load.

---

## 1. Blackcoin Network & Address Reference

| Parameter | Mainnet Value | Notes |
|---|---|---|
| **SLIP-44 Coin Type** | `10` | `m/44'/10'/0'`, `m/84'/10'/0'`, `m/86'/10'/0'` |
| **BIP32 Extended Keys** | `xpub` (`0x0488B21E`) / `xprv` (`0x0488ADE4`) | Standard Bitcoin-compatible prefixes |
| **Base58 P2PKH Prefix** | `25` (`B...`) | Legacy addresses |
| **Base58 P2SH Prefix** | `85` (`b...`) | Legacy P2SH / wrapped SegWit |
| **Bech32 / Bech32m HRP** | `blk` (`blk1q...` / `blk1p...`) | Native SegWit & Taproot |
| **PoS Block Reward** | **1.5 BLK** (`150,000,000` satoshis) + tx fees | Fixed subsidy (`GetProofOfStakeSubsidy()`) |
| **Target Block Spacing** | `64` seconds | `nTargetSpacing = 64` |
| **Timestamp Granularity** | `16` seconds | `nStakeTimestampMask = 0xf` |
| **Maturity / Min Staking Confs** | **500 blocks** (~9 hours) | Both spend maturity (`nCoinbaseMaturity = 500`) and stake maturity |
| **Max Reorg Depth** | `500` blocks | `nMaxReorganizationDepth = 500` |
| **SegWit Activation** | Active (`height 5,805,000`) | Native `blk1q...` fully live |
| **`OP_RETURN` SignKey Staking** | Active (`height 5,930,110`) | Enables P2PKH / P2WPKH / P2TR staking |
| **Taproot (BIPs 340–342)** | BIP9 signaling (`bit 2`, `15,000`-block window, 80% threshold) | Supported in `blackcoin-more v28.4+` |

### Address Type Staking Compatibility

| Address Type | Prefix | Send / Receive | Can Stake? | Recommendation |
|---|---|---|---|---|
| **Native SegWit (P2WPKH)** | `blk1q...` | Yes | **Yes** | **Recommended default** for both spending and staking |
| **Legacy (P2PKH)** | `B...` | Yes | **Yes** | Supported for legacy compatibility |
| **Taproot (P2TR)** | `blk1p...` | Yes (`v28.4+`) | **Yes** *(once active)* | Supported in `blackcoin-more v28.4+` |
| **Wrapped SegWit (P2SH-P2WPKH)** | `b...` | Yes | **No** | Do not recommend for staking addresses |

---

## 2. Phase 1: Staking Reward Detection, Watch-Only Tracking & Privacy (Coinomi Integration)

### 2.1 Canonical Coinstake Detection (Which Marker to Use)

**Do not** rely exclusively on `vout[1]` being a P2PK script or an `OP_RETURN` output — Blackcoin has used **both** across its history:

- **Pre-`5,930,110` blocks & older clients:** `vout[1]` is a P2PK output (`<pubkey> OP_CHECKSIG`), with no `OP_RETURN`.
- **Modern `blackcoin-more` (`v26.2+` / `v28.4+`):** `vout[1]` is a 0-value `OP_RETURN <minter_pubkey> [<nTimeTx>]` SignKey carrier, and `vout[2..]` hold the returned principal + reward (often split into two outputs).

Instead, use Blackcoin's **canonical transaction-level rule** (`CTransaction::IsCoinStake()` in `src/primitives/transaction.h`):

```text
is_coinstake(tx) :=
    len(tx.vin) >= 1
    AND NOT tx.vin[0].prevout.is_null()     // excludes coinbase tx (prevout 00..00:ffffffff)
    AND len(tx.vout) >= 2
    AND tx.vout[0].value == 0
    AND len(tx.vout[0].scriptPubKey) == 0   // empty script (vout[0].IsEmpty())
```

Why this rule is exact:
- **100% coverage** across every era of Blackcoin and every stakeable address type (P2PK, P2PKH, P2WPKH, P2TR), regardless of whether `vout[1]` is P2PK or `OP_RETURN`.
- **Works directly over ElectrumX** from raw transaction hex alone — no block-level lookup or custom daemon RPC needed.
- Normal spend transactions never have an empty `vout[0]` (`value = 0`, `scriptPubKey = ""`), so there are no false positives.

### 2.2 Computing Reward Amounts, Running Totals & Maturity

1. **Net reward per coinstake transaction:**
   ```text
   net_reward = sum(vout.value for vout belonging to watched wallet/address)
              - sum(prevout.value for vin belonging to watched wallet/address)
   ```
   - This handles **split coinstake outputs** (`vout[2]` and `vout[3]` both paying back to the same staking address) cleanly without double-counting the staked principal.
   - For a normal single-owner stake, `net_reward == 1.5 BLK + collected_block_fees`.
   - Display `net_reward` (e.g. `+1.50000000 BLK`) as the **"Staking Reward"** row in history and accumulate it into the **Running Staking Rewards Total** — do not show the full staked principal as an incoming payment.
2. **500-block maturity state:**
   - Coinstake outputs cannot be spent (or staked again) until they reach **`500` confirmations** (`nCoinbaseMaturity = 500`).
   - Show coinstakes with `< 500` confirmations as **Immature / Pending Reward** (e.g. `142 / 500 confirmations`), and exclude immature coinstake UTXOs from the immediately spendable balance.
3. **Orphan handling:**
   - If a tracked coinstake is dropped due to a chain reorganization, remove it from the confirmed running total (or label it **Orphaned**) so lifetime reward totals stay accurate.

### 2.3 Privacy Best Practices (Watch-Only Staking + "Your Own Node")

When users stake on their own `blackcoin-more` node and track rewards in a light wallet like Coinomi, two privacy boundaries matter:

1. **Server / Network Privacy (`xpub` & Address Exposure):**
   - ElectrumX queries only send **scripthashes** (`SHA256(scriptPubKey)`), never an `xpub` or raw public key.
   - Coinomi's built-in **"Your Own Node"** setting (pointing directly at a user's own ElectrumX instance alongside their staking `blackmored`) keeps all addresses and balances completely away from third-party servers.
   - If a user connects to a public community ElectrumX (e.g. `electrum2.blackcoin.nl:20002`), Coinomi's servers still never see their addresses, though the community server can observe which scripthashes are queried together from the user's IP. Running a personal ElectrumX eliminates even that.
2. **On-Chain & Key Isolation (Compartmentalization):**
   - In Blackcoin PoS, staking a UTXO necessarily reveals its public key on-chain when it signs the coinstake input, and `blackcoin-more` returns the coinstake output to the same script so the funds keep staking.
   - **Recommended UX for guided staking:**
     - Never import a user's main Coinomi spending `xpub` into a staking node (and never send a full `xpub` to a third-party server).
     - Have the user create a **dedicated staking address** (`blk1q...` Native SegWit) on their `blackcoin-more` node, send funds from Coinomi to that address, and **follow only that single staking address** in Coinomi as a watch-only staking tracker.
     - Keep day-to-day spending/receiving on fresh HD addresses in Coinomi so staking activity remains cleanly separated from the user's primary wallet.

### 2.4 Cold Staking / Delegation Roadmap

- **Current status:** Blackcoin does **not** currently implement a protocol-level cold-staking / delegation opcode (such as `OP_CHECKCOLDSTAKEVERIFY`). Staking requires the spending key of the staking UTXO to be online and unlocked on the staking host.
- **Immediate path (no protocol change):** Guided node setup + single-address watch-only reward tracking in Coinomi (Section 2 above).
- **Non-custodial light-wallet path (no protocol change):** Client-side staking over ElectrumX (Sections 3–9 below), where keys stay strictly inside the user's light wallet while an ElectrumX node supplies lightweight chain tips and mempool templates.
- **Future protocol delegation:** If Blackcoin introduces native cold-staking delegation in a future upgrade, it would allow keeping spending keys offline inside Coinomi while delegating only staking rights to a hot node.

---

## 3. Phase 2: Non-Custodial Light-Wallet Staking Architecture

Instead of polling `checkkernel` on `blackmored` every 16 seconds, a light wallet can run the PoS kernel check **locally** (a single SHA-256d over a fixed **76-byte** buffer per mature UTXO) and only contact ElectrumX/`blackmored` when a UTXO actually wins a block.

```text
[blackmored]
   │  (once per new block, ~64s)
   ▼  getblockheader(tip) -> nStakeModifier + nTime + height
      next PoS nBits (from last 2 PoS blocks)
[ElectrumX]  (caches 36 bytes in RAM for all connected clients)
   │  pushes tip header + nStakeModifier + next_nBits
   ▼
[Light Wallet]  (every 16s slot, 100% local, zero server traffic)
   │  1. Computes SHA256d kernel hash per mature UTXO (>= 500 confs)
   │  2. ONLY on a winning kernel:
   │     - Uses cached block template / mempool txs (or builds empty PoS block)
   │     - Builds & signs coinstake vtx[1] locally
   │     - Signs block header (vchBlockSig) locally with its own minter key
   ▼  3. Submits raw signed block hex
[ElectrumX] ──► [blackmored submitblock] ──► Blackcoin P2P Network
```

### Why client-side kernel checking wins
- **Near-zero server load:** ElectrumX fetches `nStakeModifier` + `next_nBits` **once per new block** (~64s) and serves the same cached 36 bytes from RAM to thousands of connected light wallets.
- **Zero `blackmored` lock contention:** No repeated `LOCK2(cs_wallet, cs_main)` calls every 16 seconds.
- **Zero UTXO exposure while searching:** The light wallet never tells any server which UTXOs it is staking until it broadcasts a winning block.
- **Zero custody risk:** Private keys never leave the light wallet. The wallet constructs and signs the coinstake outputs itself, so no server can redirect the principal or the 1.5 BLK reward. (Submitting to multiple ElectrumX servers mitigates block-relay withholding.)

---

## 4. Light-Wallet Staking User Flow

1. User receives BLK (e.g. `10,000 BLK`) on a **Native SegWit (`blk1q...`)**, **Legacy (`B...`)**, or **Taproot (`blk1p...`, once active)** address.
2. UTXO matures to **500 confirmations** (~9 hours).
3. User enables staking (per-UTXO or for a dedicated staking account) and keeps the desktop/light client running and unlocked for staking (so the signing key is available in RAM within the 16-second slot).
4. Whenever a mature UTXO wins a 16s slot, the client builds the PoS block locally, signs both the coinstake tx and block header, and submits the raw block hex via ElectrumX → `submitblock`.

---

## 5. Exact PoS Kernel Formula (Client-Side)

Source: `src/pos.cpp` (`CheckStakeKernelHash()`, lines 78–128).

### Inputs needed per UTXO
| Field | Size & Encoding | Where the light client gets it |
|---|---|---|
| `nStakeModifier` | 32 bytes, **little-endian** (`bytes.fromhex(hex)[::-1]`) | Cached per tip block by ElectrumX (`getblockheader` → `"modifier"`) |
| `blockFromTime` | 4 bytes, `uint32` little-endian | Header timestamp of the block confirming the UTXO (already in client headers) |
| `prevout.hash` | 32 bytes, **little-endian** (`bytes.fromhex(txid)[::-1]`) | Client's local UTXO set |
| `prevout.n` | 4 bytes, `uint32` little-endian | Client's local UTXO set |
| `nTimeTx` | 4 bytes, `uint32` little-endian | Current masked 16s slot: `int(time.time()) & ~0xf` |
| `utxo_satoshis` | integer (satoshis) | Client's local UTXO value |
| `next_nBits` | 4-byte compact target | Next PoS target from ElectrumX (or computed locally from last 2 PoS headers) |

### Timestamp rules
- **16-second granularity:** `(nTimeTx & 0xf) == 0` (`nStakeTimestampMask = 0xf`).
- **Strictly monotonic:** `nTimeTx > tip.nTime` (in Blackcoin Protocol V2+, `GetMedianTimePast()` returns `GetBlockTime()`, so the next valid block timestamp must be strictly greater than the tip block's timestamp).
- **Future drift:** `nTimeTx <= now + 15` (`FutureDrift` = `+15s` under Protocol V2+).
- **Block-from check:** `nTimeTx >= blockFromTime`.

### Kernel check (reference pseudocode; identical in TypeScript, Rust, Go, Swift, Kotlin, WASM)
The preimage is always **76 bytes** (`32 + 4 + 32 + 4 + 4`), followed by a 256-bit unsigned integer compare (`BigInt` in JS/TS, `U256` in Rust, `int` in Python) and standard `secp256k1` tx/block signing (`bitcoinjs-lib`/`@noble/secp256k1`, `rust-bitcoin`/`secp256k1`, `btcd`, etc.). A small Rust (native + WASM) or TypeScript core library can be shared across desktop, web, mobile, and CLI wallets.

```python
import hashlib, struct

def sha256d(b: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()

def compact_to_target(nbits: int) -> int:
    size = nbits >> 24
    word = nbits & 0x007fffff
    if size <= 3:
        return word >> (8 * (3 - size))
    return word << (8 * (size - 3))

def check_kernel(modifier_hex: str, block_from_time: int, txid_hex: str,
                 vout_n: int, n_time_tx: int, utxo_sats: int, next_nbits: int) -> bool:
    if n_time_tx < block_from_time or utxo_sats <= 0:
        return False
    # CHashWriter << uint256 serializes internal little-endian bytes
    preimage = (
        bytes.fromhex(modifier_hex)[::-1]
        + struct.pack("<I", block_from_time)
        + bytes.fromhex(txid_hex)[::-1]
        + struct.pack("<II", vout_n, n_time_tx)
    )
    hash_pos = int.from_bytes(sha256d(preimage), "little")
    target = compact_to_target(next_nbits) * utxo_sats
    return hash_pos <= target
```

---

## 6. Block Assembly & Signing (When a Kernel Wins)

Source: `src/wallet/staking.cpp` (`CreateCoinStake()`), `src/node/miner.cpp` (`CreateNewBlock()`, `SignBlock()`), `src/validation.cpp` (`CheckBlockSignature()`, `GetProofOfStakeSubsidy()`).

### 6.1 Block structure
- **Header:**
  - `nVersion`: current block version (matching signaling rules).
  - `hashPrevBlock`: current tip hash.
  - `nTime`: `nTimeTx` (the winning masked 16s timestamp).
  - `nBits`: `next_nBits`.
  - `nNonce`: `0`.
  - `hashMerkleRoot`: computed after inserting `vtx[0]` (coinbase), `vtx[1]` (coinstake), and any `vtx[2..]` mempool transactions.
  - `vchBlockSig`: ECDSA DER signature of `block.GetHash()` produced by the minter private key matching the pubkey in `vtx[1]->vout[1]`.
- **`vtx[0]` (Coinbase):**
  - `vin[0]`: null prevout (`00..00:ffffffff`), BIP34 height push `CScript() << nHeight << OP_0`.
  - `vout[0]`: empty (`nValue = 0`, empty `scriptPubKey`).
  - `vout[1]` *(required whenever any SegWit tx is in the block)*: standard witness commitment `OP_RETURN` over the wtxids of `vtx[0..N]`.
  - `nTime` (if v1 tx): `nTimeTx` (v2 transactions omit `nTime` on the wire).
- **`vtx[1]` (Coinstake):**
  - `vin[0]`: the winning mature UTXO (`prevout`). *(Optional: additional mature UTXOs of the same script type may be combined.)*
  - `vout[0]`: empty coinstake marker (`nValue = 0`, empty `scriptPubKey`).
  - `vout[1]`: `OP_RETURN` SignKey carrier (`nValue = 0`):
    ```text
    OP_RETURN <minter_pubkey (33B compressed or 65B uncompressed)> <nTimeTx (4B LE)>
    ```
    *(Note: `CheckBlockSignature()` accepts both this `OP_RETURN` carrier and legacy P2PK `vout[1]`. Using `OP_RETURN` lets P2PKH, P2WPKH, and P2TR UTXOs stake uniformly while keeping `minter_pubkey` as a standard ECDSA key from the wallet's HD tree; the 4-byte `nTimeTx` ensures unique txids across 16s slots for v2 transactions.)*
  - `vout[2..]`: staked principal + **1.5 BLK** (`150,000,000` satoshis) + collected `nFees` from `vtx[2..]`. Output(s) pay back to the user's own address (optionally split into two outputs if above a split threshold).
- **`vtx[2..]` (Optional mempool txs):**
  - Fetched from ElectrumX's cached block template (Section 8) — or omitted for a minimal valid empty PoS block (`nFees = 0`) as a timeout fallback.
  - Reserve `12,000` weight units for the coinstake tx and exclude any v1 tx with `tx.nTime > nTimeTx`.

### 6.2 Block signature
- Sign `block.GetHash()` with the private key corresponding to `minter_pubkey` in `vtx[1]->vout[1]` (standard DER ECDSA signature) and attach it as `block.vchBlockSig`.
- Serialize the full block (with witness if SegWit txs are present) and submit via `submitblock <hex>`.

---

## 7. ElectrumX Server Interface (Minimal Footprint)

### Option A: Pure Client-Side Search (Recommended)
Add just **2 lightweight methods** on ElectrumX (plus existing `blockchain.headers.subscribe`):
1. **`blockchain.staking.tip_info()`** *(cached once per new block in ElectrumX RAM)*:
   - Returns `{ "height", "hash", "time", "modifier", "next_pos_bits" }`.
   - Zero `blackmored` wallet required.
2. **`blockchain.staking.submit_block(block_hex)`** *(forwards to `blackmored submitblock`)*:
   - Called only when a client finds a valid block.
3. *(Optional)* **`blockchain.staking.get_template(n_time)`**:
   - Returns cached mempool transactions + fees (filtered for `v1 tx.nTime <= n_time` and `12,000` weight headroom) so light stakers confirm network transactions and collect fees.

### Option B: Using Existing `blackmored` `checkkernel` RPC (Quick Prototype)
- `blackmored` already provides `checkkernel '[{"txid":"...","vout":0}]' true` (`src/wallet/rpc/staking.cpp`), returning `found`, `kernel`, `blocktemplate`, `blocktemplatefees`, and `blocktemplatesignkey`.
- **Important `submitblock` difference vs legacy `v1.2.x` / BlackHalo:**
  - Historically, legacy clients called `checkkernel(..., true)`, placed `OP_RETURN <blocktemplatesignkey>` in `vout[1]`, and passed `submitblock(blocktemplate, {"coinstake": tx})` so the daemon spliced in the coinstake and signed `vchBlockSig`.
  - In `blackcoin-more` (`v26.2` / `v28.4`), `submitblock` (`src/rpc/mining.cpp`) **ignores its 2nd argument** and expects a **complete, already-assembled and signed PoS block hex** in argument 1.
  - This is cleaner for light wallets: the client puts its **own** local `minter_pubkey` in `vout[1]` (`OP_RETURN <minter_pubkey> <nTimeTx>`), signs `vchBlockSig` locally, and does not rely on `blocktemplatesignkey`.
- **Other caveats for Option B:**
  - `checkkernel` is a **wallet RPC**, so `blackmored` on the ElectrumX host must have a loaded (can be empty 0-BLK) wallet.
  - Only call `checkkernel([winning_utxo], true)` **after** the local kernel check passes (or strictly rate-limit if ever exposed directly).

---

## 8. Mempool Inclusion Strategy

A light client has no full UTXO set and cannot validate mempool transactions on its own. Instead, **`blackmored` validates mempool transactions once per update and ElectrumX caches the ready-to-include transaction list in RAM** for all connected clients:

1. **Shared cached template on ElectrumX:**
   - Updated on each new block (and periodically / on mempool change) via one `blackmored` call, caching `{ height, nVersion, next_nBits, nStakeModifier, mempool_txs[], total_fees }`.
   - `blackmored` handles all filtering: valid inputs/fees, `v1 tx.nTime <= next_slot`, and `12,000` weight units of coinstake headroom.
   - Because Blackcoin blocks typically contain only a small number of transactions, this cached payload is only a few KB and can be pre-pushed to subscribed stakers before the 16s boundary.
2. **Client block assembly with mempool txs:**
   - Append `mempool_txs[]` as `vtx[2..]`, compute the SegWit witness commitment in `vtx[0]` over all `vtx[0..N]`, pay `principal + 1.5 BLK + total_fees` in `vtx[1]`, recompute `hashMerkleRoot`, sign `vchBlockSig`, and submit.
3. **Avoid empty-block-only staking:**
   - Although empty PoS blocks (`vtx[0]` + `vtx[1]` only, `nFees = 0`) are valid, light stakers should **default to ElectrumX's cached mempool template** so they confirm user transactions and collect fees, falling back to an empty block **only** if template fetch times out or `submitblock` rejects a stale mempool tx.

---

## 9. Latency & Orphan-Stake Analysis

Light clients add client ↔ ElectrumX network round-trip time (RTT) compared to a local full node:

| Step | Local Full Node (`blackmored`) | Light Client ↔ ElectrumX |
|---|---|---|
| Wake + kernel search | `+50ms` + `~0.1ms` | `+10–50ms` + `~1ms` |
| Fetch mempool template | `~0.8ms` (local RAM) | `0ms` *(pre-pushed)* or `+30–100ms` *(1 RTT)* |
| Sign coinstake + block | `~0.5ms` | `~2–5ms` |
| Submit + P2P broadcast | `~44ms` | `+30–100ms` *(1 RTT)* + `~5ms` |
| **Total wake → P2P** | **~95ms** | **~80–150ms (pre-pushed) / ~150–250ms (on-demand)** |

### Expected orphan impact
- Orphans occur only when **two stakers win the exact same 16-second slot** (~22% of winning slots at 64s average block spacing).
- On the ~78% of winning slots with a single winner, `+100–200ms` latency causes **zero** orphans.
- On the ~22% same-slot ties, a `+100–200ms` slower light client loses more ties than a 50/50 local full node (~5–10% higher orphan rate on a normal broadband link). High-latency links (>500ms–1000ms RTT) are fine for **Phase 1 watch-only tracking**, but for **Phase 2 active staking** users should connect to a nearby or local ElectrumX server (<100ms RTT).

### Mitigations to keep orphans near full-node levels
1. **Pre-push the small mempool template** from ElectrumX ahead of each 16s boundary (eliminates 1 full RTT, saving ~50–100ms).
2. **Wake cleanly at `+10ms`** into the 16s slot (NTP-synced clock) instead of `+50ms`.
3. **Parallel `submit_block` to 2–3 ElectrumX servers** (`submitblock` is idempotent — faster global P2P fan-out and protection against any single slow server).
4. **Short timeout fallback (`~300ms`):** if fetching a fresh template stalls, immediately submit an empty block rather than missing the 16s slot.

---

## 10. Operational Notes & Future Node Improvements

- **Online + unlocked requirement (Phase 2):** Just like a full-node wallet, a light client doing Phase 2 staking must stay open with its staking key unlocked in memory to sign within the 16-second slot.
- **Coinstake maturity (Phase 1 & 2):** Newly staked outputs are locked for `500` confirmations before they can be spent or staked again.
- **Multi-server redundancy:** A light wallet can verify block headers independently and broadcast finished blocks via `submit_block` to multiple ElectrumX servers simultaneously.
- **Planned `blackmored` enhancement:** Adding a lightweight non-wallet `getpostemplate` RPC on `blackmored` will let ElectrumX serve mempool tx templates + `nStakeModifier` + `next_pos_bits` without requiring any loaded wallet on the ElectrumX host.
