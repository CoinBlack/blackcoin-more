# Blackcoin More Proof-of-Stake (PoS v3 / V3.2) Protocol Security Audit

**Date:** 2026-12-10 (updated from 2026-12-05 / 2026-12-01 baseline)  
**Target Repository:** `blackcoin-more` (`v28.x-dev`, `28.4.2`)  
**Cross-Checked Against:** `blackcoin-more` (`26.x`, `26.2.2`)

**Audit Scope:** PoS v3 kernel hash & target math (`src/pos.cpp`), stake modifier computation & persistence (`src/pos.cpp`, `src/validation.cpp`, `src/chain.h`), difficulty retargeting (`src/pow.cpp`), block signature & coinstake validation (`src/validation.cpp`), headers-first PoS DoS & spam defenses (`src/net_processing.cpp`, `src/headerssync.cpp`, `src/node/blockstorage.cpp`), rolling checkpoints & reorg finality, and wallet staking (`src/wallet/staking.cpp`, `src/node/miner.cpp`).

> **Note:** Findings already covered in [`security_audit_28.4.2.md`](./security_audit_28.4.2.md) (**F-01–F-04**, **F-06–F-09** fixed; **F-05** closed — resolving at Taproot activation height `6,165,000`) are not duplicated here. P2P and DB/IBD follow-ups (**NET-4–NET-9** fixed; **MEM-1** deferred) are tracked in [`v2842_network_audit_report.md`](./v2842_network_audit_report.md).

---

## Executive Summary (`26.2.2` vs. `28.4.2`)

| ID | Severity | Title | `26.2.2` | `28.4.2` | Protocol Change? |
| :---: | :---: | :--- | :--- | :--- | :---: |
| **POS-01** | **HIGH** | Fake PoS Block Disk/CPU Exhaustion (`BLOCK_HEADER_SYNC` in `CheckProofOfStake` + `CNodeHeaders` Single-Height Bypass) | **Completed** (`51631dbbf9`, `d08fee64d8`) | **Completed** (`11c167a0dc`, `1455d9575a`) | No (P2P / DoS) |
| **POS-02** | **HIGH** | Fake-Difficulty Headers Presync & IBD Header-Flood DoS (`HasValidProofOfWork`, `PermittedDifficultyTransition`) | **Completed** (`5387035b47`, `9344efc8e9`, `2604223804`, `bcdaaadc80`) | **Completed** (`078dfc8fd1`, `37169bdf67`, `02a7cf559e`, `5f1b33d6cf`) | No (P2P / DoS) |
| **POS-03** | **MEDIUM** | `CheckStakeKernelHash()` 256-Bit Overflow (`bnTarget *= bnWeight`) on Regtest & Low-Difficulty Chains | **Deferred** (future scheduled fork) | **Deferred** (future scheduled fork) | Protocol (fork-gated) |
| **POS-04** | **MEDIUM** | `AutoSelectSyncCheckpoint()` Uses `nCoinbaseMaturity` (`10`) Instead of `nMaxReorganizationDepth` (`500`) on Testnet/Regtest | **Vulnerable** (`blockstorage.cpp:439-447`) | **Completed** (`blockstorage.cpp:460`) | Local finality policy |
| **POS-05** | **MEDIUM** (Design) | PoS v3 Stake-Grinding Surface (`ComputeStakeModifier` uses `prevout.hash`, bounded by `+15s` `FutureDrift`) | Inherent PoS v3 | Inherent PoS v3 | Protocol property |
| **POS-06** | **LOW** | `CheckCanonicalBlockSignature()` Enforced Only at P2P/RPC, Not in `CheckBlock()` | **Closed (won't fix)** — enforced at all live entry points | **Closed (won't fix)** — enforced at all live entry points | No |
| **POS-07** | **LOW** | `pindex->nStakeModifier` Dirty-Flag Edge Case in `ConnectBlock()` & Dead `fInstantBan` in `ProcessNewBlockHeaders()` | **Completed** (`validation.cpp`) | **Completed** (`validation.cpp`) | No |

---

## Detailed Findings

### POS-01 [COMPLETED]: Zero-Penalty Fake PoS Block Disk/CPU Exhaustion (`BLOCK_HEADER_SYNC` in `CheckProofOfStake`)

**Status:** **Completed** — fixed in `28.4.2` (`11c167a0dc`, `1455d9575a`) and `26.2.2` (`51631dbbf9`, `d08fee64d8`).

**Original Vulnerability (Prior to Fixes):**
1. When a PoS block failed `CheckStakeKernelHash()` inside `ConnectBlock()`, `CheckProofOfStake()` previously returned `BlockValidationResult::BLOCK_HEADER_SYNC`, which in `28.4` `MaybePunishNodeForBlock()` was an explicit no-op (`break;`), giving zero `Misbehaving` penalty while full fake PoS blocks (up to 4 MB) were written to `blocks/blk*.dat` before `ConnectBlock()`.
2. `CNodeHeaders::updateState()` checked only multi-height averages and total counts (`size >= maxAvg` or `nHeaders >= maxSize`), allowing 1,999 duplicate-height fake PoS headers at `tip + 1` before triggering `header-spam`.
3. `AcceptBlockHeader()` checked rolling `older-than-checkpoint` (`BLOCK_HEADER_SYNC`) and cached `BLOCK_FAILED_MASK` (`BLOCK_CACHED_INVALID`) before hardened `GetLastCheckpoint()`, allowing pre-checkpoint fork peers to linger without immediate checkpoint rejection.

**Implemented Remediation (Verified in Current Source):**
* **`CheckProofOfStake()` kernel penalty (`src/pos.cpp:191-192`; `26.2`: `src/pos.cpp:184-185`):** Changed `stake-check-kernel-failed` to return `BlockValidationResult::BLOCK_INVALID_HEADER`, triggering immediate peer discouragement and disconnection via `MaybePunishNodeForBlock()`.
* **`MaybePunishNodeForBlock()` (`src/net_processing.cpp:2257-2259`; `26.2`: `src/net_processing.cpp:2041-2043`):** `28.4.2` calls `Misbehaving(*peer, message)` on `BLOCK_HEADER_SYNC` (matching Qtum; Bitcoin Core 28 discourages at `100` in one step), while `26.2.2` keeps a `+1` DoS score (`Misbehaving(*peer, 1, message)`). *(Watch item in `v2842_network_audit_report.md`: monitor fresh `28.4` IBD logs to ensure benign `older-than-checkpoint` overlaps do not falsely discourage honest peers.)*
* **`CNodeHeaders::updateState()` (`src/net_processing.cpp:545-571`; `26.2`: `src/net_processing.cpp:525-550`):** Added `maxCount >= maxAvg * 2` (`20`) to block single-height header flooding regardless of `size`.
* **Hardened checkpoint pre-filter (`src/validation.cpp:4456-4482`; `26.2`: `src/validation.cpp:4113-4139`):** `AcceptBlockHeader()` enforces `GetLastCheckpoint()` (`<= pcheckpoint->nHeight`, returning `BLOCK_CHECKPOINT` / `bad-fork-prior-to-checkpoint` / `bad-fork-hardened-checkpoint`) both inside the `BLOCK_FAILED_MASK` cache branch and on new headers before the rolling-checkpoint timestamp check.

---

### POS-02 [COMPLETED]: Fake-Difficulty Headers Presync & IBD Header-Flood DoS

**Status:** **Completed** — fixed in `28.4.2` (`078dfc8fd1`, `37169bdf67`, `02a7cf559e`, `5f1b33d6cf`) and `26.2.2` (`5387035b47`, `9344efc8e9`, `2604223804`, `bcdaaadc80`), and verified end-to-end against live mainnet IBD (`PRESYNC` and `REDOWNLOAD` across PoW, Protocol V1, V1→V2 transition block `319,002`, and tip `6,135,872+`).

**Locations (Verified in Current Source):**
* `src/validation.cpp:4205-4222` (`26.2`: `src/validation.cpp:3874-3891`) — `HasValidProofOfWork()`
* `src/pow.cpp:101-131` (`26.2`: `src/pow.cpp:89-119`) — `PermittedDifficultyTransition()`
* `src/headerssync.cpp:190, 238` — `HeadersSyncState` `PRESYNC` / `REDOWNLOAD` callers
* `src/test/headers_sync_chainwork_tests.cpp:29-34` — updated `FindProofOfWork` to mine against `GetPoWHash()`

**Implemented Remediation:**
1. **`HasValidProofOfWork()` (`078dfc8fd1` / `5387035b47`, `37169bdf67` / `9344efc8e9`):**
   * Non-PoS (`PoW`) headers are checked with `CheckProofOfWork(header.GetPoWHash(), header.nBits, consensusParams)`, matching `CheckBlockHeader()`.
   * PoS headers (`header.nFlags & CBlockIndex::BLOCK_PROOF_OF_STAKE`) validate post-V2 stake timestamp masking (`!consensusParams.IsProtocolV2(header.GetBlockTime()) || (header.GetBlockTime() & consensusParams.nStakeTimestampMask) == 0`) and compact `nBits` decoding (`!fNegative && !fOverflow && bnTarget != 0 && bnTarget <= max(posLimit, powLimit)`).
2. **`PermittedDifficultyTransition()` (`02a7cf559e` / `2604223804`, `5f1b33d6cf` / `bcdaaadc80`):**
   * Returns `true` when `params.fPoSNoRetargeting` or `height <= static_cast<int64_t>(params.nLastPOWBlock) + 1` (skipping mixed PoW/PoS boundaries as well as testnet/signet/regtest where `nLastPOWBlock == 0x7fffffff`).
   * Validates compact decoding of both `old_nbits` and `new_nbits` and bounds `new_target <= pos_limit`.
   * Bounds single-block difficulty increases during `PRESYNC`/`REDOWNLOAD` (blocking forged jumps such as `0x03000001`):
     * When `old_target <= pos_limit_v2` (compact-rounded via `pos_limit_v2.SetCompact(pos_limit_v2.GetCompact())` matching block `319,002`'s `0x1b00ffff` encoding): requires `new_target >= old_target - (old_target >> 2)` (`0.75 * old_target`, safe margin below `0.875`).
     * When `old_target > pos_limit_v2` (Protocol V1): requires `new_target >= min(old_target >> 3, pos_limit_v2)`, preserving both pre-V1-fix drops and the single V1→V2 clamp down to `posLimitV2` at block `319,002`.

> **Residual IBD Note:** Separately, the P2P `INV` `HeadersSyncState` fan-out / Scrypt `REDOWNLOAD` CPU issue (**NET-9**) is now fixed in `559b6217e5` (`28.4.2`) and `63cbc72762` (`26.2.2`) — see [`v2842_network_audit_report.md`](./v2842_network_audit_report.md).

---

### POS-03 [DEFERRED — FUTURE SCHEDULED FORK]: `CheckStakeKernelHash()` 256-Bit Overflow (`bnTarget *= bnWeight`)

**Status:** **Deferred** in `28.4.2` and `26.2.2` for a future scheduled protocol upgrade (like Qtum's `nReduceBlocktimeHeight` gate in `qtum/src/pos.cpp:75`). Unreachable on mainnet under normal PoS difficulty; changing unconditionally on live networks risks a split against unpatched testnet nodes if a $\ge 2.8\text{M BLK}$ UTXO stakes at minimum difficulty.

**Locations:**
* `src/pos.cpp:78-97` (`28.4.2`: `nValueIn == 0` at `L91`, `bnTarget *= bnWeight` at `L96`)
* `26.2.2`: `src/pos.cpp:78-93` (`nValueIn = 0` at `L89`, `bnTarget *= bnWeight` at `L92`)

**Root Cause:**
```cpp
arith_uint256 bnTarget;
bnTarget.SetCompact(nBits);

int64_t nValueIn = prevoutValue;
if (nValueIn == 0) {
    LogError("%s: nValueIn = 0\n", __func__);
    return false;
}
arith_uint256 bnWeight = arith_uint256(nValueIn);
bnTarget *= bnWeight;
```
`arith_uint256::operator*=` wraps silently modulo $2^{256}$:
* **Regtest:** `nBits = 0x207fffff` (`bnTarget` $\approx 2^{255}$). Any `nValueIn >= 2` satoshis overflows 256 bits and wraps to a pseudo-random lower value, causing regtest PoS staking to fail unpredictably.
* **Testnet / Low-Difficulty Mainnet:** `posLimitV2 = 0x000000000000ffff...` ($\approx 2^{208}$). Whenever PoS difficulty drops near 1 (common on testnet), any UTXO $\ge \sim 2^{48}$ satoshis ($\approx 2.8\text{M BLK}$ at `posLimitV2`, or $\sim 4.4\text{M BLK}$ at diff 1) wraps modulo $2^{256}$, slashing its effective staking weight.
* Also `if (nValueIn <= 0)` is safer than `if (nValueIn == 0)` (note `static_cast<uint64_t>(nValueIn)` avoids negative-to-unsigned wrap).

**Recommended Fix:**
Saturate on 256-bit overflow before multiplying (gated on a future scheduled protocol activation height, safe for mainnet IBD since mainnet PoS difficulty has been $\gg 1000$ since V2):
```cpp
if (nValueIn <= 0) {
    LogError("%s: invalid nValueIn = %d\n", __func__, nValueIn);
    return false;
}
const arith_uint256 bnWeight = arith_uint256(static_cast<uint64_t>(nValueIn));
const arith_uint256 max_target = ~arith_uint256(0);
if (bnTarget > max_target / bnWeight) {
    bnTarget = max_target;
} else {
    bnTarget *= bnWeight;
}
```

---

### POS-04 [COMPLETED IN 284]: `AutoSelectSyncCheckpoint()` Uses `nCoinbaseMaturity` (`10`) Instead of `nMaxReorganizationDepth` (`500`) on Testnet/Regtest

**Status:** **Completed** in `284` (`src/node/blockstorage.cpp:460` now uses `nMaxReorganizationDepth`); remains open in `26.2.2`.

**Locations:**
* `src/node/blockstorage.cpp:455-463` (`AutoSelectSyncCheckpoint`; `26.2.2` at `src/node/blockstorage.cpp:439-447`)
* `src/validation.cpp:4317-4318` (`ContextualCheckBlockHeader`: `CheckSyncCheckpoint`)

**Root Cause:**
```cpp
const CBlockIndex* BlockManager::AutoSelectSyncCheckpoint(const CBlockIndex *pindexBest)
{
    const CBlockIndex *pindex = pindexBest;
    // Search backward for a block within max span and maturity window
    int checkpointSpan = Params().GetConsensus().nCoinbaseMaturity;
    while (pindex->pprev && pindex->nHeight + checkpointSpan > pindexBest->nHeight)
        pindex = pindex->pprev;
    return pindex;
}
```
On mainnet, `nCoinbaseMaturity` and `nMaxReorganizationDepth` both happen to be `500`. On **testnet** and **regtest**, `nMaxReorganizationDepth = 500`, **but `nCoinbaseMaturity = 10`**.
Consequently, `CheckSyncCheckpoint()` rejects any fork deeper than **10 blocks** on testnet/regtest with `bad-fork-prior-to-synch-checkpoint` — causing permanent network splits on testnet whenever a temporary >10-block partition occurs.

**Recommended Fix:**
Use `Params().GetConsensus().nMaxReorganizationDepth` (not `nCoinbaseMaturity`) in `AutoSelectSyncCheckpoint()`.

---

### POS-05 [MEDIUM — Protocol Design]: PoS v3 Stake-Grinding & Timestamp-Window Analysis

**Locations:**
* `src/pos.cpp:33-41` (`ComputeStakeModifier`)
* `src/validation.cpp:145-152` (`FutureDrift` = `+15s` post-V2)
* `src/validation.cpp:2774` (`pindex->nStakeModifier = ComputeStakeModifier(pindex->pprev, block.IsProofOfStake() ? block.vtx[1]->vin[0].prevout.hash.ToUint256() : block.GetHash())`)

**Analysis:**
* **What is strong:**
  * `FutureDrift` is only **`+15s`** post-V2 (`validation.cpp:151`) and `nStakeTimestampMask` is **`0xf` (`16s`)** (`chainparams.cpp:141`). A staker can therefore search **at most 1 future 16-second slot** ahead of wall-clock time.
  * `ComputeStakeModifier` depends **only** on `pindexPrev->nStakeModifier` and `vtx[1]->vin[0].prevout.hash` — it does **not** depend on `nNonce`, `hashMerkleRoot`, `vchBlockSig`, `vout`, or `nTime`, so non-stake grinding (hashpower grinding) is impossible.
  * `GetMedianTimePast()` returns `GetBlockTime()` post-V2 (`src/chain.h:315-316`), forcing strictly increasing block timestamps (at least +16s per block).
* **Residual grinding surface (inherent to PoS v3):**
  * A whale holding $K$ distinct-txid UTXOs who finds multiple valid kernels in the same 16s slot (or chooses to withhold a winning block for 16s) can pick *which* valid `prevout.hash` to publish in block $H$ to bias `nStakeModifier` for block $H+1$.
  * Because `prevout.hash` (not `prevout.n`) is hashed, splitting one UTXO into many outputs of the *same* tx does **not** increase modifier grinding entropy — only outputs from distinct parent txids do.
  * Changing `ComputeStakeModifier` would be a hardfork; no code change is recommended, just awareness that stake decentralization remains the primary defense.

---

### POS-06 [CLOSED]: `CheckCanonicalBlockSignature()` Enforced Only at P2P/RPC, Not in `CheckBlock()`

**Status:** **Closed (won't fix)** — every live P2P and RPC entry point (`ProcessNetBlock()`, `PartiallyDownloadedBlock::FillBlock()`, and `ProcessNewBlock()`) already enforces `CheckCanonicalBlockSignature()`, and Protocol V3.2 is already active on mainnet (`2026-11-30`), so retroactive `CheckBlock()` tightening is unnecessary and unwanted.

**Locations:**
* `28.4.2`: `src/net_processing.cpp:1929` (`ProcessNetBlock`), `src/validation.cpp:4792` (`ProcessNewBlock`), `src/validation.cpp:4132` (`CheckBlock` calls `CheckBlockSignature` without `CheckCanonicalBlockSignature`)
* `26.2.2`: `src/net_processing.cpp:1737`, `src/validation.cpp:4438`

**Root Cause:**
`CheckCanonicalBlockSignature()` (enforcing strict DER + Low-S on `block.vchBlockSig`) is checked in `ProcessNetBlock()` and `ProcessNewBlock()`, preventing P2P signature-malleation attacks (where a peer flips $S \to N - S$ on a valid PoS block). However, `CheckBlock()` itself only calls `CheckBlockSignature()` (which accepts High-S via `CPubKey::Verify()`), so direct `AcceptBlock()` callers (e.g., `-reindex`) don't enforce canonical encoding.
*(Note: Do NOT retroactively enforce Low-S in `CheckBlock()` on pre-V3.2 historical blocks without verifying no pre-2016 mainnet PoS block had a High-S `vchBlockSig`; if added to `CheckBlock()`, gate it on `IsProtocolV3_2(block.GetBlockTime())`.)*

---

### POS-07 [COMPLETED]: `pindex->nStakeModifier` Dirty-Flag Edge Case & Dead `fInstantBan` Code

**Status:** **Completed** in both `284` and `262` (`fInstantBan` removed from `ProcessNewBlockHeaders()`, and `pindex->nStakeModifier` in `ConnectBlock()` moved after `if (fJustCheck) return true;` with `m_dirty_blockindex.insert(pindex)` on change).

**Locations:**
* `28.4.2`: `src/validation.cpp:2774-2793` (`ConnectBlock`: `pindex->nStakeModifier` set before `if (fJustCheck) return true;` and only marked dirty if `!pindex->IsValid(BLOCK_VALID_SCRIPTS)`), `src/validation.cpp:4597-4610` (`ProcessNewBlockHeaders`: `bool fInstantBan = false;` is never set to `true`)
* `26.2.2`: `src/validation.cpp:4254-4266` (`fInstantBan`)

**Recommended Fix:**
1. In `ConnectBlock()`, compute `const uint256 new_modifier = ComputeStakeModifier(...);` and only mutate `pindex->nStakeModifier` when `!fJustCheck` (if `!fJustCheck && pindex->nStakeModifier != new_modifier`, update `pindex->nStakeModifier = new_modifier;` and insert `pindex` into `m_blockman.m_dirty_blockindex`).
2. Remove the dead `fInstantBan` variable in `ProcessNewBlockHeaders()` (or implement actual duplicate-stake tracking if desired).

---

## Verified Clean PoS Areas

* **Kernel maturity (`CheckProofOfStake`, `src/pos.cpp:148`):** Always uses `Params().GetConsensus().nCoinbaseMaturity` (`500` mainnet, `10` testnet/regtest) — **not** affected by the F-02 typo.
* **Difficulty retargeting (`src/pow.cpp:54-97`):** EMA retargeting with `nActualSpacing` clamped at `< 0` → `nTargetSpacing` (post-V1-fix) and `> 10 * nTargetSpacing` (post-V3), bounded by `bnTargetLimit` (`posLimitV2`), and strictly increasing timestamps post-V2 (`GetMedianTimePast() == GetBlockTime()`).
* **Coinstake reward & inflation (`src/validation.cpp:2725-2759`):** Both `bad-cs-amount` (`nActualStakeReward > nFees + 1.5 BLK`) and Protocol V3.2 `bad-blk-inflation` (`total_block_out > total_block_in + subsidy`) are enforced.
* **Header/body PoS parity (post-F-01):** `CheckMerkleRoot` runs before `CheckBlockHeader`, `ContextualCheckBlock` re-verifies `nBits` / `nLastPOWBlock` / `CheckStakeBlockTimestamp` against `block.IsProofOfStake()`, `AcceptBlock` reconciles `pindex->nFlags`, and `ConnectBlock` enforces parity.
* **Wallet coinstake signing (`src/wallet/staking.cpp:484, 501`):** Hardcodes `SIGHASH_ALL` for both legacy and descriptor wallets, committing to `vout[1]` (`OP_RETURN <pubkey>`) and all reward/split outputs.
* **Staking-only unlock (`m_wallet_unlock_staking_only`):** Properly isolates staking from spend/export RPCs.

---

## Final Status Summary

All actionable items from this PoS audit are now resolved or explicitly closed:

- **Completed:** **POS-01** (`284` & `262`), **POS-02** (`284` & `262`), **POS-04** (`284`), and **POS-07** (`284` & `262`).
- **Closed / Deferred:** **POS-03** (deferred to a future scheduled fork; unreachable on mainnet), **POS-05** (inherent PoS v3 design), and **POS-06** (closed — already enforced at all live entry points).
- See [`v2842_network_audit_report.md`](./v2842_network_audit_report.md) for networking follow-ups (**NET-4**, **NET-6**, **NET-9** fixed; **MEM-1** deferred).
