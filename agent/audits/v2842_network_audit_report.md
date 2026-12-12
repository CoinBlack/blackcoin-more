# Blackcoin More v28.4.2 — Networking Deep-Dive Audit Report

**Scope:** Diff-driven P2P, networking, and live mainnet IBD audit of `blackcoin-more-284` (`v28.x-dev`, HEAD `d2929f991e`) compared against upstream `bitcoin-core-284` (`v28.4.0`) and `blackcoin-more-262` (`master_bdev`, HEAD `d2a09a422a`), validated end-to-end against fresh full mainnet IBDs through heights `6,135,872` and `6,136,397`.

## Diff Surface Area (`bitcoin-core-284` → `blackcoin-more-284`)

| File | Changed Lines | Notes |
|---|---:|---|
| `src/net_processing.cpp` | 413 | Header spam filter (bounded + replay fix), `ProcessNetBlock`, PoS `SER_POSMARKER`, `-blockunknownservices`, fixed feefilter, `NET-9` `INV` + presync fast-forward, PoS timeouts |
| `src/netgroup.cpp` | 40 | `g_relax_network_mask` dev toggle |
| `src/blockencodings.cpp` / `.h` | 40 | PoS compact blocks (`vchBlockSig`, coinstake prefill) |
| `src/net_processing.h` | 20 | Header spam filter defaults, `block_unknown_services` |
| `src/net.cpp` / `.h` | 15 | `MAX_OUTBOUND = 16`, `CDataStream` (`-staking` block-relay/anchor skip reverted in `c6b741caa4`) |
| `src/headerssync.cpp` / `.h` | 7 | `nFlags` in `CompressedHeader` (`52` bytes) |
| `src/protocol.h` | 4 | Comments (`NODE_NETWORK_LIMITED = 2700` blocks) |
| `src/protocol.cpp`, `addrman.*`, `txrequest.cpp`, `txorphanage.cpp`, `bip324.cpp` | **0** | Unmodified from Bitcoin Core 28.4.0 |

---

## Findings Summary

| ID | Severity | Status | File | Summary |
|---|---|---|---|---|
| **NET-9** | **HIGH** | **Fixed (`559b6217e5` / `63cbc72762`)** | [`src/net_processing.cpp#L4571-L4585`](../src/net_processing.cpp#L4571-L4585), [`src/net_processing.cpp#L3333-L3365`](../src/net_processing.cpp#L3333-L3365) | `INV` header-sync fallback now gated on preferred-download peers (unless `m_num_preferred_download_peers == 0`), stale `HeadersSyncState` fast-forwards from `m_best_header->pprev` once `m_best_header` meets `min_work`, and `28.4` restores `CHAIN_SYNC_TIMEOUT{20min}` |
| **MEM-1** | **INFO** | **Deferred (keep atomic)** | [`src/node/blockstorage.cpp#L81-L92`](../src/node/blockstorage.cpp#L81-L92) | One-time `~1.8 GiB` IBD spike from atomic `BlockTreeDB::WriteBatchSync()` (`22s`); drops to `1.83 GiB` (`Swap: 0`) on restart — kept atomic (matching Core/Qtum) to avoid mid-flush crash corruption |
| **NET-4** | **MEDIUM** | **Fixed (`d2929f991e` / `d2a09a422a`)** | [`src/net_processing.cpp#L582-L609`](../src/net_processing.cpp#L582-L609), [`src/net_processing.cpp#L1422-L1464`](../src/net_processing.cpp#L1422-L1464) | Bounded `m_service_headers` at `1,024` entries (`1h` idle TTL + oldest eviction), fixed `addPoint()` lowest-height replay reset, and fixed `26.2` `ServiceHeaders(pfrom.addr)` key bug |
| **NET-6** | **MEDIUM** | **Fixed (`14459f0340` / `e7f297cb6f`)** | [`src/net_processing.cpp#L140-L145`](../src/net_processing.cpp#L140-L145) | Scaled `BLOCK_DOWNLOAD_TIMEOUT_BASE` (`1` → `4`, `256s`) and `BLOCK_DOWNLOAD_TIMEOUT_PER_PEER` (`0.5` → `2`, `+128s`/peer) for 64s block spacing in both `28.4` and `26.2` |
| **NET-8** | **LOW** | **Fixed (`4323b9009e` / `c64ecff130`)** | [`src/net_processing.h`](../src/net_processing.h) | Removed dead free-function declaration `ProcessNetBlock(...)` (pre-`PeerManagerImpl` Qtum remnant) in both `28.4` and `26.2` |
| **NET-5** | **MEDIUM** | **Fixed (`d11c18bc68`)** | [`src/net_processing.cpp#L6075-L6110`](../src/net_processing.cpp#L6075-L6110) | `MaybeSendFeefilter` now honors `MAX_MONEY` during IBD and switches to fixed `min_relay_feerate` on exit |
| **POS-2** | **MEDIUM** | **Fixed (`5f1b33d6cf` / `bcdaaadc80`)** | [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L132`](../src/pow.cpp#L101-L132) | `HasValidProofOfWork()` checks PoW (`GetPoWHash()`), PoS `nBits`, and post-V2 PoS timestamp mask; `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps with compact-rounded `posLimitV2` — verified end-to-end on full fresh mainnet IBD |
| **NET-7** | **MEDIUM** | **Fixed (`1455d9575a` / `d08fee64d8`)** | [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482) | `AcceptBlockHeader` enforces `GetLastCheckpoint()` (`<=`) both inside `BLOCK_FAILED_MASK` and for new headers — verified live rejecting pre-V3.2 fork peers on contact at height `6,131,636` |
| **NET-2** | **INFO** | **Dev-branch only** | [`src/netgroup.cpp#L15`](../src/netgroup.cpp#L15) | `g_relax_network_mask = true` on `v28.x-dev` only (release `28.x` branch already has `false`; keep as merge checklist item) |
| **NET-3** | **INFO** | **Reverted (`c6b741caa4` / `H2`)** | [`src/net.cpp#L2618-L2627`](../src/net.cpp#L2618-L2627) | `-staking=true` previously skipped `anchor`/`BLOCK_RELAY` slots; reverted in `H2` (`c6b741caa4`) to restore eclipse-attack protection for staking nodes |

> [!NOTE]
> **Other completed fixes in this cycle:**
> * `6c96b8d972` (`28.4`): removed redundant rolling-checkpoint timestamp check from `ProcessNetBlock`.
> * `11c167a0dc` (`28.4`) / `51631dbbf9` (`26.2`): `CheckProofOfStake()` now returns `BLOCK_INVALID_HEADER` on `stake-check-kernel-failed`; `CNodeHeaders` caps single-height repetition at `maxAvg * 2` (`20`); `AcceptBlockHeader` checks `GetLastCheckpoint()` before `older-than-checkpoint`.
> * **Watch item:** `11c167a0dc` moved `BLOCK_HEADER_SYNC` back to instant `Misbehaving()` in `28.4` (reverting #15) — monitor fresh `28.4` IBD logs to ensure honest peers aren't disconnected on benign `older-than-checkpoint` overlaps; in `26.2`, `51631dbbf9` kept `BLOCK_HEADER_SYNC` at `+1` point.
> * `ProcessNetBlock`'s bidirectional `nFlags` check (`ba608efa72`) and PoS `CMPCTBLOCK` `nFlags` were verified **SAFE** (`ReadBlockFromDisk` populates `BLOCK_PROOF_OF_STAKE` at [`src/node/blockstorage.cpp#L882-L883`](../src/node/blockstorage.cpp#L882-L883) in `28.4` and line `858` in `26.2`).

---

## Detailed Findings

### NET-9 [HIGH — Fixed in `559b6217e5` / `63cbc72762`]: Unbounded `INV`-triggered parallel `HeadersSyncState` + stale `REDOWNLOAD` Scrypt CPU starvation during IBD

* **Locations:**
  * `INV` fallback: `28.4` [`src/net_processing.cpp#L4571-L4585`](../src/net_processing.cpp#L4571-L4585) / `26.2` `src/net_processing.cpp#L4181-L4195`
  * Stale `HeadersSyncState` fast-forward: `28.4` [`src/net_processing.cpp#L3333-L3365`](../src/net_processing.cpp#L3333-L3365) / `26.2` `src/net_processing.cpp#L3110-L3142`
  * `CHAIN_SYNC_TIMEOUT` (`20min`): `28.4` [`src/net_processing.cpp#L75-L76`](../src/net_processing.cpp#L75-L76) / `26.2` `src/net_processing.cpp#L70`
  * Round-robin single-message loop: `28.4` [`src/net.cpp#L2940`](../src/net.cpp#L2940) / `26.2` `src/net.cpp#L2901-L2938`
  * V1 Scrypt header hash: [`src/primitives/block.cpp#L14-L26`](../src/primitives/block.cpp#L14-L26)
* **Root cause (confirmed across two live fresh mainnet IBDs):**
  1. **Bitcoin Core's 10-minute-block `INV` assumption breaks on 64-second PoS:** `SendMessages()` tries to sync initial headers from a single outbound peer (`nSyncStarted == 0`), but `ProcessMessage(INV)` adds one new headers-sync peer per distinct block `INV` hash (`!peer->m_inv_triggered_getheaders_before_sync && *best_block != m_last_block_inv_triggering_headers_sync`) with **no outbound/preferred-peer check**. On Bitcoin (600s blocks, ~870k SHA256d headers), initial header sync finishes in 1–2 min so at most 0–1 extra peers trigger. On Blackcoin (64s blocks, 6.136M headers, 319k Scrypt headers, plus a live pre-V3.2 fork producing a second stream of distinct block `INV` hashes every 64s), ~31–40 distinct `INV` hashes arrive during initial `PRESYNC` (`28m20s` observed on Dec 4, `15:00:36Z -> 15:28:55Z`) — locking **31–41 peers (mostly inbound)** into `HeadersSyncState` from height `0`.
  2. **Stale `HeadersSyncState` was never aborted once `m_best_header` synced:** Before `NET-9`, `ProcessHeadersMessage()` called `IsContinuationOfLowWorkHeadersSync()` unconditionally *before* `IsAncestorOfBestHeaderOrTip()`. Even after fast outbound peers synced all `6,135,510` / `6,136,397` headers, every boot-time peer trapped in `HeadersSyncState` ground through **all 6.136M headers twice** (`PRESYNC` ~528 MB + `REDOWNLOAD` ~528 MB ≈ **`~1.05 GB/peer`**), and pre-checkpoint fork peers did not hit `bad-fork-prior-to-checkpoint` (height `6,131,636`) until `REDOWNLOAD` crawled all the way from `0` to `6,131,636`. (In the Dec 4 pre-patch `28.4.2` IBD run, `peer=80` remained stuck at `presynced_headers: 4,255,379` long after `m_best_header` reached `6,136,397`.)
  3. **Synchronized Scrypt `REDOWNLOAD` + 1-message-per-peer round-robin starvation:** In Blackcoin, PoW ended at block `10,000`, **but `CBlockHeader::GetHash()` runs `scrypt_1024_1_1_256()` for every Protocol V1 block (`nVersion <= 6`, heights `0..319,000`)** until Protocol V2 (`nVersion = 7` at height `319,001`). During `REDOWNLOAD`, `GetHash()` executes **4× per header** (`CheckHeadersAreContinuous`, `ValidateAndStoreRedownloadedHeader`, `PopHeadersReadyForAcceptance`, `AcceptBlockHeader`) = **8,000 Scrypt hashes per 2,000-header batch** (`~0.8–0.9s` on a single core vs `234 ms` in `PRESYNC`). When ~13+ peers enter `REDOWNLOAD` `0..319,000` simultaneously, each round-robin pass of `ThreadMessageHandler()` (which pops **1 message per peer**) stretches to **~8–10 seconds**, throttling honest block peers to 1 block per ~10s (`pingwait = 33–160s`, queued behind 16 `BLOCK` messages in `vRecvMsg`).
* **Live IBD proof (pre-fix baselines):**
  * With 41 stuck peers in `PRESYNC`/`REDOWNLOAD` (13 simultaneously below height `320,000`), live IBD throughput collapsed to **`0.4–0.8 blk/s`** (`+9` blocks in `10.6s`, honest peer `pingwait = 33–160s`, `472 KB/s` wasted header traffic). Disconnecting those 41 stuck peers jumped IBD **~3,000×** to **`1,280.3 blk/s`** (`pingwait = 0.0s`, finishing the remaining 3.18M blocks in 37 min).
  * In the Dec 4 `28.4.2` pre-`NET-9` live IBD run through height `6,136,397`, `PRESYNC` took `28m20s` across `31` `INV`-triggered peers; `NET-7` immediately rejected fork peers (`peer=83`, `peer=48`, `115..119`) at `6,131,636`, while trailing `peer=80` remained pinned in `PRESYNC` (`4,255,379` headers).
* **Cross-check (`bitcoin-core-284` vs `qtum` vs `blackcoin-more-284` / `26.2`):**
  * `ProcessMessage(INV)` fallback, `ProcessHeadersMessage` ordering, and `ThreadMessageHandler()` 1-message-per-peer round-robin were inherited verbatim from `bitcoin-core-284` / `qtum`. Neither hits this bottleneck because both use pure SHA256d (~0.2 µs) for `CBlockHeader::GetHash()`, whereas Blackcoin executes `scrypt_1024_1_1_256()` (~117 µs, ~600× slower) across all `319,000` Protocol V1 (`nVersion <= 6`) blocks.
  * *(Note: Qtum's `CheckPoSHeadersAreContinuous()` enforces strict `nTime > nTimePrev`, which must **not** be copied onto Blackcoin's V1 history because historical V1 blocks have non-monotonic timestamps such as `318999 (1407053678) > 319000 (1407053625)`.)*
* **Resolution (`559b6217e5` in `28.4`, `63cbc72762` in `26.2`) & Code Review Notes:**
  1. **`ProcessMessage(INV)` (`28.4`: `#L4572`, `26.2`: `#L4182`):** Gates the `!state.fSyncStarted` fallback on `(state.fPreferredDownload || m_num_preferred_download_peers == 0)`, matching `SendMessages()` policy with zero new locks and preserving `p2p_initial_headers_sync.py` (inbound-only test peers where `m_num_preferred_download_peers == 0`).
  2. **`ProcessHeadersMessage()` (`28.4`: `#L3333-L3365`, `26.2`: `#L3110-L3142`):** Runs after `nCount == 0` (`L3291`) and `CheckHeadersPoW()` (`L3312`); checks `peer.m_headers_sync != nullptr`, keeps `cs_main` strictly disjoint from `peer.m_headers_sync_mutex` -> `m_headers_presync_mutex` (exact lock order of `L3296-L3300`), verifies `m_best_header->nChainWork >= min_work`, checks `last_known != nullptr && last_known != m_chainman.m_best_header && IsAncestorOfBestHeaderOrTip(last_known)`, updates block availability (`UpdateBlockAvailability`), resets `peer.m_headers_sync`, erases stale `m_headers_presync_stats[pfrom.GetId()]`, clears `m_last_getheaders_timestamp`, and immediately sends `GETHEADERS` from `m_best_header->pprev` (so honest tip peers return 1 non-empty header to confirm tip). Unknown headers (`last_known == nullptr`, e.g., minority forks or `p2p_headers_sync_with_minchainwork.py` / `p2p_dos_header_tree.py`) are left untouched.
  3. **`CHAIN_SYNC_TIMEOUT` restored to `20min` (`28.4` `559b6217e5` `#L75-L76`, matching `26.2` `#L70`):** Avoids `512s` mid-`PRESYNC` eviction churn on `6.136M` headers and aligns with Bitcoin Core, Qtum, and `test/functional/p2p_outbound_eviction.py#L27`.
  * **Remaining minor caveats (watch / follow-up):**
    * With `MAX_OUTBOUND_FULL_RELAY_CONNECTIONS = 16`, up to `16` outbound `fPreferredDownload` peers can still enter `HeadersSyncState` on distinct 64s block/fork `INV`s during initial `PRESYNC` (far smaller than `40+` inbound+outbound peers, and aborted by Part 2 once the fastest peer populates `m_best_header`).
    * Because full 6.136M `PRESYNC` took `28m20s` on live mainnet (`> 20min + 2min = 22min`), slow/Tor outbound peers taking `> 22min` in initial `PRESYNC` can still trigger `ConsiderEviction()` (`#L5753-L5811`) unless active `peer.m_headers_sync` is explicitly exempted there.

---

### MEM-1 [INFO — Deferred (keep atomic)]: Unchunked `BlockTreeDB::WriteBatchSync()` causes one-time ~1.8 GiB IBD RAM spike

* **Locations:**
  * `28.4`: [`src/node/blockstorage.cpp#L81-L92`](../src/node/blockstorage.cpp#L81-L92) (`WriteBatchSync`), [`src/node/blockstorage.cpp#L353-L405`](../src/node/blockstorage.cpp#L353-L405) (`WriteBlockIndexDB` / `LoadBlockIndexDB`)
  * `26.2`: `src/node/blockstorage.cpp#L71-L82`
  * Contrast with `DB_HEAD_BLOCKS`-journaled `16 MiB` coin writes: [`src/txdb.cpp#L110-L148`](../src/txdb.cpp#L110-L148)
* **Live fresh mainnet IBD measurements (6.135M blocks on 8 GB Linux host):**

| Metric | End of IBD (before restart) | After clean restart | Delta |
|---|---:|---:|---:|
| `Pss_Anon` (heap in RAM) | 2.96 GiB | **1.83 GiB** | -1.13 GiB |
| `Swap` | 1.23 GiB | **0 kB** | -1.23 GiB |
| **Total anonymous heap** | **4.19 GiB** | **1.83 GiB** | **-2.36 GiB** |
| `RSS` (`%MEM`) | 4.24 GiB (58.4%) | **1.91 GiB (26.3%)** | -2.33 GiB |

* **Root cause:**
  * The UTXO cache (`CCoinsViewDB::BatchWrite`) is **already** chunked into `16.00 MiB` partial batches and flushed cleanly 8 times during IBD (`~693–703 MB` in `4.1–4.9s`) plus `543.2 MiB` on shutdown (`3.88s` across 15 partial batches).
  * By contrast, `BlockTreeDB::WriteBatchSync()` writes all dirty entries in one atomic `WriteBatch(batch, true)` — on the first hourly flush after syncing 6.135M headers, it took **`21,990.91 ms` (22s)** to serialize all 6.135M dirty `CBlockIndex` entries (`~860 MB` `CDBBatch` + `~860 MB` LevelDB memtable) while `m_dirty_blockindex` held 6.135M `std::set` nodes (`~295 MB`).
  * `glibc` malloc retains these fragmented arena pages after freeing them (forcing `1.23 GiB` into Swap on an 8 GB host), whereas restarting drops anonymous heap directly to **`1.83 GiB` (`Swap: 0 kB`, flat)** — proving **no continuous per-block memory leak** (`~1.60 GiB` is the permanent `m_block_index` + `vChain` footprint for 6.135M × 176 B `CBlockIndex`).
* **Decision — Deferred (keep atomic, matching `bitcoin-core-284` and `qtum`):**
  * Neither Bitcoin Core nor Qtum chunks `WriteBatchSync()` because `BlockTreeDB` has no multi-batch crash journal (unlike `CCoinsViewDB`'s `DB_HEAD_BLOCKS` transition marker in `txdb.cpp`).
  * `m_dirty_blockindex` is a `std::set<CBlockIndex*>` ordered by pointer address (not height), so splitting `WriteBatchSync()` risks persisting a child `CBlockIndex` before its parent or mismatching `DB_BLOCK_FILES` / `DB_LAST_BLOCK` on mid-flush power loss — potentially breaking `LoadBlockIndexDB()` and forcing a `-reindex`.
  * Because the spike occurs only **once** during a fresh IBD from height `0` (hourly writes post-IBD take `1–4 ms`, steady-state RAM is `1.83 GiB`), preserving LevelDB write atomicity is the safer trade-off.

---

### NET-2 [INFO — `v28.x-dev` only]: `g_relax_network_mask = true`

> [!NOTE]
> Intentional dev-testing setting on `v28.x-dev` only — the release `28.x` branch already has `g_relax_network_mask = false`. Keep as a merge/release checklist item so it never leaks into `28.x`.

* **Location:** [`src/netgroup.cpp#L15`](../src/netgroup.cpp#L15)

---

### NET-3 [INFO — Reverted in `c6b741caa4` (`H2`)]: `-staking=true` previously skipped `BLOCK_RELAY` / anchor slots

> [!NOTE]
> Initially kept for Blackcoin's small mainnet topology, then **reverted in rebase-audit commit `c6b741caa4` (`H2`)** so staking nodes once again maintain the 2 `BLOCK_RELAY` / `anchors.dat` outbound connections for eclipse-attack resistance (matching Bitcoin Core and `v26.2`).

* **Location:** [`src/net.cpp#L2618-L2627`](../src/net.cpp#L2618-L2627)
* **Action:** Resolved (`c6b741caa4`).

---

### NET-4 [MEDIUM — Fixed in `d2929f991e` / `d2a09a422a`]: `m_service_headers` (`HeaderSpamFilter`) unbounded growth, `addPoint()` replay reset, and `26.2` `GetAddrLocal()` key bug

* **Locations:**
  * `28.4`: `CNodeHeaders` [`src/net_processing.cpp#L511-L609`](../src/net_processing.cpp#L511-L609), map [`src/net_processing.cpp#L958`](../src/net_processing.cpp#L958), helpers [`src/net_processing.cpp#L1422-L1479`](../src/net_processing.cpp#L1422-L1479), lookup [`src/net_processing.cpp#L1889`](../src/net_processing.cpp#L1889) (`pfrom.addr`), cleanup [`src/net_processing.cpp#L5711`](../src/net_processing.cpp#L5711) (`MaybeDiscourageAndDisconnect`)
  * `26.2`: `CNodeHeaders` `src/net_processing.cpp#L491-L587`, map `src/net_processing.cpp#L857`, helpers `src/net_processing.cpp#L1254-L1309`, lookup `src/net_processing.cpp#L1686` (`pfrom.addr`), cleanup `src/net_processing.cpp#L5313`
* **Cross-check (`bitcoin-core-284` vs `qtum` vs `blackcoin-more-284` / `26.2`):**
  * Does not exist in `bitcoin-core-284` (ported from Qtum).
  * `qtum` (`time/core28`) has the same unbounded `m_service_headers`, the same `addPoint()` eviction order bug (`L560-L575`), and still passes `pfrom.GetAddrLocal()` (`L1839`).
  * `blackcoin-more-284` previously fixed `pfrom.GetAddrLocal()` → `pfrom.addr` and raised `DEFAULT_HEADER_SPAM_FILTER_MAX_SIZE` to `2000`, whereas `blackcoin-more-262` still had `pfrom.GetAddrLocal()` (shared local-IP bucket bug, especially severe with Blackcoin's `maxCount >= 20` check).
* **Root causes (3 distinct issues):**
  1. **Unbounded `m_service_headers` growth:** Every unique IP sending a post-IBD header inserted a `CNodeHeaders` entry (up to `2,000` `std::map<int, int>` nodes ≈ `~96 KB` per IP in `28.4`), only evicted in `MaybeDiscourageAndDisconnect()`.
  2. **CRITICAL `26.2`-only bug (`pfrom.GetAddrLocal()`):** Keyed all peers into a single shared local-IP bucket, risking false-positive `"header-spam"` bans once 20 honest peers announce the same block height, and making `CleanAddressHeaders(pnode.addr)` a no-op.
  3. **`CNodeHeaders::addPoint()` lowest-height replay bypass:** Erased `points.begin()` *before* `points.find(height)`, resetting the lowest height's counter to `1` on replay when full.
* **Resolution (`d2929f991e` in `28.4`, `d2a09a422a` in `26.2`):**
  1. Added `last_updated` tracking (`Touch()` / `LastUpdated()`) on `CNodeHeaders` and bounded `m_service_headers` at `MAX_SERVICE_HEADERS_ENTRIES = 1024` (pruning entries idle `> 1h`, or evicting the oldest entry if still at capacity) — keeping voluntary-reconnect spam protection intact while capping memory and bounding `CleanAddressHeaders()`.
  2. Fixed `CNodeHeaders::addPoint()` to increment existing heights in place before evicting `points.begin()` for new distinct heights.
  3. Fixed `26.2` `ProcessNetBlockHeaders` to key `ServiceHeaders()` by `pfrom.addr` instead of `pfrom.GetAddrLocal()`.

---

### NET-5 [MEDIUM — Fixed in `d11c18bc68`]: `MaybeSendFeefilter` ignored `MAX_MONEY` during IBD

* **Location:** [`src/net_processing.cpp#L6075-L6110`](../src/net_processing.cpp#L6075-L6110)
* **Root cause:** `MaybeSendFeefilter` previously set `currentFilter = MAX_MONEY` during IBD to suppress wasted tx `inv` traffic, then ignored `currentFilter` and unconditionally sent `m_mempool.m_opts.min_relay_feerate.GetFeePerK()`.
* **Resolution (`d11c18bc68`, `28.4` only — `26.2.2` was unaffected):** Sends `MAX_MONEY` during IBD and switches immediately (`m_next_send_feefilter = 0us`) to the fixed `min_relay_feerate` upon exiting IBD.

---

### NET-6 [MEDIUM — Fixed in `14459f0340` / `e7f297cb6f`]: `BLOCK_DOWNLOAD_TIMEOUT_BASE` was 10× tighter than Bitcoin Core (`64s` vs `600s`)

* **Locations:**
  * `28.4`: [`src/net_processing.cpp#L140-L145`](../src/net_processing.cpp#L140-L145) and [`src/net_processing.cpp#L6542-L6550`](../src/net_processing.cpp#L6542-L6550)
  * `26.2`: `src/net_processing.cpp#L136-L141` and `src/net_processing.cpp#L6142-L6150`
* **Root cause:** Bitcoin Core computes `nPowTargetSpacing (600s) * (1.0 + 0.5 * nOtherPeers)` = **600s base (+300s/peer)**. Replacing `nPowTargetSpacing` with Blackcoin's `nTargetSpacing (64s)` without scaling `BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER` shrank the timeout to **64s base (+32s/peer)** (same unscaled `1` / `0.5` pattern in Qtum), leaving minimal margin for slow/Tor peers or disk flushes during IBD.
* **Resolution (`14459f0340` in `28.4`, `e7f297cb6f` in `26.2`):** Scaled `BLOCK_DOWNLOAD_TIMEOUT_BASE` to `4` (`256s` base) and `BLOCK_DOWNLOAD_TIMEOUT_PER_PEER` to `2` (`+128s`/peer) with inline documentation, while leaving the separate 2s `BLOCK_STALLING_TIMEOUT` intact for unresponsive peers. Verified no functional tests depend on the old `64s` value.

---

### NET-7 [MEDIUM — Fixed in `1455d9575a` / `d08fee64d8`]: Inbound `BLOCK_CACHED_INVALID` bypassed `GetLastCheckpoint()` on already-synced nodes

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482)
  * `26.2`: `src/validation.cpp#L4113-L4139`
* **Root cause:**
  * Commits `11c167a0dc` (`28.4`) and `51631dbbf9` (`26.2`) added `GetLastCheckpoint()` ahead of `older-than-checkpoint`, catching pre-`6,132,000` fork peers on fresh IBD nodes.
  * However, on already-synced nodes that had already cached `2eb4f5ca...` (height `6,131,636`) with `BLOCK_FAILED_VALID`, `AcceptBlockHeader` returned `BLOCK_CACHED_INVALID` before reaching `GetLastCheckpoint()`, allowing inbound fork peers to stay connected and loop headers (~195 MB / 8h).
* **Resolution (`1455d9575a` in `28.4`, `d08fee64d8` in `26.2`):**
  * Checks `GetLastCheckpoint()` (`<= pcheckpoint->nHeight`) inside `if (pindex->nStatus & BLOCK_FAILED_MASK)` and widens the new-header check from `<` to `<=`, returning `BLOCK_CHECKPOINT` (`bad-fork-prior-to-checkpoint` / `bad-fork-hardened-checkpoint`) while preserving standard `BLOCK_CACHED_INVALID` behavior for future post-checkpoint blocks.
  * **Verified live on mainnet:** every pre-V3.2 fork peer (`peer=83`, `peer=48`, `115..119`) is immediately rejected and disconnected at height `6,131,636`.

---

### NET-8 [LOW — Fixed in `4323b9009e` / `c64ecff130`]: Dead free-function declaration in `net_processing.h`

* **Locations:**
  * `28.4`: [`src/net_processing.h#L165-L168`](../src/net_processing.h#L165-L168) (removed `-4` lines)
  * `26.2`: `src/net_processing.h#L127-L130` (removed `-3` lines)
* **Root cause:** `bool ProcessNetBlock(const CChainParams& chainparams, ...);` was a pre-`PeerManagerImpl` Qtum header remnant (originally from Qtum `56da631480` in 2021, already deleted in current `qtum/src/net_processing.h`) with no definition or callers — the real function is the private member `PeerManagerImpl::ProcessNetBlock(...)`.
* **Resolution (`4323b9009e` in `28.4`, `c64ecff130` in `26.2`):** Removed the unused declaration from `src/net_processing.h` in both repos.

---

## PoS-Specific P2P Findings & Tuning Matrix

### POS-2 [MEDIUM — Fixed]: `HasValidProofOfWork()` & `PermittedDifficultyTransition()` stubs

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L132`](../src/pow.cpp#L101-L132), [`src/test/headers_sync_chainwork_tests.cpp#L29-L34`](../src/test/headers_sync_chainwork_tests.cpp#L29-L34)
  * `26.2`: `src/validation.cpp#L3874-L3891`, `src/pow.cpp#L89-L120`, `src/test/headers_sync_chainwork_tests.cpp#L29-L34`
* **Resolution (both `28.4.2` and `26.2.2`):**
  1. **`078dfc8fd1` / `5387035b47`:** `HasValidProofOfWork()` enforces `CheckProofOfWork(header.GetPoWHash(), header.nBits, consensusParams)` on PoW headers and compact `nBits` sanity (`!fNegative && !fOverflow && bnTarget != 0 && bnTarget <= max(posLimit, powLimit)`) on PoS headers (plus updated `headers_sync_chainwork_tests.cpp` to mine `GetPoWHash()`).
  2. **`37169bdf67` / `9344efc8e9`:** `HasValidProofOfWork()` also rejects post-V2 PoS headers with unmasked timestamps (`(nTime & nStakeTimestampMask) != 0`).
  3. **`02a7cf559e` / `2604223804` + compact-rounding fix `5f1b33d6cf` / `bcdaaadc80`:** `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps during `PRESYNC` on mainnet (`height > nLastPOWBlock + 1`, skipping mixed PoW/PoS eras including testnet/signet/regtest where `nLastPOWBlock == 0x7fffffff`): `>= 0.75 * old_target` when `old_target <= pos_limit_v2`, and `>= min(old_target / 8, pos_limit_v2)` when `old_target > pos_limit_v2`, with `pos_limit_v2.SetCompact(pos_limit_v2.GetCompact())` matching the compact representation of block `319,002` (`0x1b00ffff`).
  4. **Verified live on mainnet:** completed full fresh mainnet IBD from genesis through heights `6,135,872` and `6,136,397` cleanly.

---

### Why Blackcoin PoS Needs Different P2P Settings vs. Bitcoin Core

| Mechanism / Constant | Bitcoin Core 28.4.0 (PoW, 600s) | Blackcoin More 28.4.2 (PoS, 64s) | Assessment |
|---|---|---|---|
| **PoS Header Anti-DoS** | `CheckProofOfWork` + `HeadersSyncState` | `HeaderSpamFilter` + Rolling Sync Checkpoints (`tip - 500`) + `HasValidProofOfWork` + `PermittedDifficultyTransition` | **Hardened (`POS-2`, `NET-4`, `NET-9` fixed)** |
| **Initial Headers Sync (`INV` fallback + Scrypt `REDOWNLOAD`)** | 600s blocks, ~870k SHA256d headers (0–1 extra peers) | 64s blocks, 6.136M headers, 319k Scrypt headers | **Fixed (`NET-9`: `559b6217e5` / `63cbc72762`)**: outbound-preferred `INV` fallback + stale `HeadersSyncState` fast-forward from `m_best_header->pprev` |
| **Compact Block Prefill** | CoinBase (`vtx[0]`) only | Marker (`vtx[0]`) + Coinstake (`vtx[1]`) + `vchBlockSig` | **Good design** (verified `ReadBlockFromDisk` sets `nFlags` at line 883) |
| **Fast-Relay (`NewPoWValidBlock`)** | Relays before `ConnectBlock` | Gated to PoW only (PoS waits for `CheckProofOfStake` in `ConnectBlock`) | **Correct for PoS** — prevents relaying invalid-kernel PoS blocks |
| **Outbound Slots** | `8` full-relay + `2` block-relay/anchors | `16` full-relay + `2` block-relay/anchors | **Restored (`H2`, `c6b741caa4`)** — staking nodes keep `BLOCK_RELAY`/anchor eclipse protection (**NET-3**) |
| **`STALE_RELAY_AGE_LIMIT`** | `30 days` | `10 hours` (~562 blocks ≈ `nCoinbaseMaturity = 500`) | **Well-tuned** for PoS |
| **`NODE_NETWORK_LIMITED_MIN_BLOCKS`** | `288` (~2 days) | `2700` (~2 days) / allow conn `1350` (~1 day) | **Well-tuned** for 64s blocks |
| **`CHAIN_SYNC_TIMEOUT` / `STALE_CHECK_INTERVAL`** | `20 min` / `10 min` | `20 min` (`559b6217e5`) / `256s` (4 blocks) | **Aligned (`20 min`)** with `26.2`, Core, and `p2p_outbound_eviction.py`; still watch slow `PRESYNC` peers `> 22 min` |
| **`MAX_FUTURE_BLOCK_TIME`** | `2 hours` | `10 min` (`chain.h:30`) | **Well-tuned** for PoS (`nStakeTimestampMask = 16s`) |
| **`BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER`** | `600s` / `300s` | `256s` / `128s` (`14459f0340` / `e7f297cb6f`) | **Fixed (`NET-6`)** — scaled `4` / `2` for 64s spacing; 2s `BLOCK_STALLING_TIMEOUT` intact |
| **Inbound Invalid-Fork Loop** | PoW minority fork stalls | PoS minority fork keeps mining every 64s (~195 MB / 8h loop) | **Fixed for pre-checkpoint forks (`NET-7`)** |
| **IBD Block-Index Memory (`6.135M` blocks)** | ~870k blocks (~180 MB `m_block_index`) | 6.135M blocks (**1.83 GiB** steady-state baseline + one-time **~1.8 GiB** atomic `WriteBatchSync` IBD spike) | **Deferred (`MEM-1`)**: keep `WriteBatchSync` atomic (matching Core/Qtum) to avoid mid-flush crash corruption |

---

## Verified Clean Areas

* **BIP324 v2 P2P transport, AddrMan, TxRequest, Orphanage (`bip324.cpp`, `addrman.*`, `txrequest.cpp`, `txorphanage.cpp`, `protocol.cpp`):** 0 lines modified from Bitcoin Core 28.4.0.
* **Compact blocks (`blockencodings.cpp` / `.h`):** Clean PoS support — prefills both marker `vtx[0]` and coinstake `vtx[1]` (avoiding a guaranteed `getblocktxn` round-trip), serializes `vchBlockSig`, and computes `FillShortTxIDSelector()` with `SER_NETWORK` (no `SER_POSMARKER`). Follow-up items tracked in [`CompactBlockFix.md`](CompactBlockFix.md): (1) ~~fuzz harness `available.insert(1)` for PoS in `src/test/fuzz/partially_downloaded_block.cpp`~~ *(fixed)*, (2) ~~`bad-blk-signature` → `READ_STATUS_FAILED` fallback in `FillBlock()` (+ `vchBlockSig` 73-byte size cap in `InitData()`)~~ *(fixed)*, (3) ~~populate `m_most_recent_*` caches for PoS blocks in `BlockConnected()` (keeping `769e46230d` intact)~~ *(fixed)*, (4) ~~`if (!shorttxids.empty())` guard in `InitData()`~~ *(fixed)*, and (5) PoS unit tests in `blockencodings_tests.cpp`.
* **Headers presync (`headerssync.cpp` / `.h`):** Clean 4-byte `nFlags` addition with updated `static_assert(sizeof(CompressedHeader) == 52)`.
* **`-blockunknownservices`:** Opt-in (`false` by default), checked before `SetServices()` and `addrman` insertion.
* **UTXO cache flushing (`txdb.cpp`):** Confirmed live during IBD and shutdown — already chunks at `16.00 MiB` (`543–703 MiB` flushed in `3.9–4.9s`) with zero continuous memory leak.
