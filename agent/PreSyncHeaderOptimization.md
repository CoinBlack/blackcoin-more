# Pre-Header Sync (`HeadersSyncState`) Diagnosis & Optimization Plan

**Target:** `blackcoin-more-284` (`v28.x-dev`, v28.4.2) — with backport notes for `blackcoin-more-262` (`26.x`)  
**Scope:** Initial header pre-synchronization (`PRESYNC` → `REDOWNLOAD`), peer eviction/timeout interactions, V1 Scrypt header hashing cost, and sync speed across **Mainnet** (PoW `1..10,000`, V1 PoS `10,001..319,001`, V2+ PoS `319,002+`), **Testnet** (PoW + PoS active), and **Regtest** (PoW + PoS active).

---

## 1. Executive Summary

Live fresh mainnet IBDs on `blackcoin-more-284` (v28.4.2, Apple Silicon arm64 with `arm_shani`, `-debug=net`, 2026-12-10) and `blackcoin-more-262` (v26.2.2, 2026-12-13) exposed **six compounding bottlenecks/bugs** that make initial header sync take **35–60+ minutes** and repeatedly evict/restart peers — whereas **Bitcoin Core**, **Peercoin**, and **Qtum** complete pre-sync in **1–5 minutes**:

1. **Bug 1 (`ConsiderEviction` 22-min kill — confirmed live to the second):** Kills the initial sync peer (`peer=0` / `peer=1`) at +22m02s (`Disconnecting outbound peer X for old chain, best known block = <none>`) after sending a bogus empty `GETHEADERS` from `Genesis->pprev == nullptr`.
2. **Bug 2 (`NetMsgType::INV` 18-peer presync stampede — confirmed live):** With 64s blocks and `16 + 2` outbound slots, incoming block `INV`s launch simultaneous `PRESYNC` loops on **all 18 outbound peers** (up to 20 total peers across churn = **~100M+ headers / ~8.5 GB** fetched in parallel), plus can abort an active presync with `non-continuous headers` after any >2-min lull.
3. **Bug 3 (`TipMayBeStale` 3.2-min churn — confirmed live 6× per run):** Fires every ~4.5 min during presync (`Potential stale tip detected`), opening extra outbound peers and running `EvictExtraOutboundPeers()` against unprotected presync peers (caught killing `peer=21` 32s after starting `PRESYNC`).
4. **Bug 4 (6× redundant V1 Scrypt hashing on heights `0..319,002` — confirmed live):** Unlike Bitcoin, Peercoin, and Qtum (which use hardware SHA256d for `GetHash()` from block 0), Blackcoin's `CBlockHeader::GetHash()` (`src/primitives/block.cpp:14-19`) calls **`scrypt_1024_1_1_256`** for all V1 headers (`nVersion <= 6`, heights `0..319,002`). During `REDOWNLOAD`, every V1 header is Scrypt-hashed **6 separate times** on the single `ThreadMessageHandler` thread (~3s pure CPU per 2,000-header batch per peer → **~350 hdr/s** with 2 concurrent redownloaders, snapping **25× faster** to **~9,300 hdr/s** the instant height crosses `319,002`).
5. **Bug 5 (Uncoordinated duplicate `REDOWNLOAD` & lingering `PRESYNC` peers — confirmed live):** Because `m_best_header->nChainWork` stays below `nMinimumChainWork` until pass 2 finishes, the `NET-9` fast-forward (`net_processing.cpp:3414`) cannot fire while `peer=3` is at `3%` of `REDOWNLOAD`. All ~16 other peers keep presyncing and entering duplicate `REDOWNLOAD`s (`peer=3` + `peer=7` simultaneously grinding `6×` Scrypt on `0..319,002`).
6. **Bug 6 (Post-presync known-headers crawl loop — confirmed live):** Once a faster peer finishes syncing `m_best_header` to tip (`6,148,100`), a slower peer that started at an early height (`~72.6k`) without an active `HeadersSyncState` (`presynced_headers == -1`) completely bypasses the `NET-9` fast-forward (which only triggers when `peer.m_headers_sync != nullptr`). Instead, `ProcessHeadersMessage()` blindly sends `GetLocator(pindexLast)` after every full 2,000-header batch of **already-known** headers — crawling forward 2,000 headers per round-trip (**360 MB+ / 28–40+ min wasted per peer**).

> [!NOTE]
> **PoW on Testnet & Regtest:** Because PoW mining remains active on Testnet (`nLastPOWBlock = 0x7fffffff`, `nMinimumChainWork` set at block `3,056,000`) and Regtest (as well as Mainnet blocks `1..10,000`), we must keep `HeadersSyncState` enabled rather than removing it, and fix these 6 concrete issues directly.

---

## 2. Why Bitcoin, Peercoin, and Qtum Are Blazing Fast (and Blackcoin Isn't)

Verified directly against local `bitcoin-core-284`, `peercoin`, and `qtum` source trees:

| Factor | Bitcoin Core 28.4 | Peercoin | Qtum | **Blackcoin More 28.4** |
| :--- | :--- | :--- | :--- | :--- |
| **`CBlockHeader::GetHash()`** | **SHA256d** (HW SHA-NI / `arm_shani`, ~0.1ms / 2k hdr) | **SHA256d** (`NO_POSMARKER`, HW ~0.1ms / 2k hdr) | **SHA256d** (`HashWriter`, HW ~0.1ms / 2k hdr) | **Scrypt (`scrypt_1024_1_1_256`)** for all **319,002** V1 headers (`nVersion <= 6`); **~1×/hdr in `PRESYNC`, 6×/hdr in `REDOWNLOAD`** (~3s CPU / 2k batch!) |
| **Chain height (`nMinimumChainWork`)** | ~900,000 (~450 round-trips) | **~750,000** (~375 round-trips) | ~4,300,000 (~2,150 round-trips) | **~6,132,000** (~3,066 round-trips — **7× Bitcoin, 8× Peercoin**) |
| **Block spacing (`INV` frequency)** | **600s (10 min)** → 0–1 `INV` during entire 1–2 min presync | **600s (10 min)** → 0 `INV`s during ~1 min presync | 32s post-RBT (128s earlier), *but* 0 Scrypt & 8 slots | **64s** → launches a new `PRESYNC` peer every minute until all **18** outbound peers pile on |
| **Outbound full-relay slots (`net.h`)** | `8` | `8` | `8` | **`16`** (+ `2` block-relay = **18 concurrent presync streams** = 9M+ Scrypt hashes on 1 thread!) |
| **`STALE_CHECK_INTERVAL` / `TipMayBeStale`** | `10 min` / `30 min` — never fires during 2-min presync | `10 min` / `30 min` — never fires | `10 min` / `6.4 min` — rarely fires | **`10 min` (restored from `256s`; `v26.2` already `10 min`) / `192s` (3.2 min)** — `TipMayBeStale()` still fires during 15+ min presync unless guarded |
| **Finishes `PRESYNC` under 20-min `CHAIN_SYNC_TIMEOUT`?** | **Always** (~1–2 min ≪ 20 min) | **Always** (~1 min ≪ 20 min) | **Usually** (pure SHA256d, 0ms CPU, 30% shorter chain) | **NO** — Scrypt + 18-peer pileup + 6.13M height pushes initial peer past **22 min**, triggering `ConsiderEviction()` kill |

**Bottom line:** Bitcoin, Peercoin, and Qtum never hit *any* of these cliffs because their `GetHash()` is pure hardware SHA256d (~0ms CPU per batch), their outbound count is 8, `STALE_CHECK_INTERVAL` is `10min`, and (for Bitcoin/Peercoin) presync finishes in 1–2 minutes before a single block `INV` or timer even fires. Blackcoin combines **Scrypt `GetHash()` × 6 calls × 18 peers × 6.14M headers × 64s `INV`s × 3.2-min stale-tip checks**.

---

## 3. Live Test Evidence (2026-12-10, Mainnet, Fresh Datadir)

Three live fresh runs on `v28.4.2` (release build, macOS arm64, `arm_shani`) directly reproduced every finding:

| Event | Observed Log Evidence | Confirmed Cause |
| :--- | :--- | :--- |
| **Bug 1 (`ConsiderEviction` kill)** | Run 1 (`20:25:11Z`, +22m02s): `Disconnecting outbound peer 1 for old chain, best known block = <none>`<br>Run 3 (`21:15:13Z` → `21:17:14Z`, +20m01s / +22m02s): `sending getheaders to outbound peer=0 to verify chain work (current best known block:<none>, benchmark blockhash: 000001faef... [Genesis])` → `Disconnecting outbound peer 0 for old chain, best known block = <none>` → immediately launched `peer=26` from height 0.<br>**Confirmed honest peer:** `peer=0` in Run 3 was `/Blackcoin More:28.4.1/` (`blocks=6144342`, valid chain) — proving `"for old chain"` is a **false kill**, not a forked peer. | `ConsiderEviction()` ignores active `peer.m_headers_sync` and sends `GetLocator(Genesis->pprev = nullptr)` |
| **Bug 2 (`INV` 18-peer stampede)** | Run 2: **17 peers** launched `PRESYNC` within 11 min.<br>Run 3: **all 18 outbound peers** (20 total with churn) launched `PRESYNC` from height 0 within 13 min (`peer=0, 3, 8, 7, 5, 9, 18, 16, 2, 10, 14, 11, 12, 13, 15, 6, 17, 4, 25, 26`), degrading speed from `2,600` → `1,125` hdr/s.<br>**Forked-peer `INV` amplifier:** In Run 3, **18 of 32 connected peers** were forked `/Blackcoin:30.1.7/` nodes on the double-fee hard-fork chain (`blocks=6144376..6144407` vs. `6144342..6144371` on `28.4.1`/`28.4.2`/`26.2.1`). Both chains share identical headers `0..fork_height` (past `6,132,000`) and both broadcast block `INV`s every ~64s — **doubling the `INV` rate (~every 30s)** so 11 of the 20 presync peers were forked nodes.<br>**Crucial nuance:** In both Run 1 and Run 2, the *first* peer (`peer=1` at 1.5–2.2k hdr/s, `peer=0` at 3.5k hdr/s) was **3–4× slower** than a later peer (`peer=6` at 9k hdr/s) — proving a cap of **`2–3`** (not `1`) is optimal. | Uncapped `NetMsgType::INV` `GETHEADERS(m_best_header)` every 64s block (~30s with active fork) |
| **Bug 3 (`TipMayBeStale` churn)** | Fired every ~4.5 min (`270s`, `315s`, `540s`, `585s`, `855s`, `1125s`, `1395s`, `1667s`, `1938s`), evicting `peer=18, 19, 20, 21, 22, 23, 24, 27, 28, 29` — including killing `peer=21` 32s after it started `PRESYNC` (`20:50:24Z` → `20:50:56Z`). | `TipMayBeStale()` triggers at `3 × 64s = 192s` when `mapBlocksInFlight.empty()` |
| **Bug 4 (6× V1 Scrypt `GetHash()` bottleneck)** | Run 3 (`21:23:05Z → 21:23:08Z`): `received: headers (172003 bytes) peer=3` → **+2s CPU** → `sending getheaders peer=3` → **+1s CPU** → `Synchronizing blockheaders, height: 65929`. With `peer=3` + `peer=7` both in `REDOWNLOAD`, rate crawled at **~350–386 hdr/s** (`5–7s/batch`) on `0..319,002`.<br>Run 2 (starting at `331,929`, past V2 `319,002`): **`REDOWNLOAD` ran at `9,300 hdr/s`** (~0.2s/batch, **25× faster**!). | `CBlockHeader::GetHash()` runs `scrypt_1024_1_1_256` for `nVersion <= 6` and is called **6× per header** during `REDOWNLOAD` |
| **Bug 5 (Duplicate `REDOWNLOAD` & lingering `PRESYNC`)** | Run 3: `peer=3` entered `REDOWNLOAD` at `21:20:10Z`; `peer=7` also entered `REDOWNLOAD` at `21:21:53Z` while ~16 other peers kept presyncing. Once `peer=3` crossed `319,002` it sped up to ~1s/batch (`547k → 559k`) — then at `21:33:19Z` a **3rd peer (`peer=2`)** entered duplicate `REDOWNLOAD` from height `0` and **immediately choked `peer=3` back down to 5s/batch (`559k → 561k`)** via V1 Scrypt contention on `ThreadMessageHandler`.<br>Run 1: When Peer #1's `REDOWNLOAD` aborted at `311,929` (`20:31:40Z`), logs/GUI snapped from `4.87%` back to `Pre-synchronizing 91.18%` and redownloaded `0..311,929` a second time. | Zero cross-peer coordination between `HeadersSyncState` objects; `NET-9` fast-forward only triggers once `m_best_header->nChainWork >= min_work` |
| **Bug 6 (Post-presync known-headers crawl loop)** | Mainnet IBD (`v26.2.2`, 2026-12-13, `headers=6,148,100`, `blocks=976,103`): outbound peer (`peer=50`, `/Blackcoin:30.1.7/`, `ping=161ms`, connected `28.4 min`) had `presynced_headers=-1`, `synced_headers=4,257,115`, `bytesrecv.headers=359,874,208` (~`360 MB`, ~`2,092` batches of 2,000 already-known headers starting around height `~72,600`), and `bytessent.getheaders=2,273,394` (~`2.27 MB`). Crawled ~`40+ min` (~`530 MB` total) before reaching the `6,131,636` checkpoint to get disconnected. | `NET-9` fast-forward only runs when `peer.m_headers_sync != nullptr`; when `IsAncestorOfBestHeaderOrTip()` skips `TryLowWorkHeadersSync()`, `ProcessHeadersMessage()` blindly sends `GetLocator(pindexLast)` on every full batch |

---

## 4. Detailed Root-Cause Breakdown (Exact Source Lines)

### 4.1 Bug 1 — `ConsiderEviction()` Kills Honest Peers Mid-`PRESYNC` at 22 Minutes
- **Locations:** `284`: `src/net_processing.cpp:5827-5885` (`262`: `5423-5478`)
- During `PRESYNC`, `ProcessHeadersMessage()` returns early (`net_processing.cpp:3458-3460`), so `pindexBestKnownBlock` stays `nullptr` while `state.fSyncStarted == true`.
- At `t = 20min`, line 5872 calls `MaybeSendGetHeaders(pto, GetLocator(state.m_chain_sync.m_work_header->pprev), peer)`. For Genesis, `pprev == nullptr`, sending an empty locator that the peer ignores (`net_processing.cpp:4843-4846`).
- At `t = 22min`, line 5864 disconnects the peer (`best known block = <none>`), wasting 22 min and restarting from height 0 on a new peer.
- **Misleading log message:** `"for old chain"` does **not** mean the peer is on a fork when `best known block = <none>` and `benchmark blockhash` is Genesis (`000001faef...`) — a genuinely forked/lagging peer post-IBD logs a real block hash (its fork point or stale tip), not `<none>`.

### 4.2 Bug 2 — `NetMsgType::INV` (Every 64s) Stampede & Spurious Abort
- **Locations:** `284`: `src/net_processing.cpp:4634-4660` (`262`: `4255-4265`)
- **Stampede:** Every 64s block `INV` starts a fresh `GETHEADERS(m_best_header)` → `HeadersSyncState` on another outbound peer until all 18 outbound peers are presyncing concurrently. With forked `30.1.x` / `26.2.0` / `28.4.0` double-fee peers also broadcasting blocks every ~64s, distinct `INV`s arrive ~every 30s and fill all 18 slots even faster.
- **Spurious abort:** Because line 4646 checks `if (state.fSyncStarted || ...)`, if the initial sync peer ever pauses > `HEADERS_RESPONSE_TIME` (`2min`), the next 64s `INV` sends `GETHEADERS(Genesis)` to it, causing `HeadersSyncState` to abort with `non-continuous headers` (`headerssync.cpp:149-156`) and restart from height 0.
- **Fork resilience with a 2–3 peer cap:** Even if one of the 2–3 initial presync peers is on the double-fee fork, headers `0..fork_height` (well past `6,132,000`) are identical on both chains; once `REDOWNLOAD` passes `min_work`, valid-chain peers fast-forward straight to tip and supply the real-chain tip headers, while full-block validation rejects the invalid double-fee block and disconnects forked peers.

### 4.3 Bug 3 — `TipMayBeStale()` (3.2 min) & `EvictExtraOutboundPeers()` Churn
- **Locations:** `284`: `src/net_processing.cpp:1639-1647`, `5934-6015` (`262`: `1469-1477`, `5480-5605`)
- `3 × 64s = 192s` (3.2 min) fires continuously while `mapBlocksInFlight.empty()` during `PRESYNC`, spinning up extra outbound peers and running `EvictExtraOutboundPeers()` against unprotected presync peers (`m_last_block_announcement == 0`).

### 4.4 Bug 4 — 6× Redundant Scrypt `CBlockHeader::GetHash()` on V1 Headers (`0..319,002`)
- **Locations:**
  1. `src/primitives/block.cpp:14-19`: `GetHash()` calls `scrypt_1024_1_1_256` whenever `nVersion <= 6` (all 319,002 blocks before Protocol V2).
  2. `src/net_processing.cpp:3079`: `CheckHeadersAreContinuous()` calls `header.GetHash()` (**Scrypt #1**).
  3. `src/headerssync.cpp:276`: `ValidateAndStoreRedownloadedHeader()` calls `header.GetHash()` (**Scrypt #2**; plus `#2b` at line 264 on commitment heights).
  4. `src/headerssync.cpp:292`: `PopHeadersReadyForAcceptance()` calls `ret.back().GetHash()` (**Scrypt #3**).
  5. `src/validation.cpp:4459`: `AcceptBlockHeader()` calls `block.GetHash()` (**Scrypt #4**).
  6. `src/validation.cpp:4317`: `ContextualCheckBlockHeader()` calls `block.GetHash()` for `CheckHardened()` (**Scrypt #5**).
  7. `src/node/blockstorage.cpp:223`: `AddToBlockIndex()` calls `block.GetHash()` (**Scrypt #6**).
- During `PRESYNC`, `CheckHeadersAreContinuous()` (`net_processing.cpp:3079`) runs **1× Scrypt per header** (`headerssync.cpp:149, 198, 307` only call `GetHash()` ~5 times per 2,000-header batch) — still multiplied by **18 concurrent peers** (~5.7M Scrypt hashes across `PRESYNC` alone, plus `~3.8M` per concurrent `REDOWNLOAD` peer!).
- Note also: `HasValidProofOfWork()` (`validation.cpp:4212-4229`, calling `header.GetPoWHash()` at line `4227`) checks PoW on the first `10,000` PoW blocks in both `PRESYNC` and `REDOWNLOAD` (only 10k blocks = ~5s, whereas the 319,002 V1 `GetHash()` calls × 6 × multiple `REDOWNLOAD` peers cost **~12–15 minutes**!).
- **Applies on Intel/AMD x86_64 too (even with SSE2):**
  - Even with `--enable-sse2`, `scrypt_1024_1_1_256_sp_sse2()` (`src/crypto/scrypt-sse2.cpp:97-138`) is memory-hard (128 KiB scratchpad, 4,096 Salsa20/8 mixes + 2× software `PBKDF2_SHA256`, ~60–120 µs/hash — still **~1,000× slower** than hardware SHA256d, costing ~2–4 min single-threaded CPU per `REDOWNLOAD` peer at 6× calls).
  - Furthermore, **`--enable-sse2` is disabled by default** in `configure.ac:265-269` (`use_sse2=no`), so default x86_64 builds fall back to scalar `scrypt_1024_1_1_256_sp_generic()` (~150–250 µs/hash), and ARM64 has no NEON Scrypt path. Eliminating the `6× → 1×` redundant calls (Option 2a) therefore yields a **5–6× V1 speedup on every architecture**.

### 4.5 Bug 5 — Duplicate `REDOWNLOAD` & Uncoordinated `PRESYNC` Peers
- **Locations:** `284`: `src/net_processing.cpp:3407-3439`, `3106-3150`, `src/headerssync.cpp:166-174`
- When `peer=3` transitions from `PRESYNC` to `REDOWNLOAD`, `m_best_header` is still at height 0 (then `1..319,002`), far below `nMinimumChainWork`.
- Other peers in `m_headers_presync_stats` keep running `PRESYNC` and entering duplicate `REDOWNLOAD`s (`peer=7` joined `REDOWNLOAD` 1m43s after `peer=3`), doubling Scrypt CPU and bandwidth contention on the single `ThreadMessageHandler` thread.

### 4.6 Bug 6 — Post-Presync Known-Headers Crawl Loop (`peer.m_headers_sync == nullptr`)
- **Locations:** `284`: `src/net_processing.cpp:3407-3439`, `3486-3493`, `3505-3511`, `3532-3538` (`262`: `3183-3215`, `3261-3268`, `3280-3286`, `3306-3312`)
- **Exact mechanism:**
  1. A slow peer receives an early `getheaders` (e.g. around height `~72,600`) while a faster peer races ahead and syncs `m_best_header` all the way to tip (`6,148,100`).
  2. When the slow peer's 2,000-header batch arrives, `peer.m_headers_sync` is `nullptr`, so the `NET-9` fast-forward block (`net_processing.cpp:3407-3439` / `262:3183-3215`) is **skipped completely**.
  3. Because `last_received_header` is already in `m_blockman` and an ancestor of `m_best_header`, `IsAncestorOfBestHeaderOrTip(last_received_header)` sets `already_validated_work = true` (`3490-3492` / `262:3265-3267`), which skips `TryLowWorkHeadersSync()` (`presynced_headers` stays `-1`).
  4. At the end of `ProcessHeadersMessage()` (`3532-3538` / `262:3306-3312`), `nCount == MAX_HEADERS_RESULTS && !have_headers_sync` is true, so the node blindly sends `MaybeSendGetHeaders(pfrom, GetLocator(pindexLast), peer)` — requesting the next 2,000 already-known headers instead of jumping to `m_best_header`.
- **Impact:** Repeats ~3,000 round-trips (**~530 MB wasted bandwidth** and **~40+ minutes** on a `161 ms` peer) per slow straggler — and keeps forked peers (such as `/Blackcoin:30.1.7/`) connected for ~40 minutes before they finally reach the `6,131,636` checkpoint and get disconnected.
- **Infinite-loop pitfall to avoid in the fix:** Fast-forwarding to `GetLocator(m_best_header->pprev)` **must be one-shot per target height** (e.g. track `m_last_fast_forward_height` on `Peer`). On a forked peer whose split is ~16k blocks below tip (e.g. `6,131,636` vs. `6,148,100`), the exponential-backoff locator's first common ancestor is `~6,115,324`. The peer then replies with `6,115,325..6,117,324` — which is *still* 2,000 already-known ancestor headers. Re-sending `GetLocator(m_best_header->pprev)` unconditionally would loop forever on `6,115,324`; making it one-shot lets the peer walk the remaining ~8 batches (~1.4 MB, ~2 seconds) straight into the checkpoint and disconnect.

### 4.7 Secondary Items
- **`m_max_commitments` bound (`headerssync.cpp:44`):** Uses Bitcoin's `6 blocks/sec` formula (`~4.26M` commitments = ~530 KB/peer) vs. Qtum's PoS 16s-mask bound (`~44k` commitments = ~5.5 KB/peer on Mainnet).
- **UX jump (`99.75% → 0.03%`):** `headerssync.cpp:173` logs `Initial headers sync transition` at `BCLog::NET` (invisible by default), so operators only see `Pre-synchronizing ... 99.75%` followed by `Synchronizing ... 0.03%`.
- **Post-fork checkpoint (`chainparams.cpp`, now deployed):** Hardened checkpoint at height `6,131,636` now rejects forked `30.1.x`/`26.2.0`/`28.4.0` headers at header validation (`AcceptBlockHeader: forked chain older than last checkpoint`) instead of waiting for full-block validation. Fixing Bug 6 ensures slow/straggler forked peers reach that checkpoint in ~2 seconds instead of ~40 minutes.

---

## 5. Why Previous Fixes Didn't Resolve This

Several past commits touched header sync, timeouts, and anti-DoS validation, but none addressed the five root causes proven above:

| Commit | What It Changed | What It Actually Fixed | Why Pre-Sync Still Stalled & Restarted |
| :--- | :--- | :--- | :--- |
| **`58b5f4e388`** (`net_processing.cpp`) | Shrunk `CHAIN_SYNC_TIMEOUT` (`20m → 512s`) and `STALE_CHECK_INTERVAL` (`10m → 256s`) for 64s blocks | Steady-state tip/peer responsiveness | **Made fresh IBD pre-sync worse:** cut eviction to ~10.5 min (impossible for 6.13M headers) and triggered `EvictExtraOutboundPeers()` every ~4.5 min mid-presync. |
| **`559b6217e5`** (`NET-9`, `net_processing.cpp`) | 1) Restored `CHAIN_SYNC_TIMEOUT{20min}`<br>2) Gated `INV` fallback on `fPreferredDownload`<br>3) Fast-forwarded stale `HeadersSyncState` once `m_best_header >= min_work` | Stopped **inbound** peer storms and cleared stragglers that still had an active `HeadersSyncState` **after** `REDOWNLOAD` finished | Left **5 blind spots:**<br>• **22 min is still too short** under 18-peer + Scrypt load, and `ConsiderEviction()` still ignores `peer.m_headers_sync` and sends an empty `Genesis->pprev` locator.<br>• **All 18 outbound peers** (`16` full-relay + `2` block-relay) have `fPreferredDownload = true`, so every 64s `INV` still launched an 18-peer `PRESYNC` stampede.<br>• Fast-forward only triggers once `m_best_header >= min_work` (`6,132,000`), so it does **nothing** during `PRESYNC` or `1%–99%` of `REDOWNLOAD` (allowing `peer=7` and `peer=2` to enter duplicate `REDOWNLOAD`s at height `0` and choke `peer=3` via Scrypt).<br>• **Bug 6:** Fast-forward only runs when `peer.m_headers_sync != nullptr`; stragglers that bypassed `HeadersSyncState` via `IsAncestorOfBestHeaderOrTip()` still crawl 2,000 already-known headers at a time via `GetLocator(pindexLast)` (~530 MB / ~40 min wasted).<br>• Left `STALE_CHECK_INTERVAL{256s}` unchanged *(now restored to `10min` in `v28.4`, matching `v26.2`/upstream)*. |
| **`8c417e56c3`** (`headerssync.cpp`) | Restored `HEADER_COMMITMENT_PERIOD{568}` and `REDOWNLOAD_BUFFER_SIZE{10071}` | Commitment RAM & pre-validation ring-buffer sizing | Pure memory-tuning constants — zero effect on peer evictions, 18-peer `INV` pileup, or V1 Scrypt CPU. |
| **`14459f0340`** (`NET-6`, `net_processing.cpp`) | Scaled `BLOCK_DOWNLOAD_TIMEOUT_BASE` (`64s → 256s`) and `PER_PEER` (`32s → 128s`) | Full-block download timeouts for slow/Tor peers | Applies only to **full block** downloads after header sync — not `PRESYNC` or `REDOWNLOAD`. |
| **`078dfc8fd1`, `37169bdf67`, `02a7cf559e`, `5f1b33d6cf`** (`POS-2`) & **`07a8ff10eb`, `d2929f991e`, `136155aea1`** | Hardened `HasValidProofOfWork` / `PermittedDifficultyTransition`, bounded header spam filter memory, removed instant discouragement on `BLOCK_HEADER_SYNC` | Anti-DoS security, memory safety, and false peer bans | Security and correctness fixes — never touched `ConsiderEviction()`, `INV` concurrency, duplicate `REDOWNLOAD`, or the **6× V1 Scrypt `GetHash()`** bottleneck. |

**Key takeaway:** Previous patches were applied without a full second-0 `-debug=net` profile of fresh mainnet IBD. None capped outbound `HeadersSyncState` concurrency, none shielded active `PRESYNC` peers from `ConsiderEviction()` / `TipMayBeStale()`, none prevented duplicate `REDOWNLOAD`s before `min_work`, none fast-forwarded post-presync stragglers crawling known headers (Bug 6), and none eliminated the 6× V1 Scrypt hashing bottleneck.

---

## 6. Options & Choices

### Option 1 (Recommended Core Fix): Fix Bugs 1, 2, 3, 5, and 6 in `net_processing.cpp`
Keep `HeadersSyncState` fully intact across Mainnet, Testnet, and Regtest, and fix peer lifecycle & coordination:
1. **`ConsiderEviction()` (`net_processing.cpp:5833`):** Skip eviction while `peer.m_headers_sync != nullptr` **and the peer is making progress** (see the stall watchdog in item 5). Keep `CHAIN_SYNC_TIMEOUT{20min}` unchanged for steady-state. Also guard `m_work_header->pprev ? m_work_header->pprev : m_work_header` so `GetLocator(nullptr)` is never sent.
   - *Note:* the skip is the real fix. The `pprev` guard is only defensive: sending a *non-empty* locator to a peer mid-`PRESYNC` would make it reply from height 1 and abort its `HeadersSyncState` with `non-continuous headers`.
2. **`NetMsgType::INV` (`net_processing.cpp:4646`):**
   - Skip sending `GETHEADERS(m_best_header)` to any peer that already has `peer->m_headers_sync != nullptr`.
   - Cap concurrent `INV`-triggered presync peers at **`MAX_CONCURRENT_HEADERS_PRESYNC = 2` (or `3`)** so a slow initial peer can still be overtaken by a fast backup without launching an 18-peer stampede.
   - Also enforce the cap inside `TryLowWorkHeadersSync()` (`net_processing.cpp:3166-3210`) as a catch-all: `m_headers_presync_stats` is only filled after a peer's *first* batch is processed (`3125`), so an `INV`-only check can briefly over-admit; the `TryLowWorkHeadersSync()` guard also covers any other path that creates a `HeadersSyncState`. When over the cap, ignore the headers (no punishment).
   - Skip starting *any* new `INV`-triggered presync if a peer is already actively in `REDOWNLOAD`.
3. **`TipMayBeStale()` & `EvictExtraOutboundPeers()` (`net_processing.cpp:1639-1647`, `5895-5932` / `5935-5985`):**
   - Return `false` from `TipMayBeStale()` while any peer is in `m_headers_presync_stats`.
   - Skip evicting any peer present in `m_headers_presync_stats` in `EvictExtraOutboundPeers()`.
4. **Single-active-`REDOWNLOAD` coordination (Bug 5):**
   - Track whether any peer is currently in `HeadersSyncState::State::REDOWNLOAD` (`NodeId m_headers_redownload_peer` or check `m_headers_presync_stats` where `!stats.second.has_value()`).
   - Once 1 peer is actively in `REDOWNLOAD`, pause or abort other peers' `HeadersSyncState` (they will fast-forward straight to tip once `m_best_header` crosses `min_work`). If the active redownloader disconnects/aborts, the next peer starts a **new `PRESYNC` from `m_best_header`** (already-accepted headers are kept, so only the remaining height is re-presynced — not a resume mid-`REDOWNLOAD`).
5. **Header-sync stall watchdog (required by items 1, 2 and 4):**
   - Today the only stall protection during header sync is `m_headers_sync_timeout` (`net_processing.cpp:6629-6657`, ~117 min), and it only covers the single `fSyncStarted` peer. `INV`-triggered presync peers have **no** stall timeout at all.
   - Once `ConsiderEviction()` is skipped, new presyncs are capped, and only 1 `REDOWNLOAD` is allowed, a stalling (or malicious) peer could freeze header sync for up to ~2 hours.
   - Fix: for any peer with `m_headers_sync != nullptr`, if `m_last_getheaders_timestamp` is set and older than `HEADERS_RESPONSE_TIME` (`2min`), drop its `HeadersSyncState` + `m_headers_presync_stats` entry (disconnect if not `NoBan`). `m_last_getheaders_timestamp` is already cleared on every successful headers batch (`net_processing.cpp:3089`, `3480`), so no new state is needed.
6. **One-shot post-presync fast-forward (Bug 6 — `net_processing.cpp:3532-3538`, `262:3306-3312`):**
   - When `nCount == MAX_HEADERS_RESULTS && !have_headers_sync && !received_new_header`, check under `cs_main` whether `m_chainman.m_best_header` has progressed far ahead of `pindexLast` (e.g. `m_best_header->nHeight > pindexLast->nHeight + int(MAX_HEADERS_RESULTS)`), `IsAncestorOfBestHeaderOrTip(pindexLast)`, **and** `peer.m_last_fast_forward_height < target_height` (one-shot per target height).
   - If so, record `peer.m_last_fast_forward_height = target_height` and call `MaybeSendGetHeaders(pfrom, GetLocator(pindexStart), peer)` with `pindexStart = m_best_header->pprev ? m_best_header->pprev : m_best_header` instead of `GetLocator(pindexLast)`.
   - **Result:** Good peers jump straight to tip in 1 round-trip; forked peers jump straight to the locator's common ancestor (~`6,115,324`), walk ~8 batches (~2s) without looping, hit the `6,131,636` checkpoint, and disconnect immediately.

| Aspect | Assessment |
| :--- | :--- |
| **Stops 22-min kills, stale-tip churn, 18-peer stampede, duplicate `REDOWNLOAD`, and post-presync crawl loops?** | **Yes** |
| **Preserves Testnet/Regtest PoW DoS protection?** | **Yes** (`HeadersSyncState` untouched) |
| **Risk** | **Low** — localized to `src/net_processing.cpp`, zero validation/wire changes. **Only safe together with the stall watchdog (item 5).** |

---

### Option 2 (Highly Recommended Add-On to Option 1): Eliminate 6× V1 Scrypt Hashing + Polish
Combine Option 1 with targeted speed & clarity upgrades:

- **2a — Eliminate redundant V1 Scrypt `GetHash()` calls (5–6× faster on `0..319,002`!):**
  - Instead of re-running `scrypt_1024_1_1_256` 6 times per V1 header, either:
    - **Approach 2a-i (Cleanest, zero struct-size change):** Pass precomputed `const uint256& hash` through `AcceptBlockHeader` → `ContextualCheckBlockHeader` → `AddToBlockIndex` (cuts 3 → 1 Scrypt in validation), and in `headerssync.cpp` pass/store the `uint256` computed during `CheckHeadersAreContinuous()` (or compute once per header in `ValidateAndStoreRedownloadedHeader` and avoid re-hashing in `PopHeadersReadyForAcceptance` by storing `hash` or passing `prev_hash` — cuts 3 → 1 Scrypt in net/headerssync).
    - **Approach 2a-ii (Simplest, catches *every* caller everywhere):** Thread-local/small LRU or `mutable std::optional<uint256>` cache? *(Caution: `CBlockHeader` is mutated in-place during mining/staking `nNonce`/`nTime` loops, so a mutable field inside `CBlockHeader` is error-prone! **Approach 2a-i — explicit `const uint256& hash` parameter — is the safer choice, with no extra memory.**)*
  - Combined with Option 1's single-`REDOWNLOAD` + 2-peer cap, V1 (`0..319,002`) drops from **~15 minutes** (live: ~350 hdr/s with 2 redownloaders) to roughly **~1.5 min per pass per peer** on ARM64/x86 generic Scrypt (~250 µs/hash × 319k), or **~0.5–1 min** on x86 with SSE2 — about **~3–4 min total** for V1 across `PRESYNC` (2 peers) + `REDOWNLOAD` (1 peer) on the slowest build.
- **2b — Log `PRESYNC → REDOWNLOAD` transition at `LogInfo` (`headerssync.cpp:173`):** Makes it obvious in `debug.log` that pass 1 succeeded and pass 2 started (not a crash/reset).
- **2c — Tighter Mainnet `m_max_commitments` (`headerssync.cpp:44`):** Use Qtum's 16s-mask formula when `nLastPOWBlock != 0x7fffffff` (keeping `6 blocks/sec` on Testnet/Regtest), cutting worst-case per-peer commitment memory ~100× (~530 KB → ~5.5 KB).
  - *Review note:* with a presync cap of 2–3 peers, total commitment memory is already only ~1–1.6 MB, so 2c gives little benefit. It also changes when an honest sync is aborted, so it carries more risk than gain. **Recommended: defer 2c.**

---

### Option 3 (Aggressive Speedup — 1-Pass Sync): Checkpoint-Aware Bypass
- **3A (`MAX_HEADERS_RESULTS > 2000`):** Not viable (P2P wire-breaking; existing peers ban `nCount > 2000`).
- **3B (Skip 2-pass `HeadersSyncState` below hardcoded checkpoints):** Cuts 12.3M → 6.14M headers (~2× faster on V2+ headers), **but** reopens a low-work header memory-flood window between hardcoded checkpoints (`~200k–3M` headers) unless paired with `-headerspamfilterduringibd=1` and weakens Testnet PoW protection. Not needed once Option 1 + 2a bring total fresh IBD header sync down to **~12–18 minutes** on a fast peer!

---

### Option 4 (Operator Workaround Only)
- `-whitelist=noban@<trusted-peer>` bypasses `HeadersSyncState` (`net_processing.cpp:3498`) for personal/LAN nodes, but does not help public users.

---

## 7. Implementation Blueprint (Option 1 + Option 2a/2b, 2c optional)

### 7.1 Lock-Order Safety (`blackcoin-more-284`)
Verified across `src/net_processing.cpp`:
- `m_headers_presync_mutex` is a **pure leaf lock** (never acquires any other mutex).
- `peer.m_headers_sync_mutex` only ever acquires `m_headers_presync_mutex` — never `cs_main`, `m_peer_mutex`, or `m_connman.GetNodesMutex()`.
- Therefore `cs_main` → `peer.m_headers_sync_mutex` → `m_headers_presync_mutex` and `cs_main` → `m_connman.GetNodesMutex()` → `m_headers_presync_mutex` are deadlock-free.
- `m_headers_presync_stats` is `GUARDED_BY(m_headers_presync_mutex)` (`net_processing.cpp:1142`), so `TipMayBeStale()` / `EvictExtraOutboundPeers()` must take `m_headers_presync_mutex` (as a leaf, under `cs_main`) before reading it.

### 7.2 Concrete Edits (`blackcoin-more-284`)
1. **`src/net_processing.cpp`:**
   - Add `static constexpr size_t MAX_CONCURRENT_HEADERS_PRESYNC = 2;` (or `3`).
   - `ConsiderEviction()` (`5833-5885`): reset/skip eviction while `peer.m_headers_sync != nullptr`; guard `m_work_header->pprev` fallback.
   - `NetMsgType::INV` (`4645-4660`): skip if `peer->m_headers_sync != nullptr`; cap `!state.fSyncStarted` launches by `m_headers_presync_stats.size() < MAX_CONCURRENT_HEADERS_PRESYNC` and no peer currently in `REDOWNLOAD`.
   - `TipMayBeStale()` (`1639-1647`): return `false` while `!m_headers_presync_stats.empty()`.
   - `EvictExtraOutboundPeers()` (`5898-5962`): skip peers present in `m_headers_presync_stats` in both the block-relay (`5898-5905`) and full-outbound (`5948-5962`) eviction loops.
   - Single-`REDOWNLOAD` guard (`IsContinuationOfLowWorkHeadersSync` / `ProcessHeadersMessage`): when a peer is already in `REDOWNLOAD` (`!stats.second.has_value()`), abort duplicate `HeadersSyncState` instances on other peers instead of letting them enter parallel `REDOWNLOAD`s. If the active redownloader disconnects/aborts, `m_best_header` already preserves all accepted headers so the next peer resumes from `m_best_header` (skipping already-accepted V1 blocks).
   - `TryLowWorkHeadersSync()` (`3166-3210`): refuse to create a new `HeadersSyncState` when the presync cap is reached or a peer is in `REDOWNLOAD` (catch-all for the `INV` cap).
   - Header-sync stall watchdog (Option 1 item 5): for **every** peer with `m_headers_sync != nullptr` (both the `fSyncStarted` peer and `INV`-triggered peers), if `m_last_getheaders_timestamp` is older than `HEADERS_RESPONSE_TIME` (`2min`), drop its `HeadersSyncState` and `m_headers_presync_stats` entry (disconnect if not `NoBan`). This frees cap slots and prevents a stalling `REDOWNLOAD` peer from freezing sync.
   - Post-presync fast-forward (Bug 6, `net_processing.cpp:3532-3538`): add `int m_last_fast_forward_height GUARDED_BY(g_msgproc_mutex){0};` (or atomic) on `Peer`; when `!received_new_header && nCount == MAX_HEADERS_RESULTS && !have_headers_sync` and `pindexLast` is an ancestor of `m_best_header` by `> MAX_HEADERS_RESULTS` blocks and `m_last_fast_forward_height < target_height`, send `GetLocator(m_best_header->pprev)` once instead of `GetLocator(pindexLast)`.
2. **`src/headerssync.cpp` / `src/validation.cpp` / `src/node/blockstorage.cpp` (Option 2a/2b/2c):**
   - Pass precomputed `const uint256& hash` from `AcceptBlockHeader()` (`validation.cpp:4459`) into `ContextualCheckBlockHeader()` (`validation.cpp:4317`) and `AddToBlockIndex()` (`blockstorage.cpp:223`), immediately eliminating 2 of the 3 Scrypt calls in validation (zero extra memory).
   - Reuse hashes computed in `CheckHeadersAreContinuous()` (`net_processing.cpp:3079`) inside `HeadersSyncState::ProcessNextHeaders()` (`headerssync.cpp:264, 276`) and optionally pass popped hashes from `PopHeadersReadyForAcceptance()` (`headerssync.cpp:292`) → `ProcessNewBlockHeaders()` → `AcceptBlockHeader()` (keeps `static_assert(sizeof(CompressedHeader) == 52)` untouched while cutting **6× Scrypt → 1× Scrypt** on `0..319,002`).
   - Upgrade `headerssync.cpp:173` transition log to `LogInfo(...)` (2b) and apply PoS `m_max_commitments` bound on Mainnet (2c).

### 7.3 Verification Plan (after implementation)
- Unit: `headers_sync_chainwork_tests`.
- Functional: `p2p_headers_sync_with_minchainwork.py`, `p2p_outbound_eviction.py` (must still pass with `CHAIN_SYNC_TIMEOUT{20min}`), `p2p_ibd_stalling.py`, `p2p_sendheaders.py`.
- New functional cases: (a) presync peer is not evicted by `ConsiderEviction()` while making progress; (b) at most `MAX_CONCURRENT_HEADERS_PRESYNC` peers presync at once; (c) a peer that stops answering `GETHEADERS` mid-`PRESYNC`/`REDOWNLOAD` is dropped after `HEADERS_RESPONSE_TIME` and another peer takes over; (d) a straggler peer sending already-known ancestor headers without `m_headers_sync` is fast-forwarded once to `m_best_header->pprev` (and a forked peer does not loop).
- Live: fresh mainnet IBD with `-debug=net`, confirming no `for old chain, best known block = <none>`, no `Potential stale tip detected` during presync, max 2–3 `Initial headers sync started` lines, and a single `Initial headers sync transition`.

### 7.4 Backport Notes for `blackcoin-more-262`
- `ConsiderEviction()`, `INV` self-guard, Bug 6 post-presync fast-forward (`src/net_processing.cpp:3306-3312`), and `2a` (`GetHash()` deduplication in `validation.cpp` / `blockstorage.cpp` / `headerssync.cpp`) apply identically to `262`.
- `262` already carries `m_headers_presync_mutex` / `m_headers_presync_stats` in `src/net_processing.cpp`, so the presync cap and `TipMayBeStale()` / `EvictExtraOutboundPeers()` guards port cleanly as well.

---

## 8. Decisions Needed Before Implementing

1. **Scope:**
   - [ ] **Option 1 (incl. stall watchdog + Bug 6) + Option 2a/2b (Recommended)** — fixes all 6 bugs, caps concurrent presyncs, enforces 1 active `REDOWNLOAD`, fast-forwards post-presync stragglers, and eliminates 6× redundant V1 Scrypt hashing (~5–6× faster on `0..319,002`); 2c deferred
   - [ ] **Option 1 only** — `net_processing.cpp` lifecycle & coordination fixes only (leaves 6× V1 Scrypt as-is)
2. **Concurrency cap (`MAX_CONCURRENT_HEADERS_PRESYNC`):** `2` or `3`? *(Live tests proved `>= 2` is critical so a fast peer overtakes a slow initial `peer=0/1`!)*
3. **Target repos:** `blackcoin-more-284` only, or also backport to `blackcoin-more-262`?
