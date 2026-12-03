# Blackcoin More v28.4.2 — Networking Deep-Dive Audit Report

**Scope:** Diff-driven P2P and networking audit of `blackcoin-more-284` (`v28.x-dev`, HEAD `02a7cf559e`) compared against upstream `bitcoin-core-284` (`v28.4.0`) and `blackcoin-more-262` (`v26.2.2`, `master_bdev` `599173aee3`).

## Diff Surface Area (`bitcoin-core-284` → `blackcoin-more-284`)

| File | Changed Lines | Notes |
|---|---:|---|
| `src/net_processing.cpp` | 313 | Header spam filter, `ProcessNetBlock`, PoS `SER_POSMARKER`, `-blockunknownservices`, fixed feefilter, PoS timeouts |
| `src/netgroup.cpp` | 40 | `g_relax_network_mask` dev toggle |
| `src/blockencodings.cpp` / `.h` | 40 | PoS compact blocks (`vchBlockSig`, coinstake prefill) |
| `src/net_processing.h` | 23 | Header spam filter defaults, `block_unknown_services`, dead declaration |
| `src/net.cpp` / `.h` | 21 | `MAX_OUTBOUND = 16`, `-staking` guard on block-relay/anchors, `CDataStream` |
| `src/headerssync.cpp` / `.h` | 7 | `nFlags` in `CompressedHeader` (`52` bytes) |
| `src/protocol.h` | 4 | Comments (`NODE_NETWORK_LIMITED = 2700` blocks) |
| `src/protocol.cpp`, `addrman.*`, `txrequest.cpp`, `txorphanage.cpp`, `bip324.cpp` | **0** | Unmodified from Bitcoin Core 28.4.0 |

---

## Findings Summary

| ID | Severity | Status | File | Summary |
|---|---|---|---|---|
| **NET-4** | **MEDIUM** | **Open** | [`src/net_processing.cpp#L946`](../src/net_processing.cpp#L946) | `m_service_headers` (`CNodeHeaders`) is never evicted on normal disconnect — unbounded memory growth |
| **NET-6** | **MEDIUM** | **Open** | [`src/net_processing.cpp#L141-L143`](../src/net_processing.cpp#L141-L143) | `BLOCK_DOWNLOAD_TIMEOUT_BASE = 1` × `64s` = `64s` (10× tighter than Bitcoin Core's `600s`) |
| **NET-8** | **LOW** | **Open** | [`src/net_processing.h#L168-L170`](../src/net_processing.h#L168-L170) | Dead free-function declaration `ProcessNetBlock(...)` with no definition |
| **NET-5** | **MEDIUM** | **Fixed (`d11c18bc68`)** | [`src/net_processing.cpp#L6041-L6056`](../src/net_processing.cpp#L6041-L6056) | `MaybeSendFeefilter` now honors `MAX_MONEY` during IBD and switches to fixed `min_relay_feerate` on exit |
| **POS-2** | **MEDIUM** | **Fixed (`078dfc8fd1`, `37169bdf67`, `02a7cf559e` / `066ec5aa22`, `40e8886c02`, `599173aee3`)** | [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L130`](../src/pow.cpp#L101-L130) | `HasValidProofOfWork()` checks PoW (`GetPoWHash()`), PoS `nBits`, and post-V2 PoS timestamp mask; `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps during `PRESYNC` (both `28.4.2` & `26.2.2`) |
| **NET-7** | **MEDIUM** | **Fixed (`1455d9575a` / `f4c93f4dcf`)** | [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482) | `AcceptBlockHeader` now checks `GetLastCheckpoint()` (`<=`) both inside `BLOCK_FAILED_MASK` and for new headers (committed in both `28.4.2` and `26.2.2`) |
| **NET-2** | **INFO** | **Dev-branch only** | [`src/netgroup.cpp#L15`](../src/netgroup.cpp#L15) | `g_relax_network_mask = true` on `v28.x-dev` only (release `28.x` branch already has `false`; keep as merge checklist item) |
| **NET-3** | **INFO** | **Intentional** | [`src/net.cpp#L2618-L2629`](../src/net.cpp#L2618-L2629) | Default `-staking=true` skips `anchor`/`BLOCK_RELAY` slots — intentional for Blackcoin's small (~12 listening nodes) network |

> [!NOTE]
> **Other completed fixes in this cycle:**
> * `6c96b8d972` (`28.4`): removed redundant rolling-checkpoint timestamp check from `ProcessNetBlock`.
> * `11c167a0dc` (`28.4`) / `52355ccd6f` (`26.2`): `CheckProofOfStake()` now returns `BLOCK_INVALID_HEADER` on `stake-check-kernel-failed`; `CNodeHeaders` caps single-height repetition at `maxAvg * 2` (`20`); `AcceptBlockHeader` checks `GetLastCheckpoint()` before `older-than-checkpoint`.
> * **Watch item:** `11c167a0dc` moved `BLOCK_HEADER_SYNC` back to instant `Misbehaving()` in `28.4` (reverting #15) — monitor fresh `28.4` IBD logs to ensure honest peers aren't disconnected on benign `older-than-checkpoint` overlaps; in `26.2`, `52355ccd6f` kept `BLOCK_HEADER_SYNC` at `+1` point.
> * `ProcessNetBlock`'s bidirectional `nFlags` check (`ba608efa72`) and PoS `CMPCTBLOCK` `nFlags` were verified **SAFE** (`ReadBlockFromDisk` populates `BLOCK_PROOF_OF_STAKE` at [`src/node/blockstorage.cpp#L882-L883`](../src/node/blockstorage.cpp#L882-L883) in `28.4` and line `858` in `26.2`).

---

## Detailed Findings

### NET-2 [INFO — `v28.x-dev` only]: `g_relax_network_mask = true`

> [!NOTE]
> Intentional dev-testing setting on `v28.x-dev` only — the release `28.x` branch already has `g_relax_network_mask = false`. Keep as a merge/release checklist item so it never leaks into `28.x`.

* **Location:** [`src/netgroup.cpp#L15`](../src/netgroup.cpp#L15)

---

### NET-3 [INFO — Intentional small-network design]: `-staking=true` skips `BLOCK_RELAY` / anchor slots

> [!NOTE]
> Intentional for Blackcoin's small mainnet topology (~12 public listening nodes). With only ~12 reachable peers, reserving 2 of them as `BLOCK_RELAY`-only (especially via `m_anchors` before `OUTBOUND_FULL_RELAY`) would take ~17% of the listening network off tx/addr relay for staking nodes.

* **Location:** [`src/net.cpp#L2618-L2629`](../src/net.cpp#L2618-L2629)
* **Action:** Keep as-is.

---

### NET-4 [MEDIUM]: Unbounded memory growth in `m_service_headers` (`HeaderSpamFilter`)

* **Locations:**
  * Map definition: [`src/net_processing.cpp#L946`](../src/net_processing.cpp#L946)
  * Insertion: [`src/net_processing.cpp#L1410-L1415`](../src/net_processing.cpp#L1410-L1415)
  * Only cleanup site: [`src/net_processing.cpp#L5618-L5622`](../src/net_processing.cpp#L5618-L5622) (`MaybeDiscourageAndDisconnect`)
* **Root cause:** Every unique IP that sends headers allocates a `CNodeHeaders` entry holding up to `2,000` `std::map<int, int>` nodes (~96 KB per IP). `CleanAddressHeaders()` is **only** called when a peer is discouraged/banned — never on normal disconnect (`FinalizeNode`) or periodic pruning.
* **Impact:** On long-running public nodes (or under IP-rotation header spam), `m_service_headers` grows without bound.
* **Recommended fix:** Either evict entries in `FinalizeNode` (or after an inactivity timeout) and enforce a hard cap on `m_service_headers.size()`.

---

### NET-5 [MEDIUM — Fixed in `d11c18bc68`]: `MaybeSendFeefilter` ignored `MAX_MONEY` during IBD

* **Location:** [`src/net_processing.cpp#L6041-L6056`](../src/net_processing.cpp#L6041-L6056)
* **Root cause:** `MaybeSendFeefilter` previously set `currentFilter = MAX_MONEY` during IBD to suppress wasted tx `inv` traffic, then ignored `currentFilter` and unconditionally sent `m_mempool.m_opts.min_relay_feerate.GetFeePerK()`.
* **Resolution (`d11c18bc68`, `28.4` only — `26.2.2` was unaffected):** Sends `MAX_MONEY` during IBD and switches immediately (`m_next_send_feefilter = 0us`) to the fixed `min_relay_feerate` upon exiting IBD.

---

### NET-6 [MEDIUM]: `BLOCK_DOWNLOAD_TIMEOUT_BASE` is 10× tighter than Bitcoin Core (`64s` vs `600s`)

* **Locations:** [`src/net_processing.cpp#L141-L143`](../src/net_processing.cpp#L141-L143) and [`src/net_processing.cpp#L6508`](../src/net_processing.cpp#L6508)
* **Root cause:** Bitcoin Core computes `nPowTargetSpacing (600s) * (1.0 + 0.5 * nOtherPeers)` = **600s base (+300s/peer)**. Replacing `nPowTargetSpacing` with Blackcoin's `nTargetSpacing (64s)` without scaling `BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER` shrank the timeout to **64s base (+32s/peer)**.
* **Impact:** Slow or Tor peers delivering 16-block IBD batches can be prematurely disconnected during IBD.
* **Recommended fix:** Increase `BLOCK_DOWNLOAD_TIMEOUT_BASE` (e.g. `4.0` → `256s`, matching `STALE_CHECK_INTERVAL`) and `BLOCK_DOWNLOAD_TIMEOUT_PER_PEER` (e.g. `2.0` → `128s`), or align with `CHAIN_SYNC_TIMEOUT` (`512s`).

---

### NET-7 [MEDIUM — Fixed in `1455d9575a` / `f4c93f4dcf`]: Inbound `BLOCK_CACHED_INVALID` bypassed `GetLastCheckpoint()` on already-synced nodes

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482)
  * `26.2`: `src/validation.cpp#L4113-L4139`
* **Root cause:**
  * Commits `11c167a0dc` (`28.4`) and `52355ccd6f` (`26.2`) added `GetLastCheckpoint()` ahead of `older-than-checkpoint`, catching pre-`6,132,000` fork peers on fresh IBD nodes.
  * However, on already-synced nodes that had already cached `2eb4f5ca...` (height `6,131,636`) with `BLOCK_FAILED_VALID`, `AcceptBlockHeader` returned `BLOCK_CACHED_INVALID` before reaching `GetLastCheckpoint()`, allowing inbound fork peers to stay connected and loop headers (~195 MB / 8h).
* **Resolution (`1455d9575a` in `28.4`, `f4c93f4dcf` in `26.2`):**
  * Checks `GetLastCheckpoint()` (`<= pcheckpoint->nHeight`) inside `if (pindex->nStatus & BLOCK_FAILED_MASK)` and widens the new-header check from `<` to `<=`, returning `BLOCK_CHECKPOINT` (`bad-fork-prior-to-checkpoint` / `bad-fork-hardened-checkpoint`) while preserving standard `BLOCK_CACHED_INVALID` behavior for future post-checkpoint blocks.

---

### NET-8 [LOW]: Dead free-function declaration in `net_processing.h`

* **Location:** [`src/net_processing.h#L168-L170`](../src/net_processing.h#L168-L170)
* **Root cause:** `bool ProcessNetBlock(const CChainParams& chainparams, ...);` is an unused Qtum remnant with no definition (the real function is `PeerManagerImpl::ProcessNetBlock`).
* **Recommended fix:** Remove those 3 lines.

---

## PoS-Specific P2P Findings & Tuning Matrix

### POS-2 [MEDIUM — Fixed]: `HasValidProofOfWork()` & `PermittedDifficultyTransition()` stubs

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L130`](../src/pow.cpp#L101-L130), [`src/test/headers_sync_chainwork_tests.cpp#L29-L34`](../src/test/headers_sync_chainwork_tests.cpp#L29-L34)
  * `26.2`: `src/validation.cpp#L3874-L3891`, `src/pow.cpp#L89-L118`, `src/test/headers_sync_chainwork_tests.cpp#L29-L34`
* **Resolution (both `28.4.2` and `26.2.2`):**
  1. **`078dfc8fd1` / `066ec5aa22`:** `HasValidProofOfWork()` enforces `CheckProofOfWork(header.GetPoWHash(), header.nBits, consensusParams)` on PoW headers and compact `nBits` sanity (`!fNegative && !fOverflow && bnTarget != 0 && bnTarget <= max(posLimit, powLimit)`) on PoS headers (plus updated `headers_sync_chainwork_tests.cpp` to mine `GetPoWHash()`).
  2. **`37169bdf67` / `40e8886c02`:** `HasValidProofOfWork()` also rejects post-V2 PoS headers with unmasked timestamps (`(nTime & nStakeTimestampMask) != 0`).
  3. **`02a7cf559e` / `599173aee3`:** `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps during `PRESYNC` on mainnet (`height > nLastPOWBlock + 1`, skipping mixed PoW/PoS eras including testnet/signet/regtest where `nLastPOWBlock == 0x7fffffff`): `>= 0.75 * old_target` when `old_target <= posLimitV2`, and `>= min(old_target / 8, posLimitV2)` when `old_target > posLimitV2` (empirically verified against mainnet across pre-V1-fix `h=17,342` `0.1549×`, `h=38,426`, V1→V2 `h=319,002` `1b00ffff`, V3, and V3.2).

---

### Why Blackcoin PoS Needs Different P2P Settings vs. Bitcoin Core

| Mechanism / Constant | Bitcoin Core 28.4.0 (PoW, 600s) | Blackcoin More 28.4.2 (PoS, 64s) | Assessment |
|---|---|---|---|
| **PoS Header Anti-DoS** | `CheckProofOfWork` + `HeadersSyncState` | `HeaderSpamFilter` + Rolling Sync Checkpoints (`tip - 500`) + `HasValidProofOfWork` + `PermittedDifficultyTransition` | **Hardened (`POS-2` fixed)** — fix **NET-4** (`m_service_headers` memory cap) |
| **Compact Block Prefill** | CoinBase (`vtx[0]`) only | Marker (`vtx[0]`) + Coinstake (`vtx[1]`) + `vchBlockSig` | **Good design** (verified `ReadBlockFromDisk` sets `nFlags` at line 883) |
| **Fast-Relay (`NewPoWValidBlock`)** | Relays before `ConnectBlock` | Gated to PoW only (PoS waits for `CheckProofOfStake` in `ConnectBlock`) | **Correct for PoS** — prevents relaying invalid-kernel PoS blocks |
| **Outbound Slots** | `8` full-relay + `2` block-relay/anchors | `16` full-relay (`0` block-relay when `-staking=true`) | **Intentional** for ~12-node listening network so all reachable peers relay txs (**NET-3**) |
| **`STALE_RELAY_AGE_LIMIT`** | `30 days` | `10 hours` (~562 blocks ≈ `nCoinbaseMaturity = 500`) | **Well-tuned** for PoS |
| **`NODE_NETWORK_LIMITED_MIN_BLOCKS`** | `288` (~2 days) | `2700` (~2 days) / allow conn `1350` (~1 day) | **Well-tuned** for 64s blocks |
| **`CHAIN_SYNC_TIMEOUT` / `STALE_CHECK_INTERVAL`** | `20 min` / `10 min` | `512s` (8 blocks) / `256s` (4 blocks) | **Well-tuned** for 64s blocks |
| **`MAX_FUTURE_BLOCK_TIME`** | `2 hours` | `10 min` (`chain.h:30`) | **Well-tuned** for PoS (`nStakeTimestampMask = 16s`) |
| **`BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER`** | `600s` / `300s` | `64s` / `32s` | **Too tight** — increase for Tor/slow IBD peers (**NET-6**) |
| **Inbound Invalid-Fork Loop** | PoW minority fork stalls | PoS minority fork keeps mining every 64s (~195 MB / 8h loop) | **Fixed for pre-checkpoint forks (`NET-7`)** |
| **IBD Block-Index Memory (`6.135M` blocks)** | ~870k blocks (~180 MB `m_block_index`) | ~6.135M blocks (~1.64 GB `m_block_index` + ~1.7 GB single-batch `WriteBatchSync` spike) | **Optional future optimization:** chunk `WriteBatchSync` in `blockstorage.cpp` (e.g. 16,384 blocks/batch) to cut peak IBD RAM |

---

## Verified Clean Areas

* **BIP324 v2 P2P transport, AddrMan, TxRequest, Orphanage (`bip324.cpp`, `addrman.*`, `txrequest.cpp`, `txorphanage.cpp`, `protocol.cpp`):** 0 lines modified from Bitcoin Core 28.4.0.
* **Compact blocks (`blockencodings.cpp` / `.h`):** Clean PoS support — prefills both marker `vtx[0]` and coinstake `vtx[1]` (avoiding a guaranteed `getblocktxn` round-trip), serializes `vchBlockSig`, and computes `FillShortTxIDSelector()` with `SER_NETWORK` (no `SER_POSMARKER`).
* **Headers presync (`headerssync.cpp` / `.h`):** Clean 4-byte `nFlags` addition with updated `static_assert(sizeof(CompressedHeader) == 52)`.
* **`-blockunknownservices`:** Opt-in (`false` by default), checked before `SetServices()` and `addrman` insertion.
