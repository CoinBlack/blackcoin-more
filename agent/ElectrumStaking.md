# Non-Custodial Light-Wallet Staking (Light Client / Electrum ↔ ElectrumX ↔ `blackmored`)

**Date:** 2026-12-14  
**Goal:** Enable non-custodial Proof-of-Stake (PoS) staking directly from a light client (Electrum or any custom wallet in **Python, Node.js/TypeScript, Rust, Go, Swift/Kotlin, or WASM**) connected to ElectrumX + `blackmored`, keeping **99.9% of computation on the client** and **100% of private keys local** while minimizing load on ElectrumX and `blackmored`.

---

## 1. High-Level Architecture

Instead of polling `checkkernel` on `blackmored` every 16 seconds, the light client runs the PoS kernel check **locally** (a single SHA-256d over a fixed **76-byte** buffer per UTXO) and only contacts ElectrumX/`blackmored` when a UTXO actually wins a block.

```text
[blackmored]
   │  (once per new block, ~64s)
   ▼  getblockheader(tip) -> nStakeModifier + nTime + height
      next PoS nBits (from last 2 PoS blocks)
[ElectrumX]  (caches 36 bytes in RAM for all connected clients)
   │  pushes tip header + nStakeModifier + next_nBits
   ▼
[Electrum Client]  (every 16s slot, 100% local, zero server traffic)
   │  1. Computes SHA256d kernel hash per mature UTXO (>= 500 confs)
   │  2. ONLY on a winning kernel:
   │     - Requests current block template / mempool txs (or builds empty PoS block)
   │     - Builds & signs coinstake vtx[1] locally
   │     - Signs block header (vchBlockSig) locally with its own minter key
   ▼  3. Submits raw signed block hex
[ElectrumX] ──► [blackmored submitblock] ──► Blackcoin P2P Network
```

### Why client-side kernel checking wins
- **Near-zero server load:** ElectrumX fetches `nStakeModifier` + `next_nBits` **once per new block** (~64s) and serves the same cached 36 bytes from RAM to thousands of Electrum clients.
- **Zero `blackmored` lock contention:** No repeated `LOCK2(cs_wallet, cs_main)` calls every 16 seconds.
- **Zero wallet-UTXO exposure while searching:** Electrum does not reveal which UTXOs it is staking until it actually broadcasts a winning block.
- **Zero custody risk:** Private keys never leave Electrum. Electrum constructs and signs the coinstake outputs itself, so a server cannot redirect the principal or the 1.5 BLK reward. (Connecting to multiple ElectrumX servers mitigates block-relay withholding.)

---

## 2. User Flow

1. User receives BLK (e.g. `10,000 BLK`) on a **Legacy P2PKH**, **SegWit Bech32 (P2WPKH)**, or **Taproot (P2TR)** address in Electrum — all three are supported stake kernel types in `v28.4`.
2. UTXO matures to **500 confirmations** (`nStakeMinConfirmations = 500`, ~9 hours).
3. User enables staking (per-UTXO or wallet-wide) and keeps Electrum running and unlocked for staking (so the private key is available in RAM to sign within the 16-second slot).
4. Whenever a mature UTXO wins a 16s slot, Electrum builds the PoS block locally, signs both the coinstake tx and block header, and submits the raw block via ElectrumX → `submitblock`.

---

## 3. Exact PoS Kernel Formula (Client-Side)

Source: `src/pos.cpp` (`CheckStakeKernelHash()`, lines 78–128).

### Inputs needed per UTXO
| Field | Size & Encoding | Where Electrum gets it |
|---|---|---|
| `nStakeModifier` | 32 bytes, **little-endian** (`bytes.fromhex(hex)[::-1]`) | Cached per tip block by ElectrumX (`getblockheader` → `"modifier"`) |
| `blockFromTime` | 4 bytes, `uint32` little-endian | Header timestamp of the block confirming the UTXO (Electrum already has headers) |
| `prevout.hash` | 32 bytes, **little-endian** (`bytes.fromhex(txid)[::-1]`) | Electrum local UTXO set |
| `prevout.n` | 4 bytes, `uint32` little-endian | Electrum local UTXO set |
| `nTimeTx` | 4 bytes, `uint32` little-endian | Current masked 16s slot: `int(time.time()) & ~0xf` |
| `utxo_satoshis` | integer (satoshis) | Electrum local UTXO value |
| `next_nBits` | 4-byte compact target | Next PoS target from ElectrumX (or computed locally from last 2 PoS headers) |

### Timestamp rules
- **16-second granularity:** `(nTimeTx & 0xf) == 0` (`nStakeTimestampMask = 0xf`).
- **Strictly monotonic:** `nTimeTx > tip.nTime` (in Blackcoin Protocol V2+, `GetMedianTimePast()` returns `GetBlockTime()`, so the next valid timestamp must be strictly greater than the tip block's timestamp).
- **Future drift:** `nTimeTx <= now + 15` (`FutureDrift` = `+15s` under Protocol V2+).
- **Block-from check:** `nTimeTx >= blockFromTime`.

### Kernel check (reference pseudocode in Python; identical in Node.js/TS, Rust, Go, WASM)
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

## 4. Block Assembly & Signing (When a Kernel Wins)

Source: `src/wallet/staking.cpp` (`CreateCoinStake()`), `src/node/miner.cpp` (`CreateNewBlock()`, `SignBlock()`), `src/validation.cpp` (`CheckBlockSignature()`, `GetProofOfStakeSubsidy()`).

### 1. Block structure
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
  - `vout[1]` *(only if SegWit witness commitment is required)*: standard witness commitment `OP_RETURN` (generated over the wtxids including `vtx[1]` and `vtx[2..]`).
  - `nTime` (if v1 tx): `nTimeTx`.
- **`vtx[1]` (Coinstake):**
  - `vin[0]`: the winning mature UTXO (`prevout`). *(Optional: additional mature UTXOs of the same script type may be combined.)*
  - `vout[0]`: empty coinstake marker (`nValue = 0`, empty `scriptPubKey`).
  - `vout[1]`: `OP_RETURN` SignKey carrier (`nValue = 0`):
    ```text
    OP_RETURN <minter_pubkey (33B compressed or 65B uncompressed)> <nTimeTx (4B LE)>
    ```
    *(Note: `CheckBlockSignature()` accepts both this `OP_RETURN` carrier and legacy P2PK `vout[1]`. Using `OP_RETURN` lets P2PKH, P2WPKH, and P2TR UTXOs stake uniformly while keeping `minter_pubkey` as a standard ECDSA key from Electrum's HD wallet, and the 4-byte `nTimeTx` ensures unique txids across 16s slots for v2 transactions.)*
  - `vout[2..]`: staked principal + **1.5 BLK** (`150,000,000` satoshis, `GetProofOfStakeSubsidy()`) + collected `nFees` from `vtx[2..]`. Output(s) pay back to the user's own Electrum address (optionally split into two outputs if above a split threshold).
- **`vtx[2..]` (Optional mempool txs):**
  - Either fetched from ElectrumX (via a cached block template or `checkkernel([winning_utxo], true)`) — or omitted for a minimal valid empty PoS block (`nFees = 0`) if you want zero template latency.
  - If including mempool txs: reserve `12,000` weight units for the coinstake tx and exclude any v1 tx with `tx.nTime > nTimeTx`.

### 2. Block signature
- Sign `block.GetHash()` with the private key corresponding to `minter_pubkey` in `vtx[1]->vout[1]` (standard DER ECDSA signature) and attach it as `block.vchBlockSig`.
- Serialize the full block (with witness if SegWit txs are present) and submit via `submitblock <hex>`.

---

## 5. ElectrumX Server Interface (Minimal Footprint)

### Option A: Pure Client-Side Search (Recommended)
Add just **2 lightweight methods** on ElectrumX (plus existing `blockchain.headers.subscribe`):
1. **`blockchain.staking.tip_info()`** *(cached once per new block in ElectrumX RAM)*:
   - Returns `{ "height", "hash", "time", "modifier", "next_pos_bits" }`.
   - Zero `blackmored` wallet required.
2. **`blockchain.staking.submit_block(block_hex)`** *(forwards to `blackmored submitblock`)*:
   - Called only when a client finds a valid block.
3. *(Optional)* **`blockchain.staking.get_template(n_time)`**:
   - Returns cached mempool transactions + fees (filtered for `v1 tx.nTime <= n_time` and `12,000` weight headroom) so light stakers also collect transaction fees and help confirm network transactions.

### Option B: Using Existing `blackmored` `checkkernel` RPC (Quick Prototype)
- `blackmored` already provides `checkkernel '[{"txid":"...","vout":0}]' true` (`src/wallet/rpc/staking.cpp`), returning `found`, `kernel`, `blocktemplate`, `blocktemplatefees`, and `blocktemplatesignkey`.
- **Important `submitblock` difference vs legacy BlackHalo / `v1.2.x`:**
  - Historically, BlackHalo called `checkkernel(..., True)`, built the coinstake putting `OP_RETURN <blocktemplatesignkey>` in `vout[1]`, and called `submitblock(blocktemplate, {"coinstake": tx})` so the daemon spliced in the coinstake and signed `vchBlockSig`.
  - In `blackcoin-more` (`v26.2` / `v28.4`), `submitblock` (`src/rpc/mining.cpp`) **ignores its 2nd argument** and expects a **complete, already-assembled and signed PoS block hex** in argument 1.
  - This is cleaner for light clients: the client puts its **own** local `minter_pubkey` in `vout[1]` (`OP_RETURN <minter_pubkey> <nTimeTx>`), signs `vchBlockSig` locally, and does not rely on the daemon's `blocktemplatesignkey`.
- **Other caveats for Option B:**
  - `checkkernel` is a **wallet RPC**, so `blackmored` on the ElectrumX host must have a loaded (can be empty 0-BLK) wallet.
  - Only call `checkkernel([winning_utxo], true)` **after** the local kernel check passes (or strictly rate-limit if ever exposed directly).

---

## 6. Mempool Inclusion Strategy

A light client has no UTXO set and cannot validate mempool transactions on its own. Instead, **`blackmored` validates mempool transactions once per update and ElectrumX caches the ready-to-include transaction list in RAM** for all connected clients:

1. **Shared cached template on ElectrumX:**
   - Updated on each new block (and periodically / on mempool change) via one `blackmored` call, caching `{ height, nVersion, next_nBits, nStakeModifier, mempool_txs[], total_fees }`.
   - `blackmored` handles all filtering: valid inputs/fees, `v1 tx.nTime <= next_slot`, and `12,000` weight units of coinstake headroom.
   - Because Blackcoin blocks typically contain only a small number of transactions, this cached payload is only a few KB and can even be pre-pushed to subscribed stakers before the 16s boundary.
2. **Client block assembly with mempool txs:**
   - Append `mempool_txs[]` as `vtx[2..]`, compute the SegWit witness commitment in `vtx[0]` over all `vtx[0..N]`, pay `principal + 1.5 BLK + total_fees` in `vtx[1]`, recompute `hashMerkleRoot`, sign `vchBlockSig`, and submit.
3. **Avoid empty-block-only staking:**
   - Although empty PoS blocks (`vtx[0]` + `vtx[1]` only, `nFees = 0`) are valid, light stakers should **default to ElectrumX's cached mempool template** so they confirm user transactions and collect fees, falling back to an empty block **only** if template fetch times out or `submitblock` rejects a stale mempool tx.

---

## 7. Latency & Orphan-Stake Analysis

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
- On the ~22% same-slot ties, a `+100–200ms` slower light client loses more ties than a 50/50 local full node (~5–10% higher orphan rate on a normal broadband link; noticeably higher on high-latency mobile/Tor links >500ms RTT).

### Mitigations to keep orphans near full-node levels
1. **Pre-push the small mempool template** from ElectrumX ahead of each 16s boundary (eliminates 1 full RTT, saving ~50–100ms).
2. **Wake cleanly at `+10ms`** into the 16s slot (NTP-synced clock) instead of `+50ms`.
3. **Parallel `submit_block` to 2–3 ElectrumX servers** (`submitblock` is idempotent — faster global P2P fan-out and protection against any single slow server).
4. **Short timeout fallback (`~300ms`):** if fetching a fresh template stalls, immediately submit an empty block rather than missing the 16s slot.

---

## 8. Operational Notes & Tradeoffs

- **Online + unlocked requirement:** Just like a full-node wallet, Electrum must stay open with the staking key unlocked in memory to sign within the 16-second window.
- **Coinstake maturity:** Newly staked outputs are locked for `nCoinbaseMaturity` confirmations (500 blocks) before they can be spent or staked again.
- **Multi-server redundancy:** Electrum can verify block headers independently and broadcast the finished block via `submit_block` to multiple ElectrumX servers simultaneously so a single slow or uncooperative server cannot cause an orphan.
- **Future enhancement:** A lightweight non-wallet `getpostemplate` RPC on `blackmored` would let ElectrumX serve mempool tx templates + `nStakeModifier` + `next_pos_bits` without requiring any loaded wallet on the ElectrumX node.
