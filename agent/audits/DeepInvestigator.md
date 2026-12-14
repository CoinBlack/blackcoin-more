# Deep Codebase Audit (`v28.4` ↔ `v26.2` ↔ Upstream `Bitcoin Core v28.4`)

**Date:** 2026-12-13 *(updated 2026-12-14)*  
**Scope:** Full source audit across `v28.x-dev` (`v28.4.2-pre`), `26.x` (`v26.2.x`), and upstream `Bitcoin Core v28.4.0`, including the latest ~4 weeks of commits.  
**Related Audit:** [RebaseAudit_v26_to_v28.md](RebaseAudit_v26_to_v28.md) (items previously listed there as `7a`–`7e` are cross-referenced below).

> [!IMPORTANT]
> **30-Second Verdict**
> - **Protocol & block validation (`v28.4` ↔ `v26.2`):** **Aligned.** V3.2 fee conservation, PoS/PoW retargeting, script checks, `FutureDrift`, `nStakeModifier`, `headerssync`, and `-minrelaytxfee` floor all match.
> - **Upstream `Bitcoin Core v28.4` security fixes:** **`v28.4` and `v26.2` both have them** (CVE-2024-52911 **[C1]** & `wallets/` `fs::remove_all` + PR `#34370` BDB `Files()` guards **[H4]** are now ✅ **fixed** in `v26.2`).
> - **CRITICAL, HIGH, & MEDIUM status:** **All 1 CRITICAL, 4 HIGH, and 12 MEDIUM items are resolved** (15 fixed across `v28.4`/`v26.2`; 2 closed as `WontFix / Design`: **[M2]** no rolling mempool fees, **[M8]** no pruning/`havePruned()`).
> - **Top action items:**
>   1. ✅ **Fixed (`v26.2`):** CVE-2024-52911 use-after-free (**[C1]**).
>   2. ✅ **Fixed (`v28.4` & `v26.2`):** Staking-only unlock bypass in `send`/`sendall`, `walletpassphrase`, & `newkeypool` (**[H1]**, **[M6]**). *(Optional follow-up: `EnsureWalletIsUnlocked()` internal `cs_wallet` lock.)*
>   3. ✅ **Fixed (`v28.4` & `v26.2`):** Descriptor P2PK UTXOs in `pkh(...)` PSBT/`sendall` & explicit `pk(...)` signing (**[H2]** `H2a`+`H2b`; `H2c` deferred as low-priority API hardening).
>   4. ✅ **Fixed (`v28.4` & `v26.2`):** Qt Options `ReserveBalance` unit conversion, legacy `nReserveBalance` migration, & spurious restart warning (**[H3]**).
>   5. ✅ **Fixed (`v26.2`):** Backported upstream `wallets/` `fs::remove_all` cleanup chain + PR `#34370` BDB `Files()` safety check (**[H4]**).
>   6. ✅ **Fixed (`v28.4` & `v26.2`):** All actionable Medium items (**[M1]**, **[M3]**, **[M4]**, **[M5]**, **[M7]**, **[M9]**, **[M10]**, **[M11]**, **[M12]**).
>   7. ✅ **Fixed (`v28.4` & `v26.2`):** Almost all `3. LOW` items — RPC schemas (`getdifficulty`, `getdeploymentinfo`, `getstakinginfo`, `checkkernel`, `staking`), `.isNull()` guards, `p2sh-segwit`/`bech32m` RPC consistency, `-minstakingamount`/`-reservebalance` help & `args`, `staking(true)` `!CanStake()` error, `-txversion` `GetIntArg`, and `CTxMemPool::check()` `nBlockTime`. Only `getblockheader`/`getblock` schema and `getblock(0)` double-read remain open.

---

## Quick Jump

1. [🔴 CRITICAL & 🟠 HIGH — Fix First](#1--critical--high--fix-first)
2. [🟡 MEDIUM — Important Bugs & Races](#2--medium--important-bugs--races)
3. [🟢 LOW — Cleanup & Schema Mismatches](#3--low--cleanup--schema-mismatches)
4. [📦 `v26.2` Missing Backports Checklist](#4--v262-missing-backports-checklist)
5. [🔒 Staking-Only Unlock Audit Matrix](#5--staking-only-unlock-audit-matrix)
6. [✅ Verified Clean Areas](#6--verified-clean-areas)

---

## 1. 🔴 CRITICAL & 🟠 HIGH — Fix First

### [C1] ✅ FIXED — `v26.2` missing CVE-2024-52911 use-after-free fix
- **Status:** `[x] Fixed` — **`v26.2`** (`cffa069e5e`; `v28.4`: `8faa4ea001`)
- **Where:** `src/validation.cpp:2327-2328` (`v26.2`)
- **What went wrong:** In `ConnectBlock()`, `control` (`CCheckQueueControl`) was declared *before* `txsdata`. Because C++ destroys local variables in reverse order, an early return or exception destroyed `txsdata` while background script-check threads still held pointers into it (use-after-free).
- **How it was fixed:** Swapped the two declarations so `std::vector<PrecomputedTransactionData> txsdata(block.vtx.size());` is declared **before** `CCheckQueueControl<CScriptCheck> control(...)`.

---

### [H1] ✅ FIXED — Staking-only unlock bypassed via `send` / `sendall` (+ `walletpassphrase` race & stale `getwalletinfo`)
- **Status:** `[x] Fixed` — **Both `v28.4` (`b4f3ec949f`) & `v26.2` (`a2fd648e07`)**
- **Where:**
  - `src/wallet/rpc/spend.cpp:76-117` (`FinishTransaction`), `1239-1269` (`send`), `1342-1511` (`sendall`), `1572` (`walletprocesspsbt`)
  - `src/wallet/wallet.cpp:2270-2315` (`CWallet::FillPSBT` — `v26.2`: `2149`)
  - `src/wallet/rpc/encrypt.cpp:71-81` (`walletpassphrase`)
  - `src/wallet/rpc/backup.cpp:1668-1672` (`listdescriptors` — `v26.2`: `1688-1692`)
  - `src/wallet/rpc/wallet.cpp:124-128` (`getwalletinfo`)
- **What goes wrong (3 linked items, calibrated by severity):**
  1. **🟠 HIGH — Direct bypass in `send` / `sendall`:** Neither calls `EnsureWalletIsUnlocked(*pwallet)`. `FinishTransaction()` calls `CWallet::FillPSBT(..., sign=true)` → `CommitTransaction()`, and `FillPSBT()` never checks `m_wallet_unlock_staking_only`. Because `vMasterKey` is loaded in memory during staking-only unlock, signing succeeds and the wallet can be drained.
  2. **🟡 LOW–MEDIUM — Narrow TOCTOU in `EnsureWalletIsUnlocked()` + `walletpassphrase` ordering (already staking-only wallet):** `EnsureWalletIsUnlocked()` calls `IsLocked()` (acquires and releases `cs_wallet`) and then reads `m_wallet_unlock_staking_only` without the lock (`src/wallet/rpc/util.cpp:99-102`). Because `listdescriptors(true)` and `walletprocesspsbt(..., sign=true)` called it outside `cs_wallet`, a thread getting past `IsLocked()` right before `walletpassphrase` flipped `m_wallet_unlock_staking_only = false` prior to `Unlock()` could read `false` and proceed. *(Window is a few instructions, not the full KDF, and does not affect a fully locked wallet.)*
  3. **🟢 LOW — Stale `getwalletinfo` flag on lock *(Qt-coupled)*:** `CWallet::Lock()` intentionally leaves `m_wallet_unlock_staking_only` set because Qt's `WalletModel::requestUnlock()` (`src/qt/walletmodel.cpp:512-527`) + `AskPassphraseDialog::setModel()` (`src/qt/askpassphrasedialog.cpp:86`) rely on it to return to staking-only mode after a send. As a cosmetic side effect, `getwalletinfo` prints `"unlocked_staking_only": true` while locked.
- **How it was fixed:**
  - **Root fix for signing (#1 & #2):** Guarded `if (sign && !IsLocked() && m_wallet_unlock_staking_only)` inside `CWallet::FillPSBT()` under `LOCK(cs_wallet)` returning a dedicated `WALLET_UNLOCK_STAKING_ONLY` error (`PSBTError` in `v28.4`, `TransactionError` in `v26.2`, both mapped to `RPC_WALLET_UNLOCK_NEEDED`). Leaves `sign=false` unsigned-PSBT / external-signer flows untouched while covering `send`, `sendall`, `walletprocesspsbt`, and Qt `PSBTOperationsDialog` in one place.
  - **Root fix for race (#2):** Passed `std::optional<bool> staking_only` into `CWallet::Unlock()` so `m_wallet_unlock_staking_only` is updated **only after** decryption succeeds (inside `LOCK(cs_wallet)`), switched `request.params.size() > 2` → `!request.params[2].isNull()`, and moved `LOCK(wallet->cs_wallet)` before `EnsureWalletIsUnlocked()` in `listdescriptors`. *(Optional defense-in-depth: add `LOCK(wallet.cs_wallet)` inside `EnsureWalletIsUnlocked()` in `src/wallet/rpc/util.cpp:97` so future unlocked callers are also atomic.)*
  - **Fix for stale flag (#3):** In `getwalletinfo`, reported `!pwallet->IsLocked() && pwallet->m_wallet_unlock_staking_only` (left `CWallet::Lock()` untouched so Qt stays safe).
  - **Regression test:** Added staking-only test coverage in `test/functional/wallet_encryption.py` (`v28.4` & `v26.2`).

---

### [H2] ✅ FIXED (`H2a` & `H2b`; `H2c` deferred) — Descriptor wallets broken on historical P2PK UTXOs & explicit `pk(...)` descriptors
- **Status:** `[x] Fixed (H2a, H2b)` in **`v28.4` (`822ad17c7e`) & `v26.2` (`cfa3a59bfd`)** / `[ ] Deferred low-priority (H2c)`
- **Root cause:** Two Blackcoin patches (`0be7fcf702` (2024-02-03) mapping P2PK→`PKHash` in `ExtractDestination()`, and `57258f2772` (2023-10-19) adding that fallback in `CWallet::IsMine(CTxOut)` + unconditionally rewriting P2PK→P2PKH in `DescriptorScriptPubKeyMan::SignTransaction()`) let a P2PK UTXO be marked spendable in a `pkh(...)` descriptor wallet even though the raw P2PK script is not in any `spkm`'s script map.
- **Where:**
  - `src/wallet/wallet.cpp:1654-1664` (`IsMine`), `2330-2353` (`SignMessage` / `SignBlockHash`), `3712-3739` (`GetSolvingProvider`) *(in `v26.2`: `2209-2233`, `3503-3521`)*
  - `src/wallet/rpc/spend.cpp:1425` (`sendall` `CHECK_NONFATAL`)
  - `src/wallet/scriptpubkeyman.cpp:635-651` (`SignBlockHash`), `2497-2537` (`SignTransaction` / `SignMessage`), `2539-2625` (`FillPSBT`) *(in `v26.2`: `2470-2573`)*
- **What went wrong (3 distinct sub-issues):**
  1. **🟠 H2a (HIGH — `pkh(...)`/restored descriptor wallets with P2PK UTXOs):**
     - `CWallet::GetSolvingProvider(P2PK)` missed and returned `nullptr` → `AvailableCoins()` yielded `input_bytes = -1`, `solvable = false` → `sendall` tripped `CHECK_NONFATAL(output.input_bytes > 0)` and returned `RPC_MISC_ERROR` (`-1`, `"Internal bug detected..."`, **does not abort the node**), `listunspent` marked the UTXO unsolvable, and coin selection treated `input_bytes` as `0` (final fee calculation was still right via `InferDescriptor`).
     - `DescriptorScriptPubKeyMan::FillPSBT()` missed on raw P2PK scripts, so `send` silently returned `{psbt, complete: false}` without broadcasting and `walletprocesspsbt` returned incomplete.
     - *Scope note:* Migrated wallets use `combo(...)` descriptors (unaffected), and `sendtoaddress`/`sendmany` + `CreateCoinStake` still worked for `pkh(...)` wallets via `SignTransaction`'s rewrite.
  2. **🟠 H2b (MEDIUM–HIGH — imported explicit `pk(...)` descriptor wallets):**
     - `DescriptorScriptPubKeyMan::SignTransaction()` unconditionally rewrote P2PK→P2PKH without trying the original script first, so explicit `pk(...)` descriptors failed **both spending (`sendtoaddress`/`sendmany`/`signrawtransactionwithwallet`) and coinstake signing**.
  3. **🟢 H2c (LOW — API hardening, deferred):**
     - `SignBlockHash()` and `SignMessage()` only check `GetScriptForDestination(pkhash)` (P2PKH), returning `PRIVATE_KEY_NOT_AVAILABLE` for `pk(...)` / `wpkh(...)` keys. *(Staking forces `OutputType::LEGACY` for `SignKey`, so `SignBlockHash` is unreachable via normal staking, while `signmessage` only accepts `PKHash` destinations.)*
- **How it was fixed:**
  - **H2a:** Added a P2PK → `PKHash` fallback (guarded by `!vSolutions.empty() && pubkey.IsValid()`) in `CWallet::GetSolvingProvider()` (calling the fresh-`SignatureData` overload after direct/legacy lookups) and in `DescriptorScriptPubKeyMan::FillPSBT()` (respecting `include_private=sign` when direct lookup returns `nullptr`).
  - **H2b:** In `DescriptorScriptPubKeyMan::SignTransaction()`, tried `GetSigningProvider(orig_script, true)` **first**, falling back to `PKHash` only if `nullptr`.
  - **Tests:** Added `test_p2pk_descriptor_spends()` in `test/functional/wallet_descriptor.py` (`pkh(...)` P2PK `listunspent`/`walletprocesspsbt`/`send`/`sendall`, plus blank explicit `pk(WIF)` wallet via `signrawtransactionwithwallet`) and extended `wallet_migration.py::test_pk_coinbases` to mature and spend the migrated P2PK coinbase (`v28.4` & `v26.2`).

---

### [H3] ✅ FIXED — Qt Options `ReserveBalance` reads as `0.00`, multiplies writes by 100,000,000×, & forces restart on every OK
- **Status:** `[x] Fixed` — **Both `v28.4` (`f502dc542f`) & `v26.2` (`0a0b1d2021`)** *(GUI-only; no fund loss, but silently wiped/broke staking reserve)*
- **Where:**
  - `src/qt/optionsmodel.cpp:398-399` (`getOption`), `553-558` (`setOption`), `715-716` (`migrate_setting`) *(in `v26.2`: `362-363`, `499-504`, `657-658`)*
  - `src/qt/optionsdialog.cpp:105, 287` (`v26.2`: `46, 234`), `src/qt/bitcoinamountfield.h:28, 43`
  - `src/wallet/wallet.cpp:3295-3296` (`ParseMoney` expects BLK decimal string), `src/util/moneystr.cpp:80-81`, `src/consensus/amount.h:27`
- **What went wrong:** `BitcoinAmountField` exposes `Q_PROPERTY(qint64 value ... USER true)` in **satoshis**, while `OptionsModel::getOption(ReserveBalance)` returned a **BLK `QString`** (`"0.00000000"`) and `setOption()` wrote `value.toString()` verbatim into `settings.json` without `FormatMoney()`.
  - **Read-zero & OK wipes valid reserves:** On dialog open, Qt's `QDataWidgetMapper` failed to write the `QString` into the `qint64` property, so Reserve Balance **always displayed `0.00`** even when a valid reserve was configured (or migrated from `nReserveBalance`). Clicking OK then submitted `0` and silently cleared the stored reserve.
  - **100,000,000× write corruption:** Entering `10` BLK wrote `"reservebalance": "1000000000"` → because `MAX_MONEY = INT64_MAX`, `ParseMoney()` loaded **1,000,000,000 BLK** on restart and halted all staking.
  - **100+ BLK silent reset to `0`:** Entering `>= 100` BLK wrote an 11+-digit satoshi string (`"10000000000"`), hitting `ParseMoney()`'s 10-digit guard (`strWhole.size() > 10` in `src/util/moneystr.cpp:80-81`, not an `int64_t` overflow) and silently resetting `m_reserve_balance` to `0`.
  - **Spurious restart warning on every OK:** Because `QVariant(QString("0.00000000")) != QVariant(qlonglong(0))`, `changed()` was **always true** — clicking OK wrote `"reservebalance": "0"` and persistently set `fRestartRequired` even when nothing was touched.
- **How it was fixed:**
  - Converted BLK ↔ satoshis at the `OptionsModel` boundary (`ParseMoney` → `qlonglong` in `getOption`, `FormatMoney(value.toLongLong())` in `setOption`, and `qlonglong(value.toLongLong())` pass-through in `migrate_setting()` so legacy `nReserveBalance` satoshis migrate cleanly).
  - Added soft UX bound `ui->reserveBalance->SetMaxValue(9999999999LL * COIN)` in `OptionsDialog`.
  - Added `OptionTests::reserveBalance()` in `src/qt/test/optiontests.{h,cpp}` covering `nReserveBalance` migration, `QMetaType::LongLong` type/value round-trip, and unchanged-value submit (`!isRestartRequired()`). *(Note: already-corrupted `settings.json` entries written by older GUI builds are not auto-repaired; users can now see and re-save the value in Options.)*

---

### [H4] ✅ FIXED — `v26.2` missing upstream `wallets/` directory deletion guards (`fs::remove_all`)
- **Status:** `[x] Fixed` — **Backported to `v26.2` (`6ee43768ea`, `f9b42e5bfc`)** (`v28.4`: ✅ already fixed via upstream merges `0578a6ddf6` / PR `#34223` & `29abedc97b` / PR `#34370`)
- **Where (`v26.2`):**
  - `src/wallet/wallet.cpp:4375` (`MigrateLegacyToDescriptor` failure cleanup) — **was live root-deletion path**
  - `src/wallet/dump.cpp:290` + `src/wallet/wallettool.cpp:138-139` (`CreateFromDump` without `-wallet`) — **was live root-deletion path**
  - `src/wallet/wallet.cpp:513` (`RestoreWallet`) — was guarded by line `498` in unmodified `v26.2`, updated together with `e47af69222`
- **What went wrong:**
  1. **Failed default-wallet (`""`) migration:** `wallet_dirs` used `parent_path(GetDatabase().Filename())` = `wallets/`. Any failure after `DoMigration`/reload ran `fs::remove_all(dir)` and wiped **every wallet and `.legacy.bak` backup** under `wallets/`.
  2. **Failed `createfromdump` without `-wallet`:** `wallet_path` resolved to `GetWalletDir()` (`wallets/`); a bad checksum, bad hex, or write error ran `fs::remove_all(wallet_path)` and wiped the entire wallet root.
- **How it was fixed:** Backported the full ordered 5-commit upstream chain from `0578a6ddf6` (`0a944e62cb` → `5f07b93d7f` → `b54cdfc617` → `e1e9d71da9` → `e47af69222`) to `v26.2` (`6ee43768ea`) plus follow-up PR `#34370` (`29abedc97b` → `v26.2` `f9b42e5bfc`, hardening `BerkeleyDatabase::Files()` to inspect `env_dir` and enumerate all `database/log.*` files before deleting shared BDB env files, adapted for C++17, plus `restore_error` rollback preservation and multi-wallet test coverage) — adding `WalletDatabase::Files()` across all 4 backends, removing only created DB files and empty subdirectories in `CreateFromDump` / `RestoreWallet` / `MigrateLegacyToDescriptor`, plus backporting the non-pruning functional tests in `tool_wallet.py`, `wallet_backup.py`, and `wallet_migration.py`.

---

## 2. 🟡 MEDIUM — Important Bugs & Races

| ID | Status | Scope | What Goes Wrong | Where (`v28.4`) | Quick Fix |
|---|---|---|---|---|---|
| **M1** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`db3ad45d23` / `e5edc29375`) — Negative `-donatetodevfund` wraps to 95%:** Signed `GetIntArg()` was stored into `unsigned int` before checking `<= 0`, so `-1` wrapped to `UINT_MAX` and clamped to **95%**. *(Also tracked as `7b` in `RebaseAudit`.)* | `src/wallet/wallet.cpp:3298-3301` (`v26.2:3138-3141`) | Read into `int64_t` and clamp via `std::clamp<int64_t>(donation_percentage, MIN_DONATION_PERCENTAGE, MAX_DONATION_PERCENTAGE)` before casting to `unsigned int`. |
| **M2** | `[-]` | `v28.4` & `v26.2` | **WontFix / Design (no rolling mempool fee):** Blackcoin deliberately commented out `rollingMinimumFeeRate`, `CTxMemPool::GetMinFee()`, and `trackPackageRemoved()` (`txmempool.h:311-327, 613-618`; `txmempool.cpp:1101-1157`) in favor of a flat static `TX_FEE_PER_KB` fee model. `Finalize()` trims and rejects evicted txs as `"mempool full"` (`TX_RECONSIDERABLE`); restoring rolling fees would be a full policy redesign, not a bug fix. | `src/txmempool.h:311-327`, `src/txmempool.cpp:1101-1157`, `src/validation.cpp:1124-1129` | Leave as-is (do **not** call `m_pool.GetMinFee()` — it is commented out). |
| **M3** | `[x]` | **`v28.4` only** *(regression vs `v26.2`)* | **✅ FIXED (`cc638c9bbc`) — Qt `UnlockContext` did not restore staking-only:** `UnlockContext::~UnlockContext()` dropped `v26.2`'s `if (!relock)` block, leaving wallets fully unlocked after `requestUnlock()` flows (send, PSBT, sign message, address table). | `src/qt/walletmodel.cpp:543-555` | Restored `if (!relock) { wallet->setWalletUnlockStakingOnly(stakingOnly); wallet->updateStatus(); }` in `~UnlockContext()`, matching `v26.2`. |
| **M4** | `[x]` | **`v28.4` only** | **✅ FIXED (`062a3a0ab4`) — `StopStake()` lost-wakeup race:** Set `m_stop_staking_thread = true` and called `cv_new_block.notify_one()` without locking `cv_block_mutex`, racing with `SleepStaker()`. *(Note: `v26.2` uses `UninterruptibleSleep` polling and has no `cv_block_mutex`.)* | `src/wallet/staking.cpp:54-60`, `src/node/miner.cpp:634-656` | Scoped `std::lock_guard<std::mutex> lock(wallet.cv_block_mutex)` around flag updates before releasing for `notify_one()` + `StakeCoins(wallet, false)`, and checked `IsStakeClosing()` before consuming `m_new_block_arrived` in `SleepStaker()`. |
| **M5** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`c29f5f846a` / `4d22690ace`) — Multi-wallet & RPC data races:** (1) `IncrementExtraNonce()` shared `static uint256 hashPrevBlock` across staking threads; (2) `m_reserve_balance` was read/written unlocked in `reservebalance` RPC (which threw `std::runtime_error`); (3) `m_last_coin_stake_search_interval` had unlocked resets in `PoSMiner()` racing with `getstakinginfo` (and Qt in `v26.2`). *(Separate `v26.2` note: `static int64_t nLastCoinStakeSearchTime` in `miner.cpp:223` is shared across wallets — tracked in Section 4.)* | `src/node/miner.cpp:580`, `src/wallet/wallet.h:747`, `src/wallet/rpc/staking.cpp:188-212`, `src/wallet/interfaces.cpp:524` | Used `static thread_local uint256 hashPrevBlock;`, locked `pwallet->cs_wallet` and threw `JSONRPCError(RPC_INVALID_PARAMETER, ...)` in `reservebalance`, and made `m_last_coin_stake_search_interval` `std::atomic<int64_t>` with explicit `.load()`/`.store()`. |
| **M6** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`b4f3ec949f` / `a2fd648e07`) — `newkeypool` missing unlock check:** Advertised `HELP_REQUIRING_PASSPHRASE` but never called `EnsureWalletIsUnlocked()`, wiping the keypool on a locked wallet and rotating keys on a staking-only wallet. | `src/wallet/rpc/addresses.cpp:410-415` (`v26.2:385-390`) | Added `EnsureWalletIsUnlocked(*pwallet)` before `spk_man.NewKeyPool()` and threw `RPC_WALLET_ERROR` (`"Error refreshing keypool."`) on `false`, plus test coverage in `wallet_encryption.py`. |
| **M7** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`e8fca16732` / `5f429057bf`) — Broken `-paytxfee` high-fee warning:** `warnings.push_back(...)` was dropped, leaving a discarded string expression. *(Also `7a` in `RebaseAudit`.)* | `src/wallet/wallet.cpp:3245-3248` (`v26.2:3085-3088`) | Restored `warnings.push_back(AmountHighWarn("-paytxfee") + Untranslated(" ") + _("..."));`, matching upstream Bitcoin Core. |
| **M8** | `[-]` | `v28.4` & `v26.2` | **WontFix / Invalid (`EnsureBlockDataFromTime()`):** `interfaces::Chain::havePruned()` was deliberately removed in `a93c45dc79` (Blackcoin has no pruning). Keeping `chain.hasBlocks(tip_hash, height)` on `importwallet` safely fails fast if historical block data is missing on disk. | `src/wallet/rpc/backup.cpp:100-111` | Leave as-is (do **not** call `chain.havePruned()` — it does not exist on `interfaces::Chain`). |
| **M9** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`3eb1e7cbad` / `e8aebb1c91`) — Qt `Intro` disk-space check left `m_required_space_gb == 0`:** Deleting `UpdatePruneLabels()` left `m_required_space_gb` at `0` (so `< 10 GB` free showed `(0 GB needed for full chain)` and low-disk error never fired) and `sizeWarningLabel` blank. | `src/qt/intro.cpp:112-137` (`v26.2:114-139`), `src/qt/intro.h:73` | Initialized `m_required_space_gb(blockchain_size_gb)` and populated `ui->sizeWarningLabel` + `this->adjustSize()` in `Intro::Intro()`. |
| **M10** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`61e338ce2d` / `0741992665`, reclassified Low cosmetic — not a build failure):** `--disable-wallet` compiles cleanly (`MIN_DONATION_PERCENTAGE` / `MAX_DONATION_PERCENTAGE` are compile-time header constants). However, `if (!enableWallet)` left `reserveBalance` and `donationPercentage` visible in `tabMain`. | `src/qt/optionsdialog.cpp:144-152` (`v26.2:85-93`) | Hid `reserveBalanceLabel`, `reserveBalance`, `donationPercentageLabel`, and `donationPercentage` inside `if (!enableWallet)`. |
| **M11** | `[x]` | `v28.4` & `v26.2` | **✅ FIXED (`a4bdcd4203` / `6116f61cf4`) — `optimizeutxoset()` empty-output error (+ `v26.2` `amount == 0` div-by-zero crash):** When `availableCoins <= amount + fee`, `recipients` stayed empty and threw a confusing `CreateTransaction()` error; `v26.2` also lacked `if (amount <= 0)`, dividing by zero on `amount == 0`. | `src/wallet/rpc/spend.cpp:442-446` (`v26.2:383-385, 439-443`) | Added overflow-safe `if (remaining <= fee \|\| remaining - fee <= amount)` throwing `RPC_INVALID_PARAMETER` in both repos, plus ported `if (amount <= 0)` to `v26.2`. |
| **M12** | `[x]` | `v28.4` | **✅ FIXED (`876f6ccbc6`, reclassified Low hardening) — `checkkernel` `-stakecache` pre-loop & unbounded cache:** Parsed inputs twice (first without validation via `uint256S`), and repeated `checkkernel` calls with `-stakecache=1` while not staking could grow `pwallet->stakeCache` without bound. | `src/wallet/rpc/staking.cpp:287-326` | Validated inputs once into `std::vector<COutPoint>` via `ParseHashV` + `vout >= 0`, and capped `pwallet->stakeCache` at `10000` entries in `checkkernel`. |

---

## 3. 🟢 LOW — Cleanup & Schema Mismatches

- `[~]` **RPC help-schema drift (`v28.4` & `v26.2`)** *(extends `7e` in `RebaseAudit`)*:
  - `[x]` `getdifficulty` (`src/rpc/blockchain.cpp:456-461`): ✅ fixed (`be48036532` / `v26.2: 61981cfc73`) — updated schema to `OBJ` with `proof-of-work` & `proof-of-stake`.
  - `[ ]` `getblockheader` & `getblock` (`v28.4`: `src/rpc/blockchain.cpp:574-592, 721-743`; `v26.2`: `getblock` only):
    - `v28.4` `blockheaderToJSON()` emits `"flags"` (`STR`) and `"modifier"` (`STR_HEX`) (no `"signature"`); `blockToJSON()` inherits both and emits optional `"signature"` (`STR_HEX`, PoS only).
    - `v26.2` `blockheaderToJSON()` does **not** emit `"flags"` or `"modifier"` (its `getblockheader` schema already matches runtime); only `blockToJSON()` (`getblock`) emits `"flags"`, `"modifier"`, and optional `"signature"`.
  - `[x]` `getdeploymentinfo` (`src/rpc/blockchain.cpp:1303`): ✅ fixed (`73bdbb3a38` / `v26.2: 816c96b7af`) — restored `NUM_TIME` `"timeout"` under `bip9` in `RPCHelpForDeployment`.
  - `[x]` `getstakinginfo` (`src/wallet/rpc/staking.cpp:34-55`): ✅ fixed (`fc8cf4af09` / `v26.2: 9d6e7b14e7`) — removed dead `"errors"`, added `"blocks"`, optional `"currentblockweight"`/`"currentblocktx"`, `"chain"`, and `"warnings"` (`IsDeprecatedRPCEnabled("warnings")` ternary in `v28.4`, `STR` in `v26.2`).
  - `[x]` `checkkernel` (`src/wallet/rpc/staking.cpp:249-263`): ✅ fixed (`938c375cc8` / `v26.2: 60d1d1448d`) — added optional `"blocktemplatesignkey"`, marked `"kernel"`/`"blocktemplate"`/`"blocktemplatefees"` optional, replaced `"?"` descriptions.
  - `[x]` `staking` (`src/wallet/rpc/staking.cpp:133`): ✅ fixed (`ace367505f` / `v26.2: 0f136c141c`) — added optional `STR` `"error"` field.
- `[ ]` **Double disk read in `getblock(..., verbosity=0)` (`v28.4` only):** `src/rpc/blockchain.cpp:800-810` reads the block via `GetRawBlockChecked()`, throws `block_data` away, and reads it from disk a second time (`WriteBlockToDisk()` writes `TX_WITH_WITNESS(block)` without `SER_POSMARKER`, so bytes are identical). Replace with `return HexStr(block_data);` (matches upstream `bitcoin-core-284:767-769`).
- `[x]` **Missing `.isNull()` checks on optional RPC params (`v28.4` & `v26.2`):** ✅ fixed (`ff215018cc` / `v26.2: 88615d79af`) — guarded `burn`/`burnwallet` (`spend.cpp:199, 263, 276`) and `staking`/`reservebalance`/`checkkernel` (`rpc/staking.cpp:146, 203-222, 282`) so explicit JSON `null` and skipped `-named` args behave as omitted. *(Note: `walletpassphrase` was fixed in H1.)*
- `[x]` **Address-type inconsistency (`v28.4` & `v26.2`):** ✅ fixed (`4cfd28e6db` / `v26.2: ccd49b1247`) — removed `P2SH_SEGWIT` rejection in `getnewaddress()` so RPCs match Bitcoin Core & Peercoin while Qt Receive still hides `P2SH_SEGWIT`; in `v26.2`, also rejected `BECH32M` in `getrawchangeaddress()` to match `getnewaddress()` (Taproot requires `v28.4.x`); updated `test/functional/wallet_descriptor.py` in both trees.
- `[~]` **Small CLI / init leftovers (`v28.4` & `v26.2`):**
  - `[x]` `-minstakingamount` & `-reservebalance` help text (`src/wallet/init.cpp:100-101` / `v26.2:97-98`): ✅ fixed (`e3cb34a722` / `v26.2: b9b5e254fa`) — formatted with `FormatMoney(...)` and `CURRENCY_UNIT`.
  - `[x]` `src/wallet/wallet.cpp:3293, 3296` (`v26.2:3133, 3136`): ✅ fixed (`026d99fed7` / `v26.2: 4c0c912ed4`) — read from passed-in `args` instead of `gArgs`.
  - `[x]` `staking(true)` when `!node::CanStake()` (`src/wallet/rpc/staking.cpp:148-158` / `v26.2:131-141`): ✅ fixed (`a72cd208ef` / `v26.2: 5e1694a436`) — returns `"error"` instead of falling through into `StopStake()`.
  - `[-]` `CalculatePercentilesByWeight` / `do_feerate_percentiles` (`src/rpc/blockchain.cpp:1714, 1832-1838`): **WontFix / Correction** — `CalculatePercentilesByWeight()` is **not** dead (declared in `src/rpc/blockchain.h:48` and called 4× by `src/test/rpc_tests.cpp`; deleting it breaks the unit test build). Only the `do_feerate_percentiles` local bool is unused (harmless).
  - `[x]` Dead CLI conversion entries (`fee_rate`, `conf_target`, `replaceable`) in `src/rpc/client.cpp:135, 153-157`: ✅ fixed (`59f87281e5` / `v26.2: 2afa275384`; `feeRate` is active and kept).
  - `[-]` `enforce_BIP94` checks (`src/validation.cpp:4065`, `src/node/miner.cpp:75`): **WontFix / Upstream parity** — standard Bitcoin Core 28.4 Testnet4 flag set to `false` in `chainparams.cpp`; keep to avoid future rebase conflicts.
  - `[x]` `RebaseAudit` `7c` (`-txversion` uncaught `std::stoi` in `src/rpc/rawtransaction_util.cpp:146` & `src/wallet/spend.cpp:987` / `v26.2:131, 948`): ✅ fixed (`f5733ec7f8` / `v26.2: 9bb5386a9f`) — switched both sites to `gArgs.GetIntArg("-txversion", CTransaction::CURRENT_VERSION)`.
  - `[x]` `RebaseAudit` `7d` (`-checkmempool` `CTxMemPool::check()` `nBlockTime` in `src/txmempool.{h,cpp}` & `src/validation.cpp`): ✅ fixed in working tree (both `v28.4` & `v26.2`, pending commit) — added optional `int64_t nBlockTime = 0` and passed `max(tip->GetBlockTime() + 1, GetAdjustedTimeSeconds())` from `validation.cpp`.

---

## 4. 📦 `v26.2` Missing Backports Checklist

Items fixed in `v28.4` — `[x]` backported to `v26.2`, `[ ]` still open in `v26.2`:

| Priority | Status | Item | `v26.2` Location | Source Commit (`v28.4` / Upstream) |
|---|---|---|---|---|
| 🔴 **CRITICAL** | `[x]` | **CVE-2024-52911** (`txsdata` declared after `control` in `ConnectBlock`) | `src/validation.cpp:2327-2328` | `8faa4ea001` (`v26.2`: `cffa069e5e`) |
| 🟠 **HIGH** | `[x]` | **`wallets/` `fs::remove_all` + BDB `Files()` guards** (default-wallet migration, `createfromdump`, & PR `#34370`) | `src/wallet/wallet.cpp`, `dump.cpp`, `bdb.{h,cpp}` | Upstream `0578a6ddf6` & `29abedc97b` (`v26.2`: `6ee43768ea`, `f9b42e5bfc`) |
| 🟠 **HIGH** | `[ ]` | **Deadlock (`cs_main` → `cs_wallet`) in `CreateCoinStake()`** + unlocked `getTip()` | `src/wallet/staking.cpp:251, 259` | `e5b47181cb`, `7052eb589a` |
| 🟠 **HIGH** | `[ ]` | **Deadlock (`cs_main` → `cs_wallet`) in `checkkernel` RPC** | `src/wallet/rpc/staking.cpp:251, 314-360` | `e5b47181cb` |
| 🟠 **HIGH** | `[ ]` | **`GetPoSKernelPS()` unlocked `m_best_header` race + signed/unsigned `nStakesTime` UB** | `src/rpc/blockchain.cpp:98-131` | `dcc5729d29` |
| 🟠 **HIGH** | `[ ]` | **`optimizeutxoset()` missing max-tx-size / output-count guard (OOM crash)** *(note: `amount <= 0` div-by-zero fixed in `6116f61cf4`)* | `src/wallet/rpc/spend.cpp:439-446` | `f1644ed078` |
| 🟡 **MEDIUM** | `[ ]` | **Shared `static int64_t nLastCoinStakeSearchTime` across loaded wallets** (multi-wallet staking logic bug) | `src/node/miner.cpp:223` | Fixed in `v28.4` (`m_last_coin_stake_search_time`/`_tip` in `wallet.h:461-462`) |
| 🟡 **MEDIUM** | `[ ]` | **SegWit coinstake `vout[1]` (0-value minter key) misattribution** in Qt & RPC (`listtransactions`/`listsinceblock`/`gettransaction`) | `src/qt/transactionrecord.cpp:107-125, 180-185` & `src/wallet/rpc/transactions.cpp:42, 321-328` | Fixed in `v28.4` (`transactionrecord.cpp:110-120`, `transactions.cpp:47, 326-329`) |
| 🟡 **MEDIUM** | `[ ]` | **`WalletModel`/`WalletWorker` Qt races & memory leak** | `src/qt/walletmodel.cpp` | `1435bc6b87` |
| 🟡 **MEDIUM** | `[ ]` | **`ThreadStakeMiner` empty-keypool spin loop** | `src/node/miner.cpp` | `04d8cfd529` |
| 🟡 **MEDIUM** | `[ ]` | **`StartStake`/`StopStake` mutex** (`m_stake_thread_mutex`) | `src/wallet/staking.cpp` | `d36cd5670f` |
| 🟡 **MEDIUM** | `[x]` | **`staking(true)` starts staking on watch-only/blank wallets** (`if` instead of `else if`) | `src/wallet/rpc/staking.cpp:131-141` | Fixed in `v28.4` (`a72cd208ef`) & `v26.2` (`5e1694a436`) |
| 🟡 **MEDIUM** | `[ ]` | **`burnwallet` missing `LOCK(cs_wallet)`, `BlockUntilSyncedToCurrentChain()`, & `nAmount <= 0`** | `src/wallet/rpc/spend.cpp:265-324` | `b1fbc7cb68` |
| 🟡 **MEDIUM** | `[ ]` | **`AutoSelectSyncCheckpoint()` uses `nCoinbaseMaturity` instead of `nMaxReorganizationDepth`** | `src/node/blockstorage.cpp:444` | `911d9ff890` |
| 🟡 **MEDIUM** | `[ ]` | **`getblocktemplate` `fPreSegWit` null-deref & `txid` vs `wtxid`** (testnet/regtest PoW) | `src/rpc/mining.cpp` | `2d2e2e96eb` |
| 🟢 **LOW** | `[ ]` | **`bitcoingui.cpp` missing `#include <algorithm>` & `<limits>`** | `src/qt/bitcoingui.cpp` | `02047c48ad` |

---

## 5. 🔒 Staking-Only Unlock Audit Matrix

Every wallet RPC checked for `m_wallet_unlock_staking_only` enforcement across `v28.4` and `v26.2`:

| RPC File | Properly Enforced | No Signing / Key Ops | ⚠️ Bypass Found |
|---|---|---|---|
| `spend.cpp` | `burn`, `burnwallet` *(unlocked in `v26.2`)*, `optimizeutxoset`, `sendtoaddress`, `sendmany`, `signrawtransactionwithwallet`, `send` ✅, `sendall` ✅, `walletprocesspsbt` ✅ | `settxfee`, `fundrawtransaction`, `walletcreatefundedpsbt` (`sign=false`) | None *(fixed in `CWallet::FillPSBT`)* |
| `backup.cpp` | `importprivkey`, `importwallet`, `dumpprivkey`, `dumpwallet`, `importmulti` (`!watchonly`), `importdescriptors`, `listdescriptors(true)` ✅ | `importaddress`, `importpubkey`, `backupwallet`, `restorewallet` | None *(fixed under `cs_wallet`)* |
| `addresses.cpp` | `keypoolrefill`, `newkeypool` ✅ | `getnewaddress`, `getrawchangeaddress`, `setlabel`, `listaddressgroupings`, `addmultisigaddress`, `getaddressinfo`, `getaddressesbylabel`, `listlabels`, `walletdisplayaddress` | None |
| `encrypt.cpp` | `walletpassphrase` ✅, `walletpassphrasechange`, `walletlock`, `encryptwallet` | — | None *(flag set inside `Unlock()` after KDF)* |
| `wallet.cpp` | `sethdseed`, `upgradewallet`, `migratewallet`, `gethdkeys(priv)`, `createwalletdescriptor` | `getwalletinfo`, `listwalletdir`, `listwallets`, `loadwallet`, `setwalletflag`, `createwallet`, `unloadwallet`, `simulaterawtransaction` | None |
| `signmessage.cpp` | `signmessage` | — | None |
| `transactions.cpp` | `rescanblockchain` | All read/abandon/abort RPCs | None |
| `coins.cpp` | — | All 8 coin-query RPCs | None |
| `staking.cpp` | — | Staking RPCs (intended for staking-only mode) | None |

> [!NOTE]
> - `importdescriptors` (`src/wallet/rpc/backup.cpp:1555`) unconditionally calls `EnsureWalletIsUnlocked()` — this matches upstream Bitcoin Core (descriptor wallets do not mix watch-only and private-key descriptors, and watch-only descriptor wallets are unencrypted so `EnsureWalletIsUnlocked()` is a no-op).
> - Optional defense-in-depth: adding `LOCK(wallet.cs_wallet);` inside `EnsureWalletIsUnlocked()` (`src/wallet/rpc/util.cpp:97`) makes the `IsLocked()` + `m_wallet_unlock_staking_only` check atomic for any future caller that forgets to lock `cs_wallet` first.

---

## 6. ✅ Verified Clean Areas

No issues found in these audited subsystems:
- **Protocol & block validation parity (`v28.4` ↔ `v26.2`):** `src/pos.cpp`, `src/pow.cpp`, `src/consensus/tx_verify.cpp`, `src/consensus/tx_check.cpp`, `src/script/interpreter.cpp`, `src/primitives/transaction.h`, `src/coins.cpp`, `src/policy/policy.cpp`.
- **Upstream `Bitcoin Core v28.4` parity (`v28.4`):** CVE-2024-52911 (`8faa4ea001`), Boost `>= 1.91` `multi_index` (`1e7c68fabe`), `wallets/` `fs::remove_all` & BDB `Files()` fixes (`#34156`/`#34215`/`#34223`/`#34370`).
- **`src/wallet/migrate.cpp` (`v28.4`):** Clean — only diff vs upstream is accepting BDB BTree metadata v10 alongside v9 (`migrate.cpp:182`).
- **`src/index/coinstatsindex.cpp` & `src/kernel/coinstats.cpp` (`v28.4`):** Clean — supply accounting, `block.is_pos`, genesis 0-BLK, and `ReverseBlock` all consistent.
- **Wallet RPCs:** `signmessage.cpp`, `coins.cpp`, `util.cpp` (`v28.4` & `v26.2`); `transactions.cpp` (**`v28.4` only**).
- **Qt UI:** `walletcontroller.cpp`, `transactiondesc.cpp`, `transactionview.cpp` (`v28.4` & `v26.2`); `transactionrecord.cpp` (**`v28.4` only**).

> [!NOTE]
> **Runtime verification reminder:**
> - All fixes above were verified statically (no local builds or test runs executed). Pre-existing test blockers in `wallet_descriptor.py` (`4cfd28e6db` / `ccd49b1247`) and `wallet_encryption.py` (`2786bb83f7` in `v26.2`) have been resolved. After rebuilding, run:
>   - `test/functional/wallet_encryption.py` (`--legacy-wallet` & `--descriptors`) — verifies **[H1]** & **[M6]** (`v28.4` & `v26.2`)
>   - `test/functional/wallet_descriptor.py` & `test/functional/wallet_migration.py` — verifies **[H2]** (`v28.4` & `v26.2`) and **[H4]** (`v26.2`)
>   - `test/functional/tool_wallet.py` & `test/functional/wallet_backup.py` — verifies **[H4]** (`v26.2`)
>   - `src/qt/test/test_bitcoin-qt` (`OptionTests::reserveBalance`) — verifies **[H3]** (`v28.4` & `v26.2`)
> - Qt's `askpassphrasedialog.cpp` was checked (line 185 sets `stakingCheckBox` only after `setWalletLocked(false, oldpass)` succeeds — no pre-KDF mutation).
