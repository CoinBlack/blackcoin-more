# Two-Way Rebase Audit Report (`v26.2.1` ↔ `v28.4.2` ↔ `bitcoin-core-284`)

**Date:** 2026-12-09 (cross-verified 2026-12-10)  
**Scope:** All 146 post-rebase commits in `blackcoin-more-262` (`6868f13734..HEAD`), pre-rebase Blackcoin customizations across `src/`, and upstream Bitcoin Core v27/v28 changes in `bitcoin-core-284` vs `blackcoin-more-284`.  
**Already Fixed Earlier (Excluded):** SLIP-44 `/10h` restoration in `src/wallet/walletutil.cpp`, `FutureDrift` header move, compact-block high-S fallback, `SCRIPT_VERIFY_DERKEY` removal, `TRUC` zero-fee removal in `PreChecks`, `search-interval` guard, and `combineAlt` in `src/wallet/staking.cpp`.

> [!IMPORTANT]
> **Overall Verdict:** Core PoS/PoW block validation, `CDiskBlockIndex` persistence, `txindex` / `coinstatsindex` / `blockfilterindex`, BIP324 v2 P2P transport, compact block coinstake prefill, `AbandonOrphanedCoinstakes`, and 1P1C `GetMinFee` enforcement are **intact**. However, the audit uncovered **1 CRITICAL** (fixed), **6 HIGH** (2 fixed, 4 open), **11 MEDIUM**, and **7 LOW** real bugs.

---

## CRITICAL — Fix Immediately Before Release

### C1. ✅ FIXED — `[PARTIAL/BUG]` `send` and `sendall` read `request.params[4]` instead of `request.params[1]`, silently dropping ALL options
- **284:** `src/wallet/rpc/spend.cpp:1264` (`send`), `src/wallet/rpc/spend.cpp:1373` (`sendall`), `src/rpc/client.cpp:183-220`
- **262:** Same pre-existing bug at `src/wallet/rpc/spend.cpp:1256` and `src/wallet/rpc/spend.cpp:1355` (also backported & fixed).
- **Impact:** Blackcoin removed `conf_target`, `estimate_mode`, and `fee_rate` from the positional arg list, making `options` parameter index **`1`**. Both RPCs still read `request.params[4]` (always `NullUniValue`), silently discarding `add_to_wallet=false`, `psbt=true`, `inputs`, `change_address`, `subtract_fee_from_outputs`, `send_max`, `minconf`, `maxconf`, `locktime`, etc. Calling `send` or `sendall` with `{"add_to_wallet": false}` or `{"psbt": true}` **silently signs and broadcasts a live on-chain transaction (draining the entire wallet in `sendall`)**.
- **Fix applied:** Read `request.params[1]` in both `send` and `sendall`, updated `src/rpc/client.cpp` index mappings to `1`, removed stale `also_positional`, and cleaned up `RPCExamples`.

---

## HIGH — Fix Before Release

### H1. ✅ FIXED — `[V28-CLASH]` `ATMPArgs` violates `Assume(m_allow_replacement)` on EVERY mempool transaction
- **284:** `src/validation.cpp:512-513` (`SingleAccept`), `src/validation.cpp:562-563` (`SingleInPackageAccept`), `src/validation.cpp:604` (`if (m_allow_sibling_eviction) Assume(m_allow_replacement);`)
- **Impact:** Disabling RBF set `m_allow_replacement = false` while leaving `m_allow_sibling_eviction = true`. Every single `AcceptToMemoryPool()` and `AcceptSubPackage()` call triggers a failed `Assume()`, which **immediately aborts debug/CI builds** (`ABORT_ON_FAILED_ASSUME`).
- **Fix applied:** Set `m_allow_sibling_eviction = false` in `SingleAccept` and `SingleInPackageAccept`.

### H2. ✅ FIXED — `[PARTIAL/BUG]` Default `-staking=true` disables all `BLOCK_RELAY` connections, anchors, and anti-eclipse rotation
- **284:** `src/net.cpp:2618-2628` (commit `5473901c52`)
- **262 / Upstream:** Opens 2 `BLOCK_RELAY` peers, reconnects `anchors.dat`, and rotates extra `BLOCK_RELAY` peers unconditionally.
- **Impact:** Because `-staking` defaults to `true`, every default node skips anchors, the 2 `BLOCK_RELAY` slots, and periodic extra `BLOCK_RELAY` tip-freshness rotation. `BLOCK_RELAY` slots are **additive** to the 16 full-relay slots, so disabling them gives stakers zero tx-relay benefit while stripping three core anti-eclipse defenses.
- **Fix applied:** Reverted `5473901c52` in `src/net.cpp:2618-2627` back to vanilla Bitcoin Core v28.4.

### H4. `[V28-CLASH]` AssumeUTXO (`loadtxoutset`) is fundamentally incompatible with Blackcoin PoS *(mitigated on Mainnet/Testnet today because `m_assumeutxo_data` is empty)*
- **284:** `src/validation.cpp:5924-6446`, `src/kernel/coinstats.cpp:51-60`, `src/init.cpp:1710-1712`, `src/kernel/chainparams.cpp:200-202, 309-311, 409-411, 635-656`.
- **Impact:**
  1. `SnapshotMetadata` has no `nStakeModifier`, so `snapshot_start_block->nStakeModifier == 0`, causing the very first PoS block after snapshot to fail `CheckStakeKernelHash()` and poison the chain.
  2. `TxOutSer()` omits `coin.nTime`, so an untrusted snapshot could tamper with `coin.nTime` while passing `hash_serialized` verification.
  3. `src/init.cpp:1710-1712` dropped `!BackgroundSyncInProgress()`, advertising `NODE_NETWORK` during snapshot sync.
  4. `CTestNet4Params` has a bogus `{ {} }` entry and `CRegTestParams` still has Bitcoin Core's upstream snapshot hashes.
- **Fix:** Clear bogus `m_assumeutxo_data` entries and disable/reject `loadtxoutset` cleanly for PoS chains until `nStakeModifier` + `coin.nTime` are supported.

### H5. `[V28-CLASH]` Unimplemented `CTestNet4Params` exposed via `-testnet4` with 7 uninitialized `Consensus::Params` fields (C++ UB)
- **284:** `src/kernel/chainparams.cpp:328-420`, `src/consensus/params.h:119-131`, `src/init.cpp:935-937`, `src/chainparamsseeds.h:65-90`.
- **Impact:** `-testnet` logs a deprecation warning telling users to switch to `-testnet4`, but `CTestNet4Params` leaves 7 primitive `Consensus::Params` fields uninitialized (C++ UB), `posLimit`/`posLimitV2 == 0`, uses Bitcoin's Testnet4 genesis & `powLimit`, Qtum's `"qtb"` HRP, bogus height-0 checkpoint, and Testnet3 port `25714` in `chainparams_seed_testnet4`.
- **Fix:** Either remove/disable `-testnet4` and the deprecation warning in `src/init.cpp:935-937`, or properly initialize all Blackcoin Testnet4 parameters.

### H6. `[PARTIAL/BUG]` `getblocktemplate` evaluates `fPreSegWit` on `nullptr` `pindexPrev` and emits `txid` instead of `wtxid`
- **284:** `src/rpc/mining.cpp:665, 727-737, 784, 797-800` (also in `262`).
- **Impact:** On the first call after startup, `pindexPrev` is `nullptr`, so `fPreSegWit` evaluates to `true` and crashes on `CHECK_NONFATAL(nTxSigOps % WITNESS_SCALE_FACTOR == 0)` whenever the mempool holds a SegWit tx. Line `784` also outputs `txid` instead of `GetWitnessHash()` (`wtxid`) in `"hash"`, and line `665` uses `>` instead of `>=` against `nLastPOWBlock`.

### H7. `[PARTIAL/BUG]` Broken parameter indices & CLI conversions in `sendmany`, `sendtoaddress`, `decoderawtransaction`, `converttopsbt`, and ignored `fee_rate` in `FundTransaction`
- **284:** `src/wallet/rpc/spend.cpp:472-546, 553-634, 728-825`, `src/rpc/client.cpp:43-46, 80-84, 114-120, 174`.
- **Impact:**
  - `sendmany` reads `verbose` from `params[9]` instead of `params[6]` and ignores `params[5]` (`fee_rate`).
  - `src/rpc/client.cpp` is missing `avoid_reuse` for `sendtoaddress`, has wrong indices for `sendmany`/`sendtoaddress`, and dropped `iswitness` for `decoderawtransaction` and `converttopsbt` (breaking `blackmore-cli`).
  - `FundTransaction` (`fundrawtransaction`, `send`, `walletcreatefundedpsbt`) silently ignores `options["fee_rate"]` (only `feeRate` works) and dropped `minconf`/`maxconf` from `RPCTypeCheckObj` before calling `.getInt<int>()`.

---

## MEDIUM — Important Hardening & Correctness Fixes

| # | Tag | Summary | Key Locations (`284`) |
|---|---|---|---|
| **M1** | `[PARTIAL/BUG]` | **`DelAddressBook(dest, /*force=*/true)` always fails on `IsMine` SignKeys:** `PoSMiner()` tries to delete non-`PKHash` SignKeys, but `DelAddressBookWithDB` unconditionally rejects `IsMine(address)`, leaking keypool addresses on every restart. | `src/wallet/wallet.cpp:2573-2589`, `src/node/miner.cpp:750-753` |
| **M2** | `[V28-CLASH]` | **`PoSMiner()` drops `-blockmaxweight`, `-blockmintxfee`, `-printpriority`:** v28 removed the 2-arg `BlockAssembler` ctor; `PoSMiner()` passes default `Options` without calling `ApplyArgsManOptions(gArgs, options)`. | `src/node/miner.cpp:830-831`, `src/node/miner.cpp:125-141` |
| **M3** | `[PARTIAL/BUG]` | **NULL deref in `CheckSyncCheckpoint()` / `AutoSelectSyncCheckpoint()` when `chain.Tip() == nullptr`:** Crashes (SIGSEGV) on `-loadblock=` on a fresh datadir before genesis tip activation. | `src/validation.cpp:4318`, `src/node/blockstorage.cpp:455-475` |
| **M4** | `[V28-CLASH]` | **Asymmetric TRUC (v3) enforcement:** `SingleTRUCChecks` is commented out while `PackageTRUCChecks` still runs, hitting `Assume(vsize <= TRUC_MAX_VSIZE)` on large v3 txs in packages on testnet/regtest. | `src/validation.cpp:1058-1096`, `src/validation.cpp:1605-1610`, `src/policy/truc_policy.cpp:70-74` |
| **M5** | `[V28-CLASH]` | **Incomplete P2A removal:** `src/key_io.cpp` still decodes P2A addresses (`blk1pfeessrawgf`) into `PayToAnchor`, which `Solver()` treats as `WITNESS_UNKNOWN` (non-standard, and unspendable under Protocol V3.2 — burns funds if mined). | `src/key_io.cpp:194-196`, `src/addresstype.h:120-126` |
| **M6** | `[V28-CLASH]` | **Unguarded signed `CAmount` additions (`MAX_MONEY == INT64_MAX`) in mempool/package fee sums:** `ApplyDelta`, `AcceptMultipleTransactions`, `CTxMemPool`, `CCoinsViewCache::GetValueIn`, and `CFeeRate` can overflow `int64_t` (e.g., via `prioritisetransaction`). | `src/txmempool.cpp:921`, `src/validation.cpp:1623-1624`, `src/coins.cpp:311`, `src/policy/feerate.cpp:17` |
| **M7** | `[V28-CLASH]` / `[DROPPED]` | **`MaybeSendFeefilter` dropped `TX_FEE_PER_KB` floor (`262` commit `2dbc854708`) + mempool-full 1P1C churn:** Setting `-minrelaytxfee < 0.001 BLK/kB` causes peers to relay sub-min-fee txs and get instantly banned (`TX_CONSENSUS`). Under `-maxmempool`, commented-out `CTxMemPool::GetMinFee()` prevents dynamic feefilter throttling. | `src/net_processing.cpp:6150`, `src/node/mempool_args.cpp:61-68`, `src/txmempool.cpp:1103-1189` |
| **M8** | `[PARTIAL/BUG]` | **`ProcessNetBlock` violates BIP 152 no-ban semantics & double-counts blocks in `CNodeHeaders` spam filter:** Unconditionally passes `via_compact_block=false` and re-runs `ProcessNetBlockHeaders` on already-indexed headers (2x–3x spam count behind shared NAT/Tor). | `src/net_processing.cpp:1899-1942` |
| **M9** | `[PARTIAL/BUG]` / `[DROPPED]` | **`MIN_BLOCKS_TO_KEEP` (`288` ≈ 5h) vs `NODE_NETWORK_LIMITED_MIN_BLOCKS` (`2700` = 2d) & dropped `NODE_NETWORK_LIMITED` flag (`661d4eccce`):** Unrequested blocks >288 ahead of tip are rejected (smaller than 500-block max reorg); BIP159 peers filtering on `NODE_NETWORK_LIMITED` skip `284` nodes; `peerman_tests.cpp` still hardcodes `144` and `GetHash()`. | `src/validation.h:83`, `src/init.cpp:855`, `src/test/peerman_tests.cpp:17-25` |
| **M10** | `[DROPPED]` | **`headerssync.cpp` Blackcoin tuning (`cf426a099c`) overwritten by upstream v28:** `HEADER_COMMITMENT_PERIOD` (`568 → 615`) and `REDOWNLOAD_BUFFER_SIZE` (`10071 → 14621`) reverted to Bitcoin values (+45% RAM per syncing peer). | `src/headerssync.cpp:16-20` |
| **M11** | `[PARTIAL/BUG]` | **RPC & Qt PoS bugs:** `getblockstats` corrupts UTXO deltas/`ins`/`avgfee`/`avgtxsize` on every PoS block; `submitheader` lacks `SER_POSMARKER`; `P2SH_SEGWIT` phase-out (`675fa22776`) missed `getrawchangeaddress`, `createwalletdescriptor`, `change_type`; `SendCoinsDialog::setModel` dropped external-signer / watch-only button logic; `OverviewPage` omits `watch_only_stake` from `labelWatchTotal`; `BitcoinGUI::updateStakingIcon` can overflow 32-bit `unsigned`. | `src/rpc/blockchain.cpp:1857-1969`, `src/rpc/mining.cpp:1029-1043`, `src/qt/sendcoinsdialog.cpp:126-140`, `src/qt/overviewpage.cpp:215-216`, `src/qt/bitcoingui.cpp:1597` |

---

## LOW — Cleanup & Polish

1. **`[DROPPED]` Qt splash screen alignment (`197b19f426`):** Reverted in `src/qt/splashscreen.cpp:90-106`.
2. **`[DROPPED]` `LOCK(cs_LastBlockFile)` in `FlushBlockFile()`:** Dropped in `src/node/blockstorage.cpp:582-586` (currently safe because both callers hold the lock, but lacks thread-safety annotation).
3. **`[DROPPED]` `bitcoind` string in `src/txdb.cpp:103` (`ae355967b9`):** Reverted from `blackmored` to `bitcoind` (plus residual `"1BTC/kvB"` in `src/rpc/util.cpp`, `src/rpc/mempool.cpp`, and `"bitcoind"` in `src/rpc/blockchain.cpp:2739`).
4. **`[V28-CLASH]` Onion port CLI help mismatch:** `src/init.cpp:528` and `src/init.cpp:561` advertise `+ 1` (`15715`, colliding with RPC port) while runtime `src/init.cpp:1854` binds `+ 3` (`15717`).
5. **`[V28-CLASH]` Latent `enforce_BIP94` NULL deref:** `src/pow.cpp:78-85` would SIGSEGV at heights `2..DifficultyAdjustmentInterval()-1` if `enforce_BIP94` is ever enabled.
6. **`[V28-CLASH]` Unsigned `mtx.version >= 2` in `SignTransaction()`:** `src/script/sign.cpp:823` should cast `static_cast<int32_t>(mtx.version) >= 2` to match `src/primitives/transaction.h`.
7. **`[PARTIAL/BUG]` Minor wallet/mempool/RPC issues:**
   - Missing `warnings.push_back(...)` for high `-paytxfee` in `src/wallet/wallet.cpp:3242-3244`.
   - Unsigned underflow on negative `-donatetodevfund` clamps to `95%` instead of `0%` in `src/wallet/wallet.cpp:3295-3301`.
   - Uncaught `std::stoi` on malformed `-txversion` in `src/rpc/rawtransaction_util.cpp:146`.
   - `CTxMemPool::check()` omits `nBlockTime` in `Consensus::CheckTxInputs()` at `src/txmempool.cpp:745`.
   - `RPCResult` schema mismatches in `getmempoolentry`, `decoderawtransaction`, `getdifficulty`, `getblock`/`getblockheader`, and `getstakinginfo`.

---

## Verified Clean (Major Areas Confirmed Intact)
- **Block & PoS validation:** All Protocol V3.2 rules, `bad-blk-inflation`, `bad-tx-time`, `coin.nTime` normalization, `CheckProofOfStake`, `CDiskBlockIndex` (`nFlags`, `nStakeModifier`), XOR blocksdir (`-blocksxor`), and `VerifyDB` levels 0–4 match `v26.2.1`.
- **Indexes:** `txindex` (actually improved over `262`'s `de3e0738f5`), `blockfilterindex`, and `coinstatsindex` are clean.
- **P2P & Compact Blocks:** BIP324 v2 transport, `ProcessCompactBlockTxns`, `WTXID_RELAY_VERSION = 70016`, `MIN_PEER_PROTO_VERSION = 70016`, compact block coinstake prefill, `CompressedHeader::nFlags`, and DNS seeds all verified intact.
- **Wallet & Staking:** `AbandonOrphanedCoinstakes` in `DisconnectBlock`, `SignTransaction` return check, masked PoS block time + 12,000 weight reserve, `GetMinFee()` coin selection/change guards, and P2PK/P2PKH/P2WPKH/P2TR staking paths verified intact.
- **1P1C / Package Relay:** Every tx in a package runs `PreChecks()`, enforcing `GetMinFee(tx, nFeeRuleTime)` (`TX_CONSENSUS`) and `nTime` rules — no fee or PoS bypass via packages.
