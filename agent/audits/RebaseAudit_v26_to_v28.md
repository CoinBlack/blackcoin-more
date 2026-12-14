# Two-Way Rebase Audit Report (`v26.2.1` ↔ `v28.4.2` ↔ `bitcoin-core-284`)

**Date:** 2026-12-09 *(cross-verified 2026-12-10, updated 2026-12-14)*  
**Scope:** All 146 post-rebase commits in `blackcoin-more-262` (`6868f13734..HEAD`), pre-rebase Blackcoin customizations across `src/`, and upstream Bitcoin Core v27/v28 changes in `bitcoin-core-284` vs `blackcoin-more-284`.  
**Already Fixed Earlier (Excluded):** SLIP-44 `/10h` restoration in `src/wallet/walletutil.cpp`, `FutureDrift` header move, compact-block high-S fallback, `SCRIPT_VERIFY_DERKEY` removal, `TRUC` zero-fee removal in `PreChecks`, `search-interval` guard, and `combineAlt` in `src/wallet/staking.cpp`.

> [!IMPORTANT]
> **Overall Verdict:** Core PoS/PoW block validation, `CDiskBlockIndex` persistence, `txindex` / `coinstatsindex` / `blockfilterindex`, BIP324 v2 P2P transport, compact block coinstake prefill, `AbandonOrphanedCoinstakes`, and 1P1C `GetMinFee` enforcement are **intact**. All **1 CRITICAL**, **4 HIGH**, **12 MEDIUM**, and **6/7 LOW** items plus **`7a`–`7d`** and 2/5 of **`7e`** are now **fixed**; only **3 cosmetic `7e` `RPCResult` help-schema entries** remain open.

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

### H6. ✅ FIXED — `[PARTIAL/BUG]` `getblocktemplate` (Testnet/Regtest PoW) evaluates `fPreSegWit` on `nullptr` `pindexPrev` and emits `txid` instead of `wtxid`
- **284:** `src/rpc/mining.cpp:665, 761-767, 784` (Testnet/Regtest PoW only; Mainnet is past `nLastPOWBlock = 10000`; also present in `262`).
- **Fix applied:** Evaluated `fPreSegWit` and the `"segwit"` rule check after `pindexPrev` is initialized (`CHECK_NONFATAL(pindexPrev)`), emitted `tx.GetWitnessHash().GetHex()` in `"hash"`, and changed `>` → `>=` for `nLastPOWBlock`.

### H7. ✅ FIXED — `[PARTIAL/BUG]` Broken parameter indices & CLI conversions in `sendmany`, `sendtoaddress`, `decoderawtransaction`, `converttopsbt`, and missing `minconf`/`maxconf` type-check in `FundTransaction`
- **284 & 262:** `src/wallet/rpc/spend.cpp`, `src/rpc/client.cpp` (fixed in both `v28.4.2` and `v26.2.x`).
- **Fix applied:** Removed dead `fee_rate` param from `sendmany` (and `sendtoaddress` in `262`), removed `avoid_reuse` from `sendtoaddress`, and read `verbose` from `request.params[5]` in both `sendtoaddress` and `sendmany`; aligned `sendtoaddress` (`verbose=5`) and `sendmany` (`verbose=5`) and restored `iswitness` for `decoderawtransaction` (`1`) and `converttopsbt` (`2`) in `src/rpc/client.cpp`; restored `minconf`/`maxconf` to `FundTransaction()` `RPCTypeCheckObj`.

---

## MEDIUM — Important Hardening & Correctness Fixes

| # | Tag | Summary | Key Locations (`284`) |
|---|---|---|---|
| **M1** | ✅ FIXED — `[PARTIAL/BUG]` | **Non-`PKHash` `SignKey` cleanup:** Replaced failing `DelAddressBook(dest, true)` (rejected on `IsMine` addresses) with `SetAddressBook(dest, "", AddressPurpose::RECEIVE)` in `PoSMiner()` so stale entries are untagged without deleting wallet addresses. | `src/node/miner.cpp:750-753` |
| **M2** | ✅ FIXED — `[V28-CLASH]` | **`PoSMiner()` CLI block options:** Added `ApplyArgsManOptions(gArgs, options)` before constructing `BlockAssembler` so `-blockmaxweight`, `-blockmintxfee`, and `-printpriority` are honored when staking (matching `v26.2` & Peercoin). | `src/node/miner.cpp:830-832` |
| **M3** | ✅ FIXED — `[PARTIAL/BUG]` | **NULL deref in `CheckSyncCheckpoint()` / `AutoSelectSyncCheckpoint()`:** Added `if (!pindexBest)` null guards in both functions (fixed in `284` and `262`). | `src/node/blockstorage.cpp:455-478` |
| **M4** | ✅ FIXED — `[V28-CLASH]` | **Asymmetric TRUC (v3) enforcement:** Disabled leftover `PackageTRUCChecks` and `TRUC_VERSION` carve-out check in `src/validation.cpp` (matching disabled `SingleTRUCChecks` and `TX_MAX_STANDARD_VERSION = 2`). | `src/validation.cpp:1057, 1602-1612` |
| **M5** | ✅ FIXED — `[V28-CLASH]` | **Incomplete P2A removal:** Removed `IsPayToAnchor()` special-case in `src/key_io.cpp` so `OP_1 0x4e73` decodes as `WitnessUnknown`, matching `Solver()` and `v26.2`. | `src/key_io.cpp:194-205` |
| **M7** | ✅ FIXED — `[V28-CLASH]` / `[DROPPED]` | **`MaybeSendFeefilter` / `-minrelaytxfee` floor:** Clamped `MaybeSendFeefilter` to `>= TX_FEE_PER_KB` and `-minrelaytxfee` to `>= DEFAULT_MIN_RELAY_TX_FEE` (`TX_FEE_PER_KB`) so peers are never invited to relay sub-minimum-fee transactions. (Dynamic rolling mempool fee remains intentionally off.) | `src/net_processing.cpp:6149-6150`, `src/node/mempool_args.cpp:61-73` |
| **M8** | ✅ FIXED — `[PARTIAL/BUG]` | **`ProcessNetBlock` BIP 152 no-ban & header spam double-counting:** Skipped redundant `ProcessNetBlockHeaders()` when header is already indexed, and respected `via_compact_block` from `mapBlockSource` (fixed in `284` and `262`). | `src/net_processing.cpp:1899-1953` |
| **M10** | ✅ FIXED — `[DROPPED]` | **`headerssync.cpp` Blackcoin tuning (`cf426a099c`):** Restored `HEADER_COMMITMENT_PERIOD{568}` and `REDOWNLOAD_BUFFER_SIZE{10071}` to match `v26.2`. | `src/headerssync.cpp:16-20` |
| **M11a** | ✅ FIXED — `[PARTIAL/BUG]` | **`getblockstats` PoS block stats:** Counted coinstake inputs and subtracted coinstake spent prevouts from `utxo_size_inc`/`utxo_size_inc_actual`, and divided `avgfee`/`avgtxsize` by `vtx.size() - 2` on PoS blocks. | `src/rpc/blockchain.cpp:1880-1956` |
| **M11d** | ✅ FIXED — `[PARTIAL/BUG]` | **`SendCoinsDialog::setModel` external-signer & watch-only button config:** Restored `hasExternalSigner()` / `privateKeysDisabled()` button text/tooltip/enabled state in `284` and `262`. | `src/qt/sendcoinsdialog.cpp:130-144` |
| **M11e** | ✅ FIXED — `[PARTIAL/BUG]` | **`OverviewPage::setBalance` `labelWatchTotal`:** Added `+ balances.watch_only_stake` to `labelWatchTotal` in `284` and `262`. | `src/qt/overviewpage.cpp:215-216` |
| **M11f** | ✅ FIXED — `[PARTIAL/BUG]` | **`BitcoinGUI::updateStakingIcon` 32-bit `unsigned` overflow:** Changed `nEstimateTime` to `uint64_t` (matching `getstakinginfo`) and clamped days to `INT_MAX` for `tr()` in `284` and `262`. | `src/qt/bitcoingui.cpp:1597-1616` |

---

## LOW — Cleanup & Polish

1. ✅ FIXED — **`[DROPPED]` Qt splash screen alignment (`197b19f426`):** Restored `+2`/`+5`/`+5` right offsets in `src/qt/splashscreen.cpp:90-106`.
2. ✅ FIXED — **`[DROPPED]` `LOCK(cs_LastBlockFile)` in `FlushBlockFile()`:** Restored `LOCK(cs_LastBlockFile);` in `src/node/blockstorage.cpp:586`.
3. ✅ FIXED — **`[DROPPED]` Residual `bitcoind` / `1BTC/kvB` branding (`ae355967b9`):** Updated to `blackmored` / `1BLK/kvB` in `src/txdb.cpp:103`, `src/rpc/util.{h,cpp}`, `src/rpc/mempool.cpp`, and `src/rpc/blockchain.cpp:2755`.
4. ✅ FIXED — **`[V28-CLASH]` Onion port CLI help mismatch:** Updated `-bind` (`+ 3`) and `-port` (`x+3`) help text in `src/init.cpp:528, 561` to match runtime `default_bind_port + 3` (`src/init.cpp:1854`).
5. ✅ FIXED — **`[V28-CLASH]` Dead `enforce_BIP94` branch in `pow.cpp`:** Removed Testnet4-only `if (params.enforce_BIP94)` branch from `CalculateNextTargetRequired()` (`src/pow.cpp:75-76`), matching `v26.2`.
6. ✅ FIXED — **`[V28-CLASH]` Unsigned `mtx.version >= 2` in `SignTransaction()`:** Cast `static_cast<int32_t>(mtx.version) >= 2` in `src/script/sign.cpp:823` to match `src/primitives/transaction.h` and `v26.2`.
7. **`[PARTIAL/BUG]` Minor wallet/mempool/RPC issues (`7a`–`7d` ✅ FIXED; `7e` partially fixed):**
   - **7a. ✅ FIXED (`e8fca16732` / `v26.2: 5f429057bf`) — High `-paytxfee` warning silently did nothing** (`src/wallet/wallet.cpp:3245-3248`)
     - Restored `warnings.push_back(AmountHighWarn("-paytxfee") + Untranslated(" ") + _("..."));` (also tracked as **M7** in `DeepInvestigator.md`).
   - **7b. ✅ FIXED (`db3ad45d23` / `v26.2: e5edc29375`) — Negative `-donatetodevfund` wrapped around to `95%`** (`src/wallet/wallet.cpp:3298-3302`)
     - Parsed into `int64_t` and clamped via `std::clamp<int64_t>(donation_percentage, MIN_DONATION_PERCENTAGE, MAX_DONATION_PERCENTAGE)` before casting to `unsigned int` (also tracked as **M1** in `DeepInvestigator.md`).
   - **7c. ✅ FIXED (`f5733ec7f8` / `v26.2: 9bb5386a9f`) — Malformed `-txversion` threw uncaught `std::stoi`** (`src/rpc/rawtransaction_util.cpp:146`, `src/wallet/spend.cpp:987`)
     - Replaced `std::stoi(gArgs.GetArg("-txversion", ...))` with `gArgs.GetIntArg("-txversion", CTransaction::CURRENT_VERSION)` in both files across `v28.4` and `v26.2`.
   - **7d. ✅ FIXED (`3d7d132deb` / `v26.2: 2be5385ba1`) — `-checkmempool` omitted `nBlockTime` in `Consensus::CheckTxInputs()`** (`src/txmempool.{h,cpp}`, `src/validation.cpp`)
     - Added optional `int64_t nBlockTime = 0` to `CTxMemPool::check()` and passed `std::max(tip->GetBlockTime() + 1, GetAdjustedTimeSeconds())` from `validation.cpp` in both `v28.4` and `v26.2`.
   - **7e. `RPCResult` help-schema mismatches (2/5 ✅ FIXED; 3/5 open):**
     - `[ ]` `src/rpc/mempool.cpp:276`: declares `bip125-replaceable` as required, but `entryToJSON()` commented it out (no RBF).
     - `[ ]` `src/rpc/rawtransaction.cpp:106`: declares `"time"` as required, but unconfirmed v2 txs omit `"time"` (should be `/*optional=*/true`).
     - `[x]` ✅ FIXED (`be48036532` / `v26.2: 61981cfc73`) — `src/rpc/blockchain.cpp:456-461`: `getdifficulty` now declares `OBJ` with `proof-of-work` & `proof-of-stake`.
     - `[ ]` `src/rpc/blockchain.cpp:574-592, 721-743`: `getblock` (`v28.4` & `v26.2`) / `getblockheader` (`v28.4` only) docs omit Blackcoin's `"flags"`, `"modifier"`, and optional `"signature"`.
     - `[x]` ✅ FIXED (`fc8cf4af09` / `v26.2: 9d6e7b14e7`) — `src/wallet/rpc/staking.cpp:34-55`: `getstakinginfo` schema aligned with runtime output.
     - *Impact:* No runtime crash on release builds; only affects `-rpcdoccheck=1` / functional tests and `blackmore-cli help <cmd>`.

---

## Verified Clean (Major Areas Confirmed Intact)
- **Block & PoS validation:** All Protocol V3.2 rules, `bad-blk-inflation`, `bad-tx-time`, `coin.nTime` normalization, `CheckProofOfStake`, `CDiskBlockIndex` (`nFlags`, `nStakeModifier`), XOR blocksdir (`-blocksxor`), and `VerifyDB` levels 0–4 match `v26.2.1`.
- **Indexes:** `txindex` (actually improved over `262`'s `de3e0738f5`), `blockfilterindex`, and `coinstatsindex` are clean.
- **P2P & Compact Blocks:** BIP324 v2 transport, `ProcessCompactBlockTxns`, `WTXID_RELAY_VERSION = 70016`, `MIN_PEER_PROTO_VERSION = 70016`, compact block coinstake prefill, `CompressedHeader::nFlags`, and DNS seeds all verified intact.
- **Wallet & Staking:** `AbandonOrphanedCoinstakes` in `DisconnectBlock`, `SignTransaction` return check, masked PoS block time + 12,000 weight reserve, `GetMinFee()` coin selection/change guards, and P2PK/P2PKH/P2WPKH/P2TR staking paths verified intact.
- **1P1C / Package Relay:** Every tx in a package runs `PreChecks()`, enforcing `GetMinFee(tx, nFeeRuleTime)` (`TX_CONSENSUS`) and `nTime` rules — no fee or PoS bypass via packages.
