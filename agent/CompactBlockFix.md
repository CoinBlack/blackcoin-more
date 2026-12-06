# BIP152 Compact Block Prefill Fix for PoS

## Problem

BIP152 compact block relay (`blockencodings.cpp`) prefills only `vtx[0]` — the coinbase for PoW blocks, or the empty marker for PoS blocks. The coinstake at `vtx[1]` is assigned a short ID, like any regular transaction.

The coinstake is **never in any peer's mempool** — it is freshly created by the staker in `CreateCoinStake` and submitted directly via `ProcessBlockFound`. This means the short ID always misses during `PartiallyDownloadedBlock::InitData`, forcing a `getblocktxn` → `blocktxn` round-trip for every PoS compact block.

Before the fix, compact blocks gave **zero round-trip benefit** for minimal PoS blocks (marker + coinstake only, no regular txs). The sequence was:

```
cmpctblock received → coinstake short ID misses → send getblocktxn (34 bytes)
→ receive blocktxn (316 bytes) → FillBlock reconstructs → block connects
```

Log evidence (before fix):
```
Successfully reconstructed block ... with 1 txn prefilled, 0 txn from mempool, 1 txn requested
```

## Fix

**File:** `src/blockencodings.cpp:20-43`

The constructor `CBlockHeaderAndShortTxIDs` now checks `block.IsProofOfStake()`. For PoS blocks, it prefills both `vtx[0]` (marker) and `vtx[1]` (coinstake), matching how Bitcoin Core always prefills the coinbase for PoW. PoW blocks are unchanged.

```cpp
if (block.IsProofOfStake()) {
    prefilledtxn = {{0, block.vtx[0]}, {0, block.vtx[1]}};
    shorttxids.resize(block.vtx.size() - 2);
    for (size_t i = 2; i < block.vtx.size(); i++) {
        shorttxids[i - 2] = GetShortID(block.vtx[i]->GetWitnessHash());
    }
} else {
    prefilledtxn = {{0, block.vtx[0]}};
    shorttxids.resize(block.vtx.size() - 1);
    for (size_t i = 1; i < block.vtx.size(); i++) {
        shorttxids[i - 1] = GetShortID(block.vtx[i]->GetWitnessHash());
    }
}
```

### Differential index encoding

The `PrefilledTransaction.index` field uses **differential encoding** (BIP152 spec): each entry's index is the number of shorttxid slots since the last prefilled entry. Since the marker (block index 0) and coinstake (block index 1) are adjacent with zero shorttxids between them, the second entry carries `index=0`, not `index=1`.

In `InitData`, `lastprefilledindex` starts at -1:
- Entry 0: `lastprefilledindex = -1 + 0 + 1 = 0` → `txn_available[0]` = marker
- Entry 1: `lastprefilledindex = 0 + 0 + 1 = 1` → `txn_available[1]` = coinstake

Shorttxids then map to positions 2, 3, 4, ... via `index_offset` that skips filled slots.

### Verification (after fix)

Log evidence:
```
Successfully reconstructed block ... with 2 txn prefilled, 0 txn from mempool, 0 txn requested
```

Zero round-trips. The `cmpctblock` (599 bytes) arrives, reconstructs immediately, block connects in <1ms. No `getblocktxn`/`blocktxn` exchange needed.

## Network Impact

### Orphan reduction

Before the fix, every PoS compact block needed a round-trip (50-500ms per hop) during which the receiving node was still on the old tip and could find a competing block. Eliminating the round-trip on every hop reduces total propagation latency, directly shrinking the window where competing blocks emerge.

For minimal PoS blocks (the majority — most blocks have 0 regular txs), compact blocks previously gave **zero benefit** over regular `inv → getdata → block` relay (same round-trip count). Now they are single-message, same as PoW coinbase blocks.

### BIP152 peer limits (context)

- **High-bandwidth (to):** max 3 outbound peers receive unsolicited `cmpctblock` announcements (`lNodesAnnouncingHeaderAndIDs` capped at 3, `net_processing.cpp:1615`). Comment: "As per BIP152, we only get 3 of our peers to announce blocks using compact encodings."
- **High-bandwidth (from):** any number of inbound peers can request HB mode from us; no cap.
- **In-flight per block:** max 3 (`MAX_CMPCTBLOCKS_INFLIGHT_PER_BLOCK`, `net_processing.h:36`).
- **Outbound full-relay limit:** 16 (`MAX_OUTBOUND_FULL_RELAY_CONNECTIONS`, `net.h:67` — raised by Blackcoin from Bitcoin Core's default of 8).
- The code protects against evicting the last outbound HB peer in favor of an inbound one (`net_processing.cpp:1601-1611`).

With 3 HB peers per node, a block reaches N nodes in ~log₃(N) hops. For ~1000 staking nodes, ~7 hops. Each hop now saves one round-trip for PoS blocks.

### `NewPoWValidBlock` is PoW-only; PoS relays via `UpdatedBlockTip` / `SendMessages`

`NewPoWValidBlock` in `validation.cpp:4736` is explicitly gated on `block.IsProofOfWork()` (commit `769e46230d`):
```cpp
if (block.IsProofOfWork() && !IsInitialBlockDownload() && ActiveTip() == pindex->pprev && m_options.signals) {
    m_options.signals->NewPoWValidBlock(pindex, pblock);
}
```
PoS blocks are not kernel-verified until `CheckProofOfStake()` runs in `ConnectBlock()`, so they are intentionally not fast-relayed before full validation. Once connected, PoS blocks are announced via `UpdatedBlockTip()` → `SendMessages()` (`net_processing.cpp:6389` for HB peers) and served on `getdata(MSG_CMPCT_BLOCK)` (`net_processing.cpp:2850` for LB peers), both of which construct compact blocks with the 2-tx PoS prefill.

### Wire compatibility

`prefilledtxn` is a generic vector on the wire. `BlockTxCount()` is unchanged (`shorttxids.size() + prefilledtxn.size()`). Older nodes (including `26.2`) receiving a compact block with 2 prefilled entries reconstruct it cleanly via `InitData` — they just only prefill 1 tx when sending. No fork risk.

### Construction paths covered

All three compact block construction paths use the same `CBlockHeaderAndShortTxIDs` constructor:
1. `net_processing.cpp:2464` — `NewPoWValidBlock` fast announcement (PoW blocks on testnet/regtest only; mainnet is 100% PoS after height 10,000)
2. `net_processing.cpp:2850` — `getdata` response with `MSG_CMPCT_BLOCK` (low-bandwidth PoW & PoS)
3. `net_processing.cpp:6389` — `SendMessages` compact-block announcement (high-bandwidth PoW & PoS after `ConnectBlock`)

## Follow-up Audit & Edge Cases (Zero Consensus Impact)

A full audit of BIP152 compact block handling across `blockencodings.*`, `primitives/block.h`, `primitives/transaction.*`, `node/blockstorage.cpp`, `net_processing.cpp`, `validation.cpp`, and `pos.cpp` (in both `v28.4.2` and `v26.2.2`) confirmed that **all core Blackcoin block and transaction types are safe** and **none of the follow-up items below touch consensus rules or wire formats**.

### Verified Safe
- **Empty 2-tx PoS blocks (`vtx[0]` + `vtx[1]`):** Differential indexes `{0, vtx[0]}, {0, vtx[1]}` decode cleanly to slots `0` and `1`; `shorttxids` and `req.indexes` are empty → 0-RTT reconstruction.
- **PoS blocks with user transactions (`vtx[2..]`):** `InitData()` skips prefilled slots `0` and `1` via `index_offset` and maps `shorttxids` to indices `2..N-1`.
- **Legacy v1 txs (`nTime`) & v2 txs (no `nTime`, Protocol V3.2):** `PrefilledTransaction` (`blockencodings.h:81`) and `BlockTransactions` (`blockencodings.h:70`) both serialize with `TX_WITH_WITNESS`; `SerializeTransaction`/`ComputeWitnessHash()` consistently include `nTime` iff `static_cast<int32_t>(version) < 2`.
- **SegWit / Taproot coinstakes & user txs:** Coinbase witness commitment + 32-byte witness reserved value (`vtx[0]`) and coinstake witness stack (`vtx[1]`) are preserved via `TX_WITH_WITNESS`; `CheckBlockSignature()` handles both P2PK and `OP_RETURN <pubkey>` carriers.
- **`header.nFlags` & SipHash short-ID key:** Wire streams use `SER_NETWORK | SER_POSMARKER` (`netmessagemaker.h:18`, `net_processing.cpp:4036`); `ReadBlockFromDisk()` restores `BLOCK_PROOF_OF_STAKE` (`node/blockstorage.cpp:882-883`); `FillShortTxIDSelector()` hashes the 80-byte header without `SER_POSMARKER` + `nonce` identically in `28.4.2` and `26.2.2`.
- **`v26.2.2` wire interoperability:** Identical `CBlockHeaderAndShortTxIDs` wire layout and `CMPCTBLOCKS_VERSION = 2`. `26.2.2` reconstructs `28.4.2` PoS compact blocks in 0 RTT; `28.4.2` reconstructs `26.2.2` PoS compact blocks with 1 `getblocktxn` round-trip for `vtx[1]`.
- **PoW blocks (testnet/regtest; no live PoW on mainnet after height 10,000):** `block.IsProofOfStake()` is `false` → 1 prefilled tx (`vtx[0]`), empty `vchBlockSig` (`size() == 0`), `NewPoWValidBlock` active; unaffected by the `vchBlockSig` size cap and fallback.

### Standard BIP152 Prefill Tradeoff (By Design)
- **Duplicate HB announcements:** Just like PoW compact blocks always prefill the coinbase (`vtx[0]`) — which is why BIP152 caps high-bandwidth peers at 3 — PoS compact blocks now prefill the coinstake (`vtx[1]`). When a node already has a block (`BLOCK_HAVE_DATA`) and receives a redundant HB `cmpctblock` from another peer milliseconds later (`net_processing.cpp:5132`), the discarded duplicate carries `vtx[1]` (~250–400 B for a standard coinstake, or a few KB for a multi-input/split coinstake), mirroring Bitcoin Core's PoW coinbase prefill tradeoff.

### Follow-up Items (Prioritized, Non-Consensus)

#### Priority 1 — Fix `partially_downloaded_block` fuzz harness *(Fixed in `28.4.2`; directly caused by PoS prefill fix)*
- **File:** `src/test/fuzz/partially_downloaded_block.cpp:64-102`
- **Issue:** The harness only inserts index `0` into `available` (`available.insert(0);`) and asserts `!pdb.IsTxAvailable(i) || available.count(i) > 0` at line 101. When the fuzzer generates a block with `block->IsProofOfStake() == true` and skips adding `vtx[1]` to mempool/`extra_txn`, `pdb.IsTxAvailable(1)` is `true` while `available.count(1) == 0`, triggering an assertion abort.
- **Fix:**
  ```cpp
  available.insert(0);
  if (block->IsProofOfStake()) {
      available.insert(1);
  }
  ```

#### Priority 2 — Handle `vchBlockSig` malleation fallback in `FillBlock` *(Fixed in `28.4.2` & `26.2.2`)*
- **Files:** `src/blockencodings.cpp:68-70, 233-235` (`26.2.2`: `src/blockencodings.cpp:56-58, 218-220`)
- **Issue:** Unlike Bitcoin PoW (where everything non-witness is committed to by `hashMerkleRoot`) and Qtum (where `vchBlockSigDlgt` is hashed into `CBlockHeader::GetHash()`), Peercoin/Blackcoin keeps `vchBlockSig` outside the 80-byte header and merkle root. If a peer sends a valid PoS block via `CMPCTBLOCK` with a wrong-key **canonical low-S DER** `vchBlockSig`:
  - `CheckBlockSignature()` fails with `BLOCK_CONSENSUS` (`"bad-blk-signature"`), so `FillBlock()` returns `READ_STATUS_CHECKBLOCK_FAILED` instead of `READ_STATUS_FAILED`.
  - `ProcessCompactBlockTxns()` clears `mapBlocksInFlight` (no immediate `GETDATA(MSG_BLOCK)` fallback), passes `via_compact_block = true`, and `MaybePunishNodeForBlock()` skips punishment on `BLOCK_CONSENSUS` for compact blocks. (`pindex` is not poisoned because `ProcessNewBlock` runs `CheckBlock` before `AcceptBlock`, and non-canonical DER sigs are already punished in `ProcessNetBlock`.)
- **Fix (pure P2P, no `validation.cpp` changes):** In `PartiallyDownloadedBlock::FillBlock()` (`src/blockencodings.cpp:233-235`):
  ```cpp
  if (state.GetResult() == BlockValidationResult::BLOCK_MUTATED ||
      state.GetRejectReason() == "bad-blk-signature")
      return READ_STATUS_FAILED; // Possible Short ID collision or mutated vchBlockSig
  ```
  - Triggers immediate `GETDATA(MSG_BLOCK)` fallback on `first_in_flight` without altering `CheckBlock()` or risking `ConnectBlock()`'s `BLOCK_MUTATED` `FatalError` path.
  - **Implemented hardening:** `InitData()` (`src/blockencodings.cpp:68-70`) rejects `cmpctblock.vchBlockSig.size() > 73` with `READ_STATUS_INVALID` (matching `IsValidSignatureEncoding()`'s 73-byte cap; previously bounded only by the 4 MB message limit).
  - **PoW safety (testnet/regtest):** Valid PoW blocks have `vchBlockSig.empty()` (`size() == 0`), so both checks are transparent to valid PoW blocks and also protect them against a peer attaching a bogus `vchBlockSig`.

#### Priority 3 — Restore recent-block caches for PoS blocks in `BlockConnected()` *(Fixed in `28.4.2` & `26.2.2`; preserves `769e46230d` / `dea4b49fed`)*
- **Files:** `src/blockencodings.cpp:35-42`, `src/net_processing.cpp:621-622, 2407-2463` (`26.2.2`: `src/blockencodings.cpp:26`, `src/net_processing.cpp:597-598, 2221-2239`)
- **Issue:** Commits `769e46230d` (`28.4`) and `dea4b49fed` (`26.2`) rightly gated `NewPoWValidBlock()` in `AcceptBlock()` on `block.IsProofOfWork()` so 0-BLK forged PoS blocks cannot be fast-relayed before `CheckProofOfStake()`. Because `NewPoWValidBlock()` was the only place that populated `m_most_recent_block_hash`, `m_most_recent_block`, `m_most_recent_compact_block`, and `m_most_recent_block_txs`, all four caches were permanently empty for PoS blocks:
  - `SendMessages()` (`net_processing.cpp:6399-6412`) missed the cache and called `ReadBlockFromDisk()` + rebuilt `CBlockHeaderAndShortTxIDs` **under `cs_main`** separately for every HB peer.
  - `ProcessGetBlockData()`, `GETBLOCKTXN`, and `FindTxForGetData()` also always missed (in `26.2.2`, every PoS `CMPCTBLOCK` peer also sent `GETBLOCKTXN` for `vtx[1]`, causing two disk reads per peer).
- **Implemented fix (preserves `769e46230d` / `dea4b49fed` security fix 100%):**
  1. Left `AcceptBlock()` and `NewPoWValidBlock()` untouched — unvalidated PoS blocks are still never fast-relayed or cached.
  2. `CBlockHeaderAndShortTxIDs` constructor always sets `BLOCK_PROOF_OF_STAKE` on `header.nFlags` for PoS blocks.
  3. `PeerManagerImpl::BlockConnected()` (annotated `EXCLUSIVE_LOCKS_REQUIRED(..., !m_most_recent_block_mutex)`) builds `pcmpctblock` and `most_recent_block_txs` outside any lock when `pblock->IsProofOfStake() && !m_chainman.IsInitialBlockDownload()` (after `CheckProofOfStake()` has passed and `m_tx_download_mutex` / `cs_main` are released) and updates all four caches under `LOCK(m_most_recent_block_mutex)`. Because `ActivateBestChain()` enqueues `BlockConnected()` before `UpdatedBlockTip()` on the single-threaded `ValidationSignals` queue, the cache is warm when `SendMessages()` wakes up.

#### Priority 4 — Skip mempool lock & map allocation on empty 2-tx PoS blocks *(Deferred — micro-optimization; `28.4.2` & `26.2.2`)*
- **File:** `src/blockencodings.cpp:101-186` (`26.2.2`: `src/blockencodings.cpp:88-170`)
- **Issue:** On ~95%+ of PoS blocks (`vtx.size() == 2`), `cmpctblock.shorttxids` is empty, yet `InitData()` still allocates `shorttxids` (`unordered_map`) and `have_txn` (`vector<bool>`), acquires `LOCK(pool->cs)`, and runs one iteration over `pool->txns_randomized` and `extra_txn` (scanning `nullptr` slots + 1 SipHash) before `if (mempool_count == shorttxids.size()) break;` exits at the bottom of each loop.
- **Planned fix:** Wrap lines `101–186` in `if (!cmpctblock.shorttxids.empty()) { ... }` (nothing after line 186 references `shorttxids` or `have_txn`; `mempool_count`/`extra_count` are already `0`).

#### Priority 5 — Add PoS unit tests in `blockencodings_tests.cpp` *(Deferred — test coverage; `28.4.2`, optional `26.2.2`)*
- **File:** `src/test/blockencodings_tests.cpp`
- **Issue:** All 8 existing tests use synthetic PoW blocks serialized with `SER_NETWORK` (no `SER_POSMARKER`), leaving PoS 2-tx prefill, `header.nFlags`, real `vchBlockSig`, Priority 2's fallback/size cap, v1/v2/SegWit user txs, and `26.2.2` interop untested. *(Also noted: existing `BuildBlockTestCase()` checks `block.GetHash()` instead of `block.GetPoWHash()` on regtest.)*
- **Planned tests (passing real `CheckBlock()` on `RegTestingSetup`, `nVersion = 7`, 16s-aligned `nTime = 1700000000`, real `CKey` ECDSA signing, `SER_NETWORK | SER_POSMARKER`):**
  1. `PoSEmptyBlockRoundTripTest` — 2-tx PoS block (both P2PK and `OP_RETURN` carrier), verifying `nFlags` restoration, `vchBlockSig`, and 0-RTT `FillBlock(..., {}) == READ_STATUS_OK`.
  2. `PoSBlockWithUserTxsRoundTripTest` — PoS block with v1 (`nTime`), v2, and SegWit user txs matched via mempool `GetWitnessHash()`.
  3. `PoSMutatedBlockSigTest` — wrong-key canonical DER `vchBlockSig` → `READ_STATUS_FAILED` (`FillBlock`), and 74-byte `vchBlockSig` → `READ_STATUS_INVALID` (`InitData`).
  4. `PoSLegacyOnePrefillInteropTest` — 1-prefill (`26.2.2`-style) PoS `CMPCTBLOCK` requesting `vtx[1]` via `vtx_missing`.

### Branch & Reference Matrix

| Item | `v26.2.2` | `v28.4.2` |
|---|---|---|
| PoS coinstake (`vtx[1]`) prefill | Not yet backported | Implemented |
| Priority 1 — Fuzz harness `available.insert(1)` | N/A (until prefill backported) | Fixed |
| Priority 2 — `bad-blk-signature` fallback + 73-byte `vchBlockSig` cap | Fixed | Fixed |
| Priority 3 — Populate `m_most_recent_*` in `BlockConnected()` | Fixed | Fixed |
| Priority 4 — `if (!cmpctblock.shorttxids.empty())` in `InitData()` | Deferred (hit when receiving from `28.x`) | Deferred |
| Priority 5 — PoS unit tests in `blockencodings_tests.cpp` | Deferred | Deferred |

## Relevant Files

- `src/blockencodings.cpp:20-44` — constructor prefill logic & `BLOCK_PROOF_OF_STAKE` `nFlags` guard
- `src/blockencodings.cpp:64-191` — `InitData` (receiver-side reconstruction, 73-byte `vchBlockSig` cap, handles 2 prefilled correctly)
- `src/blockencodings.cpp:201-248` — `FillBlock` (block reconstruction & `bad-blk-signature` fallback handling)
- `src/blockencodings.h:75-82` — `PrefilledTransaction` struct with differential `index`
- `src/validation.cpp:4734-4738` — `NewPoWValidBlock` gated on `block.IsProofOfWork()` (`769e46230d`)
- `src/net_processing.cpp:2407-2463` — `BlockConnected` (post-`CheckProofOfStake` PoS tip cache population)
- `src/net_processing.cpp:2483-2532` — `NewPoWValidBlock` fast announcement & PoW tip cache population
- `src/net_processing.cpp:1581-1635` — HB peer selection (max 3, LRU eviction)
- `src/net_processing.h:36` — `MAX_CMPCTBLOCKS_INFLIGHT_PER_BLOCK = 3`
- `src/net.h:67` — `MAX_OUTBOUND_FULL_RELAY_CONNECTIONS = 16`
- `src/primitives/block.h:132-135` — `IsProofOfStake()` (checks `vtx.size() > 1 && vtx[1]->IsCoinStake()`)
- `src/test/fuzz/partially_downloaded_block.cpp:64-105` — fuzz harness (updated with `available.insert(1)` for PoS)
- `src/test/blockencodings_tests.cpp` — unit tests (currently PoW-only; PoS tests deferred to Priority 5)
