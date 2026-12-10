# Pre-Header Sync (`HeadersSyncState`) Diagnosis & Optimization Plan

**Target:** `blackcoin-more-284` (`v28.x-dev`, v28.4.2) — with backport notes for `blackcoin-more-262` (`26.x`)  
**Scope:** Initial header pre-synchronization (`PRESYNC` → `REDOWNLOAD`), peer eviction/timeout interactions, and sync speed across **Mainnet** (PoW `1..10,000`, PoS `10,001+`), **Testnet** (PoW + PoS active), and **Regtest** (PoW + PoS active).

---

## 1. Executive Summary

During a fresh IBD from genesis, Blackcoin nodes frequently experience **very slow header pre-sync that repeatedly aborts and restarts from height 0**.

This happens because Bitcoin Core's `HeadersSyncState` and outbound peer-eviction timers were tuned for **~900k headers** at **600s block spacing**, whereas Blackcoin Mainnet has **~6.14M headers (~7× more)** at **64s block spacing (~9.4× faster)** — and Testnet has **~3.06M headers** at 64s spacing with active PoW.

Specifically:
1. **Two-pass download math:** `PRESYNC` (~3,072 round-trips) + `REDOWNLOAD` (~3,072 round-trips) = **~6,144 sequential `GETHEADERS`/`HEADERS` round-trips** (~12.3M headers, ~1.08 GB of header traffic, hashing the 10k Scrypt PoW headers twice). At 350–500ms RTT, `PRESYNC` alone takes **18–26 minutes**.
2. **Three bugs in `src/net_processing.cpp` actively kill or abort `PRESYNC` before it finishes:**
   - `ConsiderEviction()` disconnects the syncing peer after **22 minutes** (and sends an empty `GETHEADERS` locator from `Genesis->pprev == nullptr`).
   - `NetMsgType::INV` (firing every **64s** on each new PoS block) spins up simultaneous `PRESYNC` loops on **all 16 outbound peers** *and* aborts an active `PRESYNC` with `non-continuous headers` if that peer ever pauses > 2 min.
   - `TipMayBeStale()` fires after just **3.2 minutes** (`3 × 64s`) while `mapBlocksInFlight.empty()` is true during `PRESYNC`, triggering extra-peer churn and `EvictExtraOutboundPeers()` against unprotected presync peers.

> [!NOTE]
> **PoW on Testnet & Regtest:** Because PoW mining remains active on Testnet (`nLastPOWBlock = 0x7fffffff`, `nMinimumChainWork` set at block `3,056,000`) and Regtest (as well as Mainnet blocks `1..10,000`), any optimization plan must preserve PoW header-DoS protection on those networks rather than blindly deleting `HeadersSyncState`.

---

## 2. Root-Cause Analysis (Verified in Source)

### 2.1 Round-Trip Math: Bitcoin vs. Blackcoin

| Metric | Bitcoin Core 28.4 | Blackcoin Mainnet | Blackcoin Testnet |
| :--- | ---: | ---: | ---: |
| Target block spacing | `600s` | `64s` | `64s` |
| Chain height (Dec 2026) | ~900,000 | ~6,144,000 | ~3,060,000 |
| `PRESYNC` round-trips (`2,000` hdr/msg) | ~450 | ~3,066 | ~1,528 |
| `PRESYNC` + `REDOWNLOAD` total round-trips | ~900 | ~6,144 | ~3,060 |
| Time @ `100ms` RTT (both passes) | ~1.5 min | ~10.2 min | ~5.1 min |
| Time @ `350ms` RTT (`PRESYNC` alone / both) | 2.6 / 5.2 min | **17.9 / 35.8 min** | 8.9 / 17.8 min |
| Time @ `500ms` RTT / Tor (`PRESYNC` alone / both) | 3.8 / 7.5 min | **25.6 / 51.2 min** | 12.7 / 25.5 min |
| `m_headers_sync_timeout` budget (`net_processing.cpp:6322`) | ~30 min | **~120 min** | ~120 min |
| `ConsiderEviction()` cutoff (`CHAIN_SYNC_TIMEOUT + 2m`) | 22 min | **22 min (kills peer!)** | 22 min |
| `TipMayBeStale()` threshold (`3 × nTargetSpacing`) | 30 min | **3.2 min (192s!)** | **3.2 min (192s!)** |

### 2.2 Bug 1 — `ConsiderEviction()` Kills Honest Peers Mid-`PRESYNC` at 22 Minutes
- **Location:** `src/net_processing.cpp:5827-5885` (`262`: `src/net_processing.cpp:5423-5478`)
- **Mechanism:**
  1. During the entire `PRESYNC` phase, `ProcessHeadersMessage()` returns early at `src/net_processing.cpp:3458-3460` (`if (headers.empty()) return;`), so `UpdatePeerStateForReceivedHeaders()` is never called and `state.pindexBestKnownBlock` remains `nullptr`.
  2. `state.fSyncStarted` is already `true` (`net_processing.cpp:6321`), and `state.m_chain_sync.m_protect` is `false`.
  3. On the first call to `ConsiderEviction()`, `m_timeout` is set to `now + CHAIN_SYNC_TIMEOUT` (`20min`) with `m_work_header = m_chainman.ActiveChain().Tip()` (Genesis).
  4. At `t = 20min`, `ConsiderEviction()` executes:
     ```cpp
     MaybeSendGetHeaders(pto, GetLocator(state.m_chain_sync.m_work_header->pprev), peer);
     ```
     When `m_work_header` is Genesis, `Genesis->pprev` is `nullptr`. `GetLocator(nullptr)` returns an **empty locator**, which the remote peer silently ignores (`net_processing.cpp:4843-4846`, `LookupBlockIndex(uint256{}) == nullptr`).
  5. At `t = 22min` (`+ HEADERS_RESPONSE_TIME`), line 5864 disconnects the actively syncing peer:
     `Disconnecting outbound peer X for old chain, best known block = <none>`.
  6. All 22 minutes of presync progress are discarded, and sync restarts from height 0 on the next peer — creating an **infinite restart loop** on any peer with `>= ~350–400ms` RTT or Tor.

### 2.3 Bug 2 — `NetMsgType::INV` (Every 64s) Piles On All 16 Peers & Aborts Presync on Any 2-Min Lull
- **Location:** `src/net_processing.cpp:4634-4660` (`262`: `src/net_processing.cpp:4255-4265`)
- **Mechanism (two distinct failures from the same `if` block):**
  1. **16-peer presync stampede:** Every time a new block is staked (~every 64s), peers announce it via `MSG_BLOCK` `INV`. Because `*best_block != m_last_block_inv_triggering_headers_sync`, line 4646 starts a fresh `GETHEADERS(Genesis)` → `HeadersSyncState` on **one additional outbound peer per block**. Within ~15 minutes of a slow IBD, **all 16 outbound peers** are simultaneously running independent 6.14M-header `PRESYNC` loops, competing for CPU, memory, and bandwidth.
  2. **Spurious `non-continuous headers` abort on active presync peer:** Line 4646 starts with `if (state.fSyncStarted || ...)`. If our active presync peer ever takes slightly longer than `HEADERS_RESPONSE_TIME` (`2min`) on a single batch, the next 64s block `INV` triggers `MaybeSendGetHeaders(pfrom, GetLocator(m_chainman.m_best_header), *peer)` — where `m_best_header` is still **Genesis (height 0)**! The peer responds with headers `1..2000`, which hits `headers[0].hashPrevBlock != m_last_header_received.GetHash()` in `HeadersSyncState::ValidateAndStoreHeadersCommitments()` (`src/headerssync.cpp:149-156`), logging:
     `Initial headers sync aborted with peer=X: non-continuous headers at height=... (presync phase)`
     and immediately falls through to `TryLowWorkHeadersSync()` starting all over at height 0.

### 2.4 Bug 3 — `TipMayBeStale()` (3.2 min) & `EvictExtraOutboundPeers()` Churn Presync Peers
- **Locations:** `src/net_processing.cpp:1639-1647`, `5934-6015` (`262`: `1469-1477`, `5480-5605`)
- **Mechanism:**
  1. `TipMayBeStale()` checks `m_last_tip_update < now - 3 * nTargetSpacing && mapBlocksInFlight.empty()`.
  2. At Blackcoin's 64s spacing, `3 * 64s = 192s` (**3.2 minutes** vs. 30 minutes in Bitcoin Core). Because `mapBlocksInFlight` is always empty during `PRESYNC`, `CheckForStaleTipAndEvictPeers()` declares `"Potential stale tip detected"` every 4.2 minutes (`STALE_CHECK_INTERVAL = 256s`) and opens extra outbound connections.
  3. 45s later, `EvictExtraOutboundPeers()` runs while all presyncing peers have `m_protect == false`, `vBlocksInFlight.empty() == true`, and `m_last_block_announcement == 0`. Whenever an active presync peer is evicted (or disconnects), `m_headers_presync_bestpeer` falls back to a slower peer behind it, causing the reported presync height/percentage to visibly jump backwards.

### 2.5 Secondary Issues & Security Reality Check
- **`m_max_commitments` uses Bitcoin's PoW 6-blocks/s formula** (`src/headerssync.cpp:44`): allows ~4.26M commitments (~2.42B headers, ~530 KB/peer) vs. Qtum's PoS timestamp-mask formula `(elapsed + MAX_FUTURE_BLOCK_TIME) / 16 + nLastPOWBlock` (~44k commitments, ~5.5 KB/peer). Not causing restarts, just ~100× looser than needed.
- **Progress UX jump (`99.8%` → `0.1%`):** During `REDOWNLOAD`, `stats.second` is `std::nullopt` (`net_processing.cpp:3118-3121`) and `PopHeadersReadyForAcceptance()` buffers the first `10,071` headers (`REDOWNLOAD_BUFFER_SIZE`), so logs/GUI climb `0% → 99.8%` in `PRESYNC`, pause, then reset to `0.1%` as accepted headers start from height 1.
- **PoS vs. PoW Anti-DoS Nuance:**
  - On **PoW** (Testnet, Regtest, Mainnet `1..10,000`), `CheckProofOfWork()` verifies unforgeable Scrypt work per header, so `HeadersSyncState` provides genuine low-work header-DoS protection.
  - On **PoS** (Mainnet `10,001+`), headers carry no verifiable stake proof until full blocks + UTXOs are validated; real PoS header-DoS defense comes primarily from `HeaderSpamFilter` + hardcoded checkpoints (`GetLastCheckpoint`) + `nMaxReorganizationDepth` (`500`).

---

## 3. Diagnostic Verification (`debug.log`)

Before or after applying fixes, run this on a fresh IBD log to see which exact abort/eviction trigger(s) fired:

```bash
grep -E "Initial headers sync|Disconnecting outbound|disconnecting extra|Potential stale|Timeout downloading headers" debug.log | tail -n 50
```

Expected signatures per root cause:
- `Disconnecting outbound peer X for old chain, best known block = <none>` → **Bug 1 (`ConsiderEviction`)**
- `Initial headers sync aborted with peer=X: non-continuous headers` → **Bug 2 (`INV` injecting `GETHEADERS(Genesis)`)**
- Multiple `Initial headers sync started with peer=...` within minutes → **Bug 2 (16-peer `INV` pileup)**
- `Potential stale tip detected` + `disconnecting extra outbound peer=` during presync → **Bug 3 (`TipMayBeStale` / `EvictExtraOutboundPeers`)**
- `Initial headers sync aborted with peer=X: incomplete headers message` → **Remote peer itself is unsynced / lagging** (normal abort, should move to next peer quickly)
- `Initial headers sync aborted with peer=X: invalid difficulty transition` → **`PermittedDifficultyTransition()` mismatch** (would indicate a `pow.cpp` rule bug if seen on an honest chain)

---

## 4. Options & Choices

### Option 1 (Recommended Baseline): Fix All 3 Restart Bugs + Cap Concurrent Presyncs
Keep `HeadersSyncState` fully intact across Mainnet, Testnet, and Regtest, and fix the 4 interactions in `src/net_processing.cpp`:

1. **`ConsiderEviction()` (`net_processing.cpp:5833`):** Skip eviction (and keep `m_timeout` reset/paused) while `peer.m_headers_sync != nullptr`. Let `m_headers_sync_timeout` (~2h budget, already scaled by `nTargetSpacing`) handle genuinely dead header-sync peers. Also guard `m_work_header->pprev` fallback (`m_work_header->pprev ? m_work_header->pprev : m_work_header`) so `GetLocator(nullptr)` is never sent.
2. **`NetMsgType::INV` — never interrupt active presync (`net_processing.cpp:4646`):** If `peer->m_headers_sync != nullptr`, skip sending `GETHEADERS(m_best_header)` on incoming block `INV`s.
3. **`NetMsgType::INV` — cap concurrent presync peers (`net_processing.cpp:4646`):** Only allow `!state.fSyncStarted` `INV`-triggered header syncs when active presync peers `< MAX_CONCURRENT_HEADERS_PRESYNC` (recommended: **2** — 1 primary + 1 backup in case primary stalls, instead of all 16 fighting over bandwidth).
4. **`TipMayBeStale()` & `EvictExtraOutboundPeers()` (`net_processing.cpp:1646`, `5950-5975`):**
   - Return `false` from `TipMayBeStale()` while any peer is actively in `HeadersSyncState` (`!m_headers_presync_stats.empty()`), OR skip evicting peers that have an active entry in `m_headers_presync_stats` inside `EvictExtraOutboundPeers()` (recommended: **do both**).

| Aspect | Assessment |
| :--- | :--- |
| **Stops restarts?** | **Yes** — eliminates all 3 restart/kill triggers + 16-peer pileup |
| **Preserves Testnet/Regtest PoW DoS protection?** | **Yes (100%)** |
| **Sync speed impact** | Still 2-pass (~12.3M headers on Mainnet), but runs uninterrupted at full single-peer speed without restarting or 16× contention |
| **Risk / upstream divergence** | **Very Low** — localized to `src/net_processing.cpp`, zero protocol/validation changes, all upstream `headerssync` tests stay green |

---

### Option 2 (Optional Add-On to Option 1): Tighten `HeadersSyncState` Bounds for PoS
Combine Option 1 with small tuning improvements inside `src/headerssync.cpp`:
- **2a — Tighter `m_max_commitments` (`headerssync.cpp:44`):** Match Qtum's formula on PoS-enabled chains (`(elapsed + MAX_FUTURE_BLOCK_TIME) / (nStakeTimestampMask + 1) + nLastPOWBlock` when `nLastPOWBlock != 0x7fffffff`, keeping the `6 blocks/sec` formula for Testnet/Regtest where PoW is unlimited). Shrinks worst-case per-peer commitment memory on Mainnet by ~100× (~530 KB → ~5.5 KB).
- **2b — Progress reporting continuity during `REDOWNLOAD`:** Optionally keep reporting `REDOWNLOAD` progress in `ReportHeadersPresync` / logs (e.g. `"Downloading verified blockheaders..."`) so users don't think presync "restarted from 0%" when transitioning from `PRESYNC (99.8%)` to `REDOWNLOAD (0.1%)`.

| Aspect | Assessment |
| :--- | :--- |
| **Risk** | **Low** — `2a` is pure memory-cap tightening on Mainnet; `2b` is logging/UI only |
| **Impact** | Prevents the visual illusion of a restart at `99.8% → 0.1%` and cuts per-peer presync memory cap |

---

### Option 3 (Speed Optimization — Cuts Header Sync Time in Half): Checkpoint-Aware Single-Pass Sync
Because Mainnet has a hardcoded checkpoint at height **`6,132,000`** (`chainparams.cpp:196`) and Testnet at **`3,056,000`** (`chainparams.cpp:305`), **100% of headers up to the last hardcoded checkpoint are already pinned to an exact cryptographic hash**.

There are two ways to avoid downloading 6.13M headers *twice* without weakening DoS protection:

- **Option 3A — Raise `MAX_HEADERS_RESULTS`?**  
  **Not viable.** Changing `MAX_HEADERS_RESULTS` (`2000`) is a P2P wire-breaking change (peers enforce `nCount > MAX_HEADERS_RESULTS` → `Misbehaving` disconnect at `net_processing.cpp:5364`).
- **Option 3B — Skip `HeadersSyncState` while syncing *below* `GetLastCheckpoint()` (or lower `m_minimum_required_work` / bypass presync for checkpoint-verified ancestors)?**  
  **Careful — subtle DoS trade-off!**
  - You cannot verify a header reaches the hardcoded checkpoint at `6,132,000` until you actually receive header `6,132,000` — an attacker could feed you a fake fork branching from height `5,000` and stop at height `6,131,999`, dumping `~6M` headers into `m_block_index` before hitting `6,132,000`!
  - Even with checkpoints every ~500k–1M blocks (e.g. `5,805,000` → `5,930,110` → `6,132,000`), an attacker could still branch off after checkpoint $k$ and feed up to the gap size (`~200k–3M` headers) into `m_block_index` unless bounded by `HeaderSpamFilter` or checkpoints.
  - On **Testnet** (PoW active, gap `2,865,000` → `3,056,000`), skipping `HeadersSyncState` would weaken PoW low-work header protection.
  - **When 3B *can* be safe:** Only if paired with `-headerspamfilterduringibd=1` (currently `false` by default) or dense checkpoints + strict per-peer unverified-header limits — which is a much larger design change than Option 1.

| Aspect | Assessment |
| :--- | :--- |
| **Sync speed impact** | **~2× faster** fresh IBD header sync (~6.14M headers instead of ~12.3M) |
| **Risk** | **Medium–High** — reopens low-work header memory-flood window between hardcoded checkpoints unless carefully bounded; diverges from Bitcoin Core's anti-DoS model |

---

### Option 4 (No Code Change — Operator Workaround Only)
- Connecting to a trusted node with `-whitelist=noban@<ip>` (or `-whitebind`) already sets `already_validated_work = true` at `net_processing.cpp:3498-3500`, bypassing `HeadersSyncState` completely for that peer (1-pass, 6.14M headers).
- Useful for personal/infrastructure nodes, but **does not fix fresh IBD for normal public users**.

---

## 5. Recommended Implementation Plan (Option 1 + Option 2b)

### 5.1 Lock-Order Safety Verification (`blackcoin-more-284`)
Verified across all lock sites in `src/net_processing.cpp`:
- `m_headers_presync_mutex` is a **pure leaf lock** (no other mutex is ever acquired while holding it).
- `peer.m_headers_sync_mutex` only ever acquires `m_headers_presync_mutex` inside it — never `cs_main`, `m_peer_mutex`, or `m_connman.GetNodesMutex()`.

Therefore, the lock order:
`cs_main` → `peer.m_headers_sync_mutex` → `m_headers_presync_mutex`  
and  
`cs_main` → `m_connman.GetNodesMutex()` → `m_headers_presync_mutex`  
is **100% cycle-free** (no lock-order inversion possible).

### 5.2 Exact Changes (`blackcoin-more-284/src/net_processing.cpp`)

1. **Add constant near line 76:**
   ```cpp
   /** Maximum number of peers allowed to run INV-triggered low-work header presync concurrently. */
   static constexpr size_t MAX_CONCURRENT_HEADERS_PRESYNC = 2;
   ```
2. **Guard `ConsiderEviction()` (`net_processing.cpp:5833-5885`):**
   - If `WITH_LOCK(peer.m_headers_sync_mutex, return peer.m_headers_sync != nullptr)`: reset `state.m_chain_sync` timeout (or return early) so `m_headers_sync_timeout` governs active presync/redownload instead of the 20-min `CHAIN_SYNC_TIMEOUT`.
   - At line 5872, guard `state.m_chain_sync.m_work_header->pprev ? state.m_chain_sync.m_work_header->pprev : state.m_chain_sync.m_work_header` so `GetLocator(nullptr)` can never be sent when `m_work_header` is Genesis.
3. **Guard `NetMsgType::INV` (`net_processing.cpp:4645-4660`):**
   - Skip `INV`-triggered `GETHEADERS(m_best_header)` completely if `WITH_LOCK(peer->m_headers_sync_mutex, return peer->m_headers_sync != nullptr)`.
   - For `!state.fSyncStarted` peers, additionally require `WITH_LOCK(m_headers_presync_mutex, return m_headers_presync_stats.size()) < MAX_CONCURRENT_HEADERS_PRESYNC` so 64s blocks don't launch presync on all 16 peers at once.
4. **Guard `TipMayBeStale()` & `EvictExtraOutboundPeers()` (`net_processing.cpp:1639-1647`, `5948-5962`):**
   - In `TipMayBeStale()`: return `false` if `WITH_LOCK(m_headers_presync_mutex, return !m_headers_presync_stats.empty())`.
   - In `EvictExtraOutboundPeers()`: skip candidate peers present in `m_headers_presync_stats` (same protection as `state->m_chain_sync.m_protect`).
5. **Optional (`2b`, logging clarity):**
   - In `src/headerssync.cpp:173`, log a clear info-level line (`LogInfo(...)` instead of `LogPrint(BCLog::NET, ...)`) on the `PRESYNC → REDOWNLOAD` transition so `debug.log` explicitly tells operators why height restarts from 0 for pass 2.

### 5.3 Backport Notes for `blackcoin-more-262`
`262` has the exact same 3 bugs (`net_processing.cpp:1469`, `4255`, `5423`, `5480`), with one structural difference: `262` does **not** have `m_headers_presync_stats` / `m_headers_presync_mutex` (introduced in Core v27/v28). To backport Option 1 cleanly to `262`:
- `ConsiderEviction()` and `INV` can check `peer.m_headers_sync_mutex` directly (same as `284`).
- For the concurrent presync count / `TipMayBeStale()` / `EvictExtraOutboundPeers()`, add a lightweight `std::atomic<size_t> m_headers_sync_peers{0}` (or `std::set<NodeId>` under `cs_main`) updated when `peer.m_headers_sync` is created/reset.

### 5.4 Verification Plan
1. **Live IBD test (Mainnet & Testnet, fresh datadir, no `-whitelist`):**
   - Verify at most 2 peers enter `Initial headers sync started` simultaneously (no 16-peer stampede).
   - Verify zero `Potential stale tip detected` or `disconnecting extra outbound peer` messages during `PRESYNC`.
   - Verify zero `non-continuous headers` aborts from 64s `INV` messages.
   - Simulate high-latency / Tor peer (`> 22 min` `PRESYNC`) and verify `ConsiderEviction` does **not** kill the peer before `m_headers_sync_timeout`.
2. **Existing functional tests (`284`):**
   - `test/functional/p2p_headers_sync_with_minchainwork.py`
   - `test/functional/p2p_outbound_eviction.py`
   - `test/functional/p2p_initial_headers_sync.py`

---

## 6. Decisions Needed Before Implementing

1. **Scope of fix:**
   - [ ] **Option 1 only** (fix the 3 restart bugs + 2-peer concurrency cap — safest, minimal diff)
   - [ ] **Option 1 + Option 2a/2b** (also tighten Mainnet `m_max_commitments` and log `PRESYNC → REDOWNLOAD` at `LogInfo`)
   - [ ] **Explore Option 3B** (single-pass checkpointed sync — faster, higher design complexity)
2. **Concurrency cap (`MAX_CONCURRENT_HEADERS_PRESYNC`):** `1` (strictest, minimum bandwidth) or `2` (1 primary + 1 backup if primary is slow)?
3. **Target repos:** `blackcoin-more-284` only, or also backport to `blackcoin-more-262`?
4. **Live log check first?** Optionally inspect `debug.log` with the Section 3 `grep` to confirm no unexpected `incomplete headers message` or `invalid difficulty transition` aborts are happening alongside Bugs 1–3.
