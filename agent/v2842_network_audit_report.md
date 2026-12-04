# Blackcoin More v28.4.2 — Networking Deep-Dive Audit Report

**Scope:** Diff-driven P2P, networking, and live mainnet IBD audit of `blackcoin-more-284` (`28.x`, HEAD `03613ecadc`) compared against upstream `bitcoin-core-284` (`v28.4.0`) and `blackcoin-more-262` (`v26.2.2`, `master_bdev` `bca1679b60`), validated end-to-end against a fresh full mainnet IBD through height `6,135,872`.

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
| **NET-9** | **HIGH** | **Open** | [`src/net_processing.cpp#L4522-L4548`](../src/net_processing.cpp#L4522-L4548), [`src/net_processing.cpp#L3330-L3351`](../src/net_processing.cpp#L3330-L3351) | Unbounded `INV`-triggered parallel `HeadersSyncState` + stale `REDOWNLOAD` through Scrypt V1 headers (`0..319,000`) starves `[msghand]` and collapses live IBD ~3,000× (`1,280 blk/s` → `0.4–0.8 blk/s`) |
| **MEM-1** | **MEDIUM** | **Open** | [`src/node/blockstorage.cpp#L81-L92`](../src/node/blockstorage.cpp#L81-L92) | Unchunked single-shot `BlockTreeDB::WriteBatchSync()` dumps all 6.135M headers in one ~860 MB batch (`22s`), causing a `~1.8 GiB` IBD RAM/Swap spike pinned in glibc arenas until restart |
| **NET-4** | **MEDIUM** | **Open** | [`src/net_processing.cpp#L951`](../src/net_processing.cpp#L951), [`src/net_processing.cpp#L581-L596`](../src/net_processing.cpp#L581-L596) | `m_service_headers` (`CNodeHeaders`) has no size cap/TTL (unbounded growth); `addPoint()` resets lowest height on replay; `26.2` still keys by `pfrom.GetAddrLocal()` (shared bucket bug) |
| **NET-6** | **MEDIUM** | **Open** | [`src/net_processing.cpp#L141-L143`](../src/net_processing.cpp#L141-L143) | `BLOCK_DOWNLOAD_TIMEOUT_BASE = 1` × `64s` = `64s` (10× tighter than Bitcoin Core's `600s`) |
| **NET-8** | **LOW** | **Open** | [`src/net_processing.h#L168-L170`](../src/net_processing.h#L168-L170) | Dead free-function declaration `ProcessNetBlock(...)` with no definition |
| **NET-5** | **MEDIUM** | **Fixed (`d11c18bc68`)** | [`src/net_processing.cpp#L6041-L6056`](../src/net_processing.cpp#L6041-L6056) | `MaybeSendFeefilter` now honors `MAX_MONEY` during IBD and switches to fixed `min_relay_feerate` on exit |
| **POS-2** | **MEDIUM** | **Fixed (`03613ecadc` / `bca1679b60`)** | [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L132`](../src/pow.cpp#L101-L132) | `HasValidProofOfWork()` checks PoW (`GetPoWHash()`), PoS `nBits`, and post-V2 PoS timestamp mask; `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps with compact-rounded `posLimitV2` — verified end-to-end on full fresh mainnet IBD |
| **NET-7** | **MEDIUM** | **Fixed (`692c7f4202` / `f4c93f4dcf`)** | [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482) | `AcceptBlockHeader` enforces `GetLastCheckpoint()` (`<=`) both inside `BLOCK_FAILED_MASK` and for new headers — verified live rejecting pre-V3.2 fork peers on contact at height `6,131,636` |
| **NET-2** | **INFO** | **Dev-branch only** | [`src/netgroup.cpp#L15`](../src/netgroup.cpp#L15) | `g_relax_network_mask = true` on `v28.x-dev` only (release `28.x` branch already has `false`; keep as merge checklist item) |
| **NET-3** | **INFO** | **Intentional** | [`src/net.cpp#L2618-L2629`](../src/net.cpp#L2618-L2629) | Default `-staking=true` skips `anchor`/`BLOCK_RELAY` slots — intentional for Blackcoin's small (~12 listening nodes) network |

> [!NOTE]
> **Other completed fixes in this cycle:**
> * `6c96b8d972` (`28.4`): removed redundant rolling-checkpoint timestamp check from `ProcessNetBlock`.
> * `0a8391ef82` (`28.4`) / `52355ccd6f` (`26.2`): `CheckProofOfStake()` now returns `BLOCK_INVALID_HEADER` on `stake-check-kernel-failed`; `CNodeHeaders` caps single-height repetition at `maxAvg * 2` (`20`); `AcceptBlockHeader` checks `GetLastCheckpoint()` before `older-than-checkpoint`.
> * **Watch item:** `0a8391ef82` moved `BLOCK_HEADER_SYNC` back to instant `Misbehaving()` in `28.4` (reverting #15) — monitor fresh `28.4` IBD logs to ensure honest peers aren't disconnected on benign `older-than-checkpoint` overlaps; in `26.2`, `52355ccd6f` kept `BLOCK_HEADER_SYNC` at `+1` point.
> * `ProcessNetBlock`'s bidirectional `nFlags` check (`ba608efa72`) and PoS `CMPCTBLOCK` `nFlags` were verified **SAFE** (`ReadBlockFromDisk` populates `BLOCK_PROOF_OF_STAKE` at [`src/node/blockstorage.cpp#L882-L883`](../src/node/blockstorage.cpp#L882-L883) in `28.4` and line `858` in `26.2`).

---

## Detailed Findings

### NET-9 [HIGH — Open]: Unbounded `INV`-triggered parallel `HeadersSyncState` + stale `REDOWNLOAD` Scrypt CPU starvation during IBD

* **Locations:**
  * `INV` fallback: `28.4` [`src/net_processing.cpp#L4522-L4548`](../src/net_processing.cpp#L4522-L4548) / `26.2` `src/net_processing.cpp#L4132-L4158`
  * Stale `HeadersSyncState` continuation: `28.4` [`src/net_processing.cpp#L3330-L3351`](../src/net_processing.cpp#L3330-L3351) / `26.2` `src/net_processing.cpp#L3108-L3128`
  * Round-robin single-message loop: `28.4` [`src/net.cpp#L2940`](../src/net.cpp#L2940) / `26.2` `src/net.cpp#L2901-L2938`
  * V1 Scrypt header hash: [`src/primitives/block.cpp#L14-L26`](../src/primitives/block.cpp#L14-L26)
* **Root cause (confirmed on live fresh mainnet IBD):**
  1. **Bitcoin Core's 10-minute-block `INV` assumption breaks on 64-second PoS:** `SendMessages()` tries to sync initial headers from a single outbound peer (`nSyncStarted == 0`), but `ProcessMessage(INV)` adds one new headers-sync peer per distinct block `INV` hash (`!peer->m_inv_triggered_getheaders_before_sync && *best_block != m_last_block_inv_triggering_headers_sync`) with **no outbound/preferred-peer check**. On Bitcoin (600s blocks, ~870k SHA256d headers), initial header sync finishes in 1–2 min so at most 0–1 extra peers trigger. On Blackcoin (64s blocks, 6.135M headers, 319k Scrypt headers, plus a live pre-V3.2 fork producing a second stream of distinct block `INV` hashes every 64s), ~40 distinct `INV` hashes arrive during the 10–20 min initial headers sync — locking **40+ peers (mostly inbound)** into `HeadersSyncState` from height `0`.
  2. **Stale `HeadersSyncState` is never aborted once `m_best_header` syncs:** `ProcessHeadersMessage()` calls `IsContinuationOfLowWorkHeadersSync()` unconditionally *before* the `IsAncestorOfBestHeaderOrTip()` fast-path. Even after fast outbound peers have already synced all `6,135,510` headers, every boot-time peer trapped in `HeadersSyncState` grinds through **all 6.132M headers twice** (`PRESYNC` ~528 MB + `REDOWNLOAD` ~528 MB ≈ **`~1.05 GB/peer`**, ~40 GB total), and forked peers do not hit `bad-fork-prior-to-checkpoint` (height `6,131,636`) until their `REDOWNLOAD` crawls all the way from `0` to `6,131,636`.
  3. **Synchronized Scrypt `REDOWNLOAD` + 1-message-per-peer round-robin starvation:** In Blackcoin, PoW ended at block `10,000`, **but `CBlockHeader::GetHash()` runs `scrypt_1024_1_1_256()` for every Protocol V1 block (`nVersion <= 6`, heights `0..319,000`)** until Protocol V2 (`nVersion = 7` at height `319,001`). During `REDOWNLOAD`, `GetHash()` executes **4× per header** (`CheckHeadersAreContinuous`, `ValidateAndStoreRedownloadedHeader`, `PopHeadersReadyForAcceptance`, `AcceptBlockHeader`) = **8,000 Scrypt hashes per 2,000-header batch** (`~0.8–0.9s` on a single core vs `234 ms` in `PRESYNC`). When ~13+ peers enter `REDOWNLOAD` `0..319,000` simultaneously, each round-robin pass of `ThreadMessageHandler()` (which pops **1 message per peer**) stretches to **~8–10 seconds**, throttling honest block peers to 1 block per ~10s (`pingwait = 33–160s`, queued behind 16 `BLOCK` messages in `vRecvMsg`).
* **Live IBD proof:**
  * With 41 stuck peers in `PRESYNC`/`REDOWNLOAD` (13 simultaneously below height `320,000`), live IBD throughput collapsed to **`0.4–0.8 blk/s`** (`+9` blocks in `10.6s`, honest peer `pingwait = 33–160s`, `472 KB/s` wasted header traffic).
  * Immediately upon disconnecting those 41 stuck peers, IBD jumped **~3,000×** to **`1,280.3 blk/s`** (`+6,425` blocks in `5.0s`), `pingwait` dropped to **`0.0s`**, and the remaining **3.18M blocks** completed in **37 minutes (`~1,430 blk/s`)**.
  * Meanwhile, forked peers connecting *after* headers sync completed were rejected and disconnected in a single round-trip by `NET-7`.
* **Cross-check (`bitcoin-core-284` vs `qtum` vs `blackcoin-more-284` / `26.2`):**
  * `ProcessMessage(INV)` fallback, `ProcessHeadersMessage` ordering (`IsContinuationOfLowWorkHeadersSync` before `IsAncestorOfBestHeaderOrTip`), and `ThreadMessageHandler()` 1-message-per-peer round-robin are **identical** across `bitcoin-core-284`, `qtum` (`time/core28`), `blackcoin-more-284`, and `blackcoin-more-262`.
  * Neither Bitcoin Core nor Qtum hits this bottleneck because both use pure SHA256d (~0.2 µs) for `CBlockHeader::GetHash()`, whereas Blackcoin executes `scrypt_1024_1_1_256()` (~117 µs, ~600× slower) across all `319,000` Protocol V1 (`nVersion <= 6`) blocks.
  * *(Note: Qtum's `CheckPoSHeadersAreContinuous()` enforces strict `nTime > nTimePrev`, which must **not** be copied onto Blackcoin's V1 history because historical V1 blocks have non-monotonic timestamps such as `318999 (1407053678) > 319000 (1407053625)`.)*
* **Recommended 2-part fix (verified against `p2p_initial_headers_sync.py`, `p2p_headers_sync_with_minchainwork.py`, `p2p_dos_header_tree.py`, and lock ordering):**
  1. **`ProcessMessage(INV)`** (`28.4`: [`src/net_processing.cpp#L4533-L4547`](../src/net_processing.cpp#L4533-L4547), `26.2`: `src/net_processing.cpp#L4143-L4157`) — gate the `!state.fSyncStarted` fallback on `(state.fPreferredDownload || m_num_preferred_download_peers == 0)`, matching `SendMessages()` policy with zero new locks and keeping `p2p_initial_headers_sync.py` passing (`m_num_preferred_download_peers == 0`):
     ```diff
                  CNodeState& state{*Assert(State(pfrom.GetId()))};
     -            if (state.fSyncStarted || (!peer->m_inv_triggered_getheaders_before_sync && *best_block != m_last_block_inv_triggering_headers_sync)) {
     +            if (state.fSyncStarted || ((state.fPreferredDownload || m_num_preferred_download_peers == 0) && !peer->m_inv_triggered_getheaders_before_sync && *best_block != m_last_block_inv_triggering_headers_sync)) {
                      if (MaybeSendGetHeaders(pfrom, GetLocator(m_chainman.m_best_header), *peer)) {
     ```
  2. **`ProcessHeadersMessage()`** (`28.4`: [`src/net_processing.cpp#L3329-L3351`](../src/net_processing.cpp#L3329-L3351), `26.2`: `src/net_processing.cpp#L3106-L3128`) — keep `cs_main` and `peer.m_headers_sync_mutex` strictly disjoint, call `GetAntiDoSWorkThreshold()` outside `cs_main`, request from `m_best_header->pprev` so honest tip peers still return 1 header to update `synced_headers`, and leave forked headers (`last_known == nullptr`) untouched for anti-DoS tests and deep reorgs:
     ```diff
          bool already_validated_work = false;

     +    // If another peer has already synced m_best_header past our anti-DoS
     +    // work threshold and this batch is already on our best header chain,
     +    // abort the stale HeadersSyncState and fast-forward straight to tip
     +    // instead of re-downloading millions of already-known headers.
     +    if (WITH_LOCK(peer.m_headers_sync_mutex, return peer.m_headers_sync != nullptr)) {
     +        const arith_uint256 min_work = GetAntiDoSWorkThreshold();
     +        std::optional<CBlockLocator> fast_forward_locator;
     +        int known_height{0};
     +        int target_height{0};
     +        {
     +            LOCK(cs_main);
     +            if (m_chainman.m_best_header != nullptr && m_chainman.m_best_header->nChainWork >= min_work) {
     +                const CBlockIndex* last_known = m_chainman.m_blockman.LookupBlockIndex(headers.back().GetHash());
     +                if (last_known != nullptr && last_known != m_chainman.m_best_header && IsAncestorOfBestHeaderOrTip(last_known)) {
     +                    UpdateBlockAvailability(pfrom.GetId(), last_known->GetBlockHash());
     +                    const CBlockIndex* pindexStart = m_chainman.m_best_header->pprev ? m_chainman.m_best_header->pprev : m_chainman.m_best_header;
     +                    fast_forward_locator = GetLocator(pindexStart);
     +                    known_height = last_known->nHeight;
     +                    target_height = pindexStart->nHeight;
     +                }
     +            }
     +        }
     +        if (fast_forward_locator) {
     +            {
     +                LOCK(peer.m_headers_sync_mutex);
     +                peer.m_headers_sync.reset(nullptr);
     +                LOCK(m_headers_presync_mutex);
     +                m_headers_presync_stats.erase(pfrom.GetId());
     +            }
     +            peer.m_last_getheaders_timestamp = {};
     +            if (MaybeSendGetHeaders(pfrom, *fast_forward_locator, peer)) {
     +                LogPrint(BCLog::NET, "Initial headers sync superseded for peer=%d (height=%d); requesting headers from %d\n",
     +                        pfrom.GetId(), known_height, target_height);
     +            }
     +            return;
     +        }
     +    }
     +
          // If we're in the middle of headers sync, let it do its magic.
          bool have_headers_sync = false;
     ```

---

### MEM-1 [MEDIUM — Open]: Unchunked `BlockTreeDB::WriteBatchSync()` causes ~1.8 GiB IBD RAM spike

* **Locations:**
  * `28.4`: [`src/node/blockstorage.cpp#L81-L92`](../src/node/blockstorage.cpp#L81-L92)
  * `26.2`: `src/node/blockstorage.cpp#L75-L82`
  * Contrast with already-chunked `16 MiB` coin writes: [`src/txdb.cpp#L128-L139`](../src/txdb.cpp#L128-L139)
* **Live fresh mainnet IBD measurements (6.135M blocks on 8 GB Linux host):**

| Metric | End of IBD (before restart) | After clean restart | Delta |
|---|---:|---:|---:|
| `Pss_Anon` (heap in RAM) | 2.96 GiB | **1.83 GiB** | -1.13 GiB |
| `Swap` | 1.23 GiB | **0 kB** | -1.23 GiB |
| **Total anonymous heap** | **4.19 GiB** | **1.83 GiB** | **-2.36 GiB** |
| `RSS` (`%MEM`) | 4.24 GiB (58.4%) | **1.91 GiB (26.3%)** | -2.33 GiB |

* **Root cause:**
  * The UTXO cache (`CCoinsViewDB::BatchWrite`) is **already** chunked into `16.00 MiB` partial batches and flushed cleanly 8 times during IBD (`~693–703 MB` in `4.1–4.9s`) plus `543.2 MiB` on shutdown (`3.88s` across 15 partial batches).
  * By contrast, `BlockTreeDB::WriteBatchSync()` has **no chunking** — on the first hourly flush after syncing 6.135M headers, it took **`21,990.91 ms` (22s)** to serialize all 6.135M dirty `CBlockIndex` entries into **one** `~860 MB` `CDBBatch` + `~860 MB` LevelDB memtable (`~1.7 GiB` spike) while `m_dirty_blockindex` simultaneously held 6.135M `std::set` nodes (`~295 MB`).
  * `glibc` malloc retains these fragmented arena pages after freeing them (forcing `1.23 GiB` into Swap on an 8 GB host), whereas restarting drops anonymous heap directly to **`1.83 GiB` (`Swap: 0 kB`, flat)** — proving **no continuous per-block memory leak** (`~1.60 GiB` is the permanent `m_block_index` + `vChain` footprint for 6.135M × 176 B `CBlockIndex`).
* **Recommended fix:** Chunk `BlockTreeDB::WriteBatchSync()` at `16 MiB` (`if (batch.SizeEstimate() > 16 * 1024 * 1024) { if (!WriteBatch(batch, /*fSync=*/false)) return false; batch.Clear(); }`), writing `fileInfo` and `DB_LAST_BLOCK` in the final `WriteBatch(batch, /*fSync=*/true)` batch to preserve crash consistency. Cuts the single-shot allocation from `~1.7 GiB` → `~32 MiB`.

---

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

### NET-4 [MEDIUM — Open]: `m_service_headers` (`HeaderSpamFilter`) unbounded growth, `addPoint()` replay reset, and `26.2` `GetAddrLocal()` key bug

* **Locations:**
  * `28.4`: `CNodeHeaders` [`src/net_processing.cpp#L511-L602`](../src/net_processing.cpp#L511-L602), map [`src/net_processing.cpp#L951`](../src/net_processing.cpp#L951), helpers [`src/net_processing.cpp#L1416-L1435`](../src/net_processing.cpp#L1416-L1435), lookup [`src/net_processing.cpp#L1846`](../src/net_processing.cpp#L1846) (`pfrom.addr`), cleanup [`src/net_processing.cpp#L5630`](../src/net_processing.cpp#L5630) (`MaybeDiscourageAndDisconnect`)
  * `26.2`: `CNodeHeaders` `src/net_processing.cpp#L491-L574`, map `src/net_processing.cpp#L850`, helpers `src/net_processing.cpp#L1247-L1265`, lookup `src/net_processing.cpp#L1642` (`pfrom.GetAddrLocal()`), cleanup `src/net_processing.cpp#L5229`
* **Cross-check (`bitcoin-core-284` vs `qtum` vs `blackcoin-more-284` / `26.2`):**
  * Does not exist in `bitcoin-core-284` (ported from Qtum).
  * `qtum` (`time/core28`) has the same unbounded `m_service_headers`, the same `addPoint()` eviction order bug, and still uses `pfrom.GetAddrLocal()` (`L1839`).
  * `blackcoin-more-284` already fixed `pfrom.GetAddrLocal()` → `pfrom.addr` (`L1846`) and raised `DEFAULT_HEADER_SPAM_FILTER_MAX_SIZE` to `2000`, whereas `blackcoin-more-262` still has `pfrom.GetAddrLocal()` (`L1642`) and `DEFAULT_HEADER_SPAM_FILTER_MAX_SIZE = 500`.
* **Root causes (3 distinct issues):**
  1. **Unbounded `m_service_headers` growth (`28.4`, `26.2`, `qtum`):** Every unique IP that sends a post-IBD header inserts a `CNodeHeaders` entry (up to `2,000` `std::map<int, int>` nodes ≈ `~96 KB` per IP in `28.4`). `CleanAddressHeaders()` is only called in `MaybeDiscourageAndDisconnect()` (and performs a linear `O(N)` scan under `cs_main`), with no size cap or idle TTL. Live mainnet testing observed **6,318 peer connections in ~10 hours**.
  2. **CRITICAL `26.2`-only bug (`pfrom.GetAddrLocal()` at `26.2:L1642`):** `GetAddrLocal()` returns our own local IP rather than the remote peer's IP (`pfrom.addr`), so **all peers share a single `CNodeHeaders` bucket** (20 honest peers announcing the same block height hit `maxCount >= maxAvg * 2` and ban the 20th honest peer) and `CleanAddressHeaders(pnode.addr)` never matches anything.
  3. **`CNodeHeaders::addPoint()` lowest-height replay bypass (`28.4:L584-L595`, `26.2:L562-L573`):** `addPoint(height)` calls `points.erase(points.begin())` when `points.size() == maxSize` *before* `points.find(height)`. When full, replaying the lowest retained height deletes its own counter and resets it to `1` every time instead of incrementing it.
* **Recommended fix:**
  1. **Bound `m_service_headers` with an idle TTL + hard cap (do *not* blindly erase on normal disconnect in `FinalizeNode()`, or a spammer can reset their counter by disconnecting/reconnecting):** track `last_updated` per `CNodeHeaders` entry, prune idle entries (e.g. `> 1h`) and evict the oldest entry when `m_service_headers.size() >= 1024` inside `ServiceHeaders()`.
  2. **In `26.2` (`L1642`):** fix `ServiceHeaders(pfrom.GetAddrLocal())` → `ServiceHeaders(pfrom.addr)` (and optionally align `DEFAULT_HEADER_SPAM_FILTER_MAX_SIZE` with `28.4`'s `2000`).
  3. **In `CNodeHeaders::addPoint()` (`28.4` & `26.2`):** check `points.find(height)` first; if found, increment and return; only evict `points.begin()` when inserting a new distinct height with `points.size() >= maxSize`.

---

### NET-5 [MEDIUM — Fixed in `d11c18bc68`]: `MaybeSendFeefilter` ignored `MAX_MONEY` during IBD

* **Location:** [`src/net_processing.cpp#L6041-L6056`](../src/net_processing.cpp#L6041-L6056)
* **Root cause:** `MaybeSendFeefilter` previously set `currentFilter = MAX_MONEY` during IBD to suppress wasted tx `inv` traffic, then ignored `currentFilter` and unconditionally sent `m_mempool.m_opts.min_relay_feerate.GetFeePerK()`.
* **Resolution (`d11c18bc68`, `28.4` only — `26.2.2` was unaffected):** Sends `MAX_MONEY` during IBD and switches immediately (`m_next_send_feefilter = 0us`) to the fixed `min_relay_feerate` upon exiting IBD.

---

### NET-6 [MEDIUM]: `BLOCK_DOWNLOAD_TIMEOUT_BASE` is 10× tighter than Bitcoin Core (`64s` vs `600s`)

* **Locations:** [`src/net_processing.cpp#L141-L143`](../src/net_processing.cpp#L141-L143) and [`src/net_processing.cpp#L6508`](../src/net_processing.cpp#L6508)
* **Root cause:** Bitcoin Core computes `nPowTargetSpacing (600s) * (1.0 + 0.5 * nOtherPeers)` = **600s base (+300s/peer)**. Replacing `nPowTargetSpacing` with Blackcoin's `nTargetSpacing (64s)` without scaling `BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER` shrank the timeout to **64s base (+32s/peer)**.
* **Impact:** Slow or Tor peers delivering 16-block IBD batches can be prematurely disconnected during IBD (also triggered when `[msghand]` is delayed under `NET-9`).
* **Recommended fix:** Increase `BLOCK_DOWNLOAD_TIMEOUT_BASE` (e.g. `4.0` → `256s`, matching `STALE_CHECK_INTERVAL`) and `BLOCK_DOWNLOAD_TIMEOUT_PER_PEER` (e.g. `2.0` → `128s`), or align with `CHAIN_SYNC_TIMEOUT` (`512s`).

---

### NET-7 [MEDIUM — Fixed in `692c7f4202` / `f4c93f4dcf`]: Inbound `BLOCK_CACHED_INVALID` bypassed `GetLastCheckpoint()` on already-synced nodes

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4456-L4482`](../src/validation.cpp#L4456-L4482)
  * `26.2`: `src/validation.cpp#L4113-L4139`
* **Root cause:**
  * Commits `0a8391ef82` (`28.4`) and `52355ccd6f` (`26.2`) added `GetLastCheckpoint()` ahead of `older-than-checkpoint`, catching pre-`6,132,000` fork peers on fresh IBD nodes.
  * However, on already-synced nodes that had already cached `2eb4f5ca...` (height `6,131,636`) with `BLOCK_FAILED_VALID`, `AcceptBlockHeader` returned `BLOCK_CACHED_INVALID` before reaching `GetLastCheckpoint()`, allowing inbound fork peers to stay connected and loop headers (~195 MB / 8h).
* **Resolution (`692c7f4202` in `28.4`, `f4c93f4dcf` in `26.2`):**
  * Checks `GetLastCheckpoint()` (`<= pcheckpoint->nHeight`) inside `if (pindex->nStatus & BLOCK_FAILED_MASK)` and widens the new-header check from `<` to `<=`, returning `BLOCK_CHECKPOINT` (`bad-fork-prior-to-checkpoint` / `bad-fork-hardened-checkpoint`) while preserving standard `BLOCK_CACHED_INVALID` behavior for future post-checkpoint blocks.
  * **Verified live on mainnet:** every post-IBD pre-V3.2 fork peer is immediately rejected and disconnected with `ERROR: AcceptBlockHeader: forked chain older than last checkpoint (height 6131636)`.

---

### NET-8 [LOW]: Dead free-function declaration in `net_processing.h`

* **Location:** [`src/net_processing.h#L168-L170`](../src/net_processing.h#L168-L170)
* **Root cause:** `bool ProcessNetBlock(const CChainParams& chainparams, ...);` is an unused Qtum remnant with no definition (the real function is `PeerManagerImpl::ProcessNetBlock`).
* **Recommended fix:** Remove those 3 lines.

---

## PoS-Specific P2P Findings & Tuning Matrix

### POS-2 [MEDIUM — Fixed]: `HasValidProofOfWork()` & `PermittedDifficultyTransition()` stubs

* **Locations:**
  * `28.4`: [`src/validation.cpp#L4205-L4222`](../src/validation.cpp#L4205-L4222), [`src/pow.cpp#L101-L132`](../src/pow.cpp#L101-L132), [`src/test/headers_sync_chainwork_tests.cpp#L29-L34`](../src/test/headers_sync_chainwork_tests.cpp#L29-L34)
  * `26.2`: `src/validation.cpp#L3874-L3891`, `src/pow.cpp#L89-L120`, `src/test/headers_sync_chainwork_tests.cpp#L29-L34`
* **Resolution (both `28.4.2` and `26.2.2`):**
  1. **`078dfc8fd1` / `066ec5aa22`:** `HasValidProofOfWork()` enforces `CheckProofOfWork(header.GetPoWHash(), header.nBits, consensusParams)` on PoW headers and compact `nBits` sanity (`!fNegative && !fOverflow && bnTarget != 0 && bnTarget <= max(posLimit, powLimit)`) on PoS headers (plus updated `headers_sync_chainwork_tests.cpp` to mine `GetPoWHash()`).
  2. **`2c6514408f` / `40e8886c02`:** `HasValidProofOfWork()` also rejects post-V2 PoS headers with unmasked timestamps (`(nTime & nStakeTimestampMask) != 0`).
  3. **`41bf577bc5` / `599173aee3` + compact-rounding fix `03613ecadc` / `bca1679b60`:** `PermittedDifficultyTransition()` bounds single-block PoS difficulty jumps during `PRESYNC` on mainnet (`height > nLastPOWBlock + 1`, skipping mixed PoW/PoS eras including testnet/signet/regtest where `nLastPOWBlock == 0x7fffffff`): `>= 0.75 * old_target` when `old_target <= pos_limit_v2`, and `>= min(old_target / 8, pos_limit_v2)` when `old_target > pos_limit_v2`, with `pos_limit_v2.SetCompact(pos_limit_v2.GetCompact())` matching the compact representation of block `319,002` (`0x1b00ffff`).
  4. **Verified live on mainnet:** completed full fresh mainnet IBD from genesis through height `6,135,872` cleanly.

---

### Why Blackcoin PoS Needs Different P2P Settings vs. Bitcoin Core

| Mechanism / Constant | Bitcoin Core 28.4.0 (PoW, 600s) | Blackcoin More 28.4.2 (PoS, 64s) | Assessment |
|---|---|---|---|
| **PoS Header Anti-DoS** | `CheckProofOfWork` + `HeadersSyncState` | `HeaderSpamFilter` + Rolling Sync Checkpoints (`tip - 500`) + `HasValidProofOfWork` + `PermittedDifficultyTransition` | **Hardened (`POS-2` fixed)** — fix **NET-4** (`m_service_headers` cap) & **NET-9** (stale `HeadersSyncState` / `INV` fan-out) |
| **Initial Headers Sync (`INV` fallback + Scrypt `REDOWNLOAD`)** | 600s blocks, ~870k SHA256d headers (0–1 extra peers) | 64s blocks, 6.135M headers, 319k Scrypt headers (40+ parallel `PRESYNC`/`REDOWNLOAD` peers → 3,000× IBD stall) | **High-priority fix (`NET-9`)**: outbound-prefer `INV` fallback + fast-forward stale `HeadersSyncState` |
| **Compact Block Prefill** | CoinBase (`vtx[0]`) only | Marker (`vtx[0]`) + Coinstake (`vtx[1]`) + `vchBlockSig` | **Good design** (verified `ReadBlockFromDisk` sets `nFlags` at line 883) |
| **Fast-Relay (`NewPoWValidBlock`)** | Relays before `ConnectBlock` | Gated to PoW only (PoS waits for `CheckProofOfStake` in `ConnectBlock`) | **Correct for PoS** — prevents relaying invalid-kernel PoS blocks |
| **Outbound Slots** | `8` full-relay + `2` block-relay/anchors | `16` full-relay (`0` block-relay when `-staking=true`) | **Intentional** for ~12-node listening network so all reachable peers relay txs (**NET-3**) |
| **`STALE_RELAY_AGE_LIMIT`** | `30 days` | `10 hours` (~562 blocks ≈ `nCoinbaseMaturity = 500`) | **Well-tuned** for PoS |
| **`NODE_NETWORK_LIMITED_MIN_BLOCKS`** | `288` (~2 days) | `2700` (~2 days) / allow conn `1350` (~1 day) | **Well-tuned** for 64s blocks |
| **`CHAIN_SYNC_TIMEOUT` / `STALE_CHECK_INTERVAL`** | `20 min` / `10 min` | `512s` (8 blocks) / `256s` (4 blocks) | **Well-tuned** for 64s blocks |
| **`MAX_FUTURE_BLOCK_TIME`** | `2 hours` | `10 min` (`chain.h:30`) | **Well-tuned** for PoS (`nStakeTimestampMask = 16s`) |
| **`BLOCK_DOWNLOAD_TIMEOUT_BASE` / `PER_PEER`** | `600s` / `300s` | `64s` / `32s` | **Too tight** — increase for Tor/slow IBD peers (**NET-6**) |
| **Inbound Invalid-Fork Loop** | PoW minority fork stalls | PoS minority fork keeps mining every 64s (~195 MB / 8h loop) | **Fixed for pre-checkpoint forks (`NET-7`)** |
| **IBD Block-Index Memory (`6.135M` blocks)** | ~870k blocks (~180 MB `m_block_index`) | 6.135M blocks (**1.83 GiB** steady-state baseline + **~1.8 GiB** single-batch `WriteBatchSync` spike → 4.19 GiB IBD peak) | **Open (`MEM-1`)**: chunk `WriteBatchSync` at `16 MiB` (matching `txdb.cpp`) to eliminate the ~1.7 GiB spike |

---

## Verified Clean Areas

* **BIP324 v2 P2P transport, AddrMan, TxRequest, Orphanage (`bip324.cpp`, `addrman.*`, `txrequest.cpp`, `txorphanage.cpp`, `protocol.cpp`):** 0 lines modified from Bitcoin Core 28.4.0.
* **Compact blocks (`blockencodings.cpp` / `.h`):** Clean PoS support — prefills both marker `vtx[0]` and coinstake `vtx[1]` (avoiding a guaranteed `getblocktxn` round-trip), serializes `vchBlockSig`, and computes `FillShortTxIDSelector()` with `SER_NETWORK` (no `SER_POSMARKER`).
* **Headers presync (`headerssync.cpp` / `.h`):** Clean 4-byte `nFlags` addition with updated `static_assert(sizeof(CompressedHeader) == 52)`.
* **`-blockunknownservices`:** Opt-in (`false` by default), checked before `SetServices()` and `addrman` insertion.
* **UTXO cache flushing (`txdb.cpp`):** Confirmed live during IBD and shutdown — already chunks at `16.00 MiB` (`543–703 MiB` flushed in `3.9–4.9s`) with zero continuous memory leak.
