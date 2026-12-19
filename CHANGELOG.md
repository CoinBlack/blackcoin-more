# Changelog

## v28.4.2 (2026-12-15)
- **Checkpoints & chain data:**
  - Updated hardened Protocol V3.2 checkpoints, `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData` on mainnet (`6132000`) and testnet (`3056000`), and enforced hardened checkpoints in `AcceptBlockHeader()` so peers on pre-V3.2 forks are disconnected and discouraged immediately during header sync
  - Ignored invalid chains that fork below the last checkpoint in the large-work fork warning, so nodes upgraded from v28.4.1 with the pre-V3.2 fork's headers in their block index no longer warn "We do not appear to fully agree with our peers!" on every block
- **Validation & mempool:**
  - Enforced PoW/PoS `nBits` bounds and post-V2 stake timestamp masking in `HasValidProofOfWork()`, validated PoS/PoW header rules against block bodies, and fixed `PermittedDifficultyTransition()` for single-block PoS difficulty jumps and compact-rounded `posLimitV2` (eliminating IBD header presync stalls)
  - Normalized `coin.nTime` to `0` for v2+ transactions, guarded remaining `tx.nTime` reads (`CheckBlock()`, `GetMaxTransactionTime()`, `BlockAssembler`) to v1 transactions only, and enforced coinbase maturity and minimum fee using block time under Protocol V3.2
  - Moved the wall-clock `FutureDrift` check to `ContextualCheckBlockHeader()` (`BLOCK_TIME_FUTURE`), preventing honest peer bans on slight clock skew and `BLOCK_FAILED_VALID` poisoning during `-reindex-chainstate`
  - Guarded `nStakeModifier` updates in `ConnectBlock()` on `!fJustCheck` with dirty-index tracking, fixed null-tip crashes in `AutoSelectSyncCheckpoint()` / `CheckSyncCheckpoint()`, aligned rolling checkpoint depth with `nMaxReorganizationDepth` on testnet/regtest, and passed next-block time to `CTxMemPool::check()`
  - Disabled leftover RBF/TRUC checks, removed Pay-to-Anchor (P2A) and dead `SCRIPT_VERIFY_DERKEY`, and clamped `MaybeSendFeefilter()` / `-minrelaytxfee` to at least `TX_FEE_PER_KB` (`0.001 BLK/kB`)
- **P2P & networking:**
  - Re-enabled 2 block-relay-only outbound peers while staking (additive to the 16 full-relay slots), restoring anchor reconnection and anti-eclipse protection
  - Hardened `HeaderSpamFilter` with TTL/size-cap eviction, single-height repetition capping, and port-isolated buckets for local/inbound Tor (`127.0.0.1:<port>`) peers; discouraged peers relaying invalid PoS kernels (`BLOCK_INVALID_HEADER`)
  - Added PoS recent-block compact-block caching in `BlockConnected()`, canonical block signature checks in `PartiallyDownloadedBlock::FillBlock()` (with `GETDATA` fallback), and a 73-byte `vchBlockSig` cap in `InitData()`
  - Tuned sync parameters for Blackcoin's 64s block spacing: scaled block download timeouts, regenerated `HEADER_COMMITMENT_PERIOD` (`617`) and `REDOWNLOAD_BUFFER_SIZE` (`10885`), restored `STALE_CHECK_INTERVAL` (`10min`), limited `INV` header-sync fan-out, and fast-forwarded stale presync peers
- **Wallet & staking:**
  - Rejected unsupported Bech32/Bech32m witness versions (`v2–v16`) and non-32-byte `v1` programs in `DecodeDestination()` (preventing `validateaddress` false positives and stuck wallet sends to incompatible fork addresses while preserving historical display), fell back to `raw(...)` descriptors in `InferScript()`, guarded address-book load/write against invalid destinations, and added `TransactionChangeType()` fallback for descriptor wallets without legacy keys
  - Fixed `DecodeDestination()` rejecting valid mainnet Base58 addresses starting with `[bB]L[kK]` (`CoinBlack/blackcoin-more#55`)
  - Restored Blackcoin's SLIP-44 coin type (`/10h`) for mainnet descriptor wallets, fixed P2PK solving / PSBT signing / explicit `pk(...)` signing in descriptor wallets, and fixed bidirectional `P2PK` ↔ `P2PKH` input combining in `CreateCoinStake()`
  - Enforced staking-only unlock inside `CWallet::FillPSBT()` (blocking `send` / `sendall` / `walletprocesspsbt` when unlocked for staking only), closed `walletpassphrase` / `StopStake()` / multi-wallet staking races, and fixed negative `-donatetodevfund`, `-paytxfee` startup warning, and `-txversion` parsing
  - Masked PoS block timestamps before `addPackageTxs()` with `12,000` WU coinstake reservation, applied CLI `BlockAssembler` options in `PoSMiner()`, validated `stakeCache` on reorgs, hardened `SignKey` / `checkkernel` filtering, guarded `GetMinFee()` change reduction, and excluded conflicted transactions in `AvailableCoins()`
- **RPC & indexing:**
  - Fixed `send` / `sendall` `options`, `sendmany` / `sendtoaddress` parameters, `FundTransaction()` `minconf`/`maxconf`, `getblockstats` PoS accounting, `getblocktemplate` SegWit/PoW and longpoll cutoff handling, and `checkkernel` mainnet template creation and input/cache hardening
  - Avoided redundant disk read in `getblock(verbosity=0)`, aligned `RPCResult` help schemas (`getblock`, `getblockheader`, `getdifficulty`, `getdeploymentinfo`, `getstakinginfo`, `checkkernel`, `staking`), added `.isNull()` optional-parameter guards, allowed `p2sh-segwit` in `getnewaddress`, and made `optimizeutxoset()` fail fast
  - Fixed pre-PoSv3 `coinstatsindex` fee double-counting in `effective_subsidy` / `unclaimed_rewards`
- **Qt:**
  - Fixed `OptionsModel` `ReserveBalance` unit conversion (resolving 10^8× inflation and spurious restart prompts), restored staking-only unlock state in `UnlockContext`, fixed 32-bit overflow in `updateStakingIcon()`, included `watch_only_stake` in Overview watch-only totals, restored watch-only/external-signer send buttons, initialized `Intro` required space warning, and hid staking options under `-disablewallet`
- **CI & packaging:**
  - Published multi-arch Docker images to GHCR (`ghcr.io`) alongside Docker Hub (`28.4.2`), added rolling GitHub pre-release zip uploads with `SHA256SUMS`, and restricted default workflow `GITHUB_TOKEN` permissions

## v28.4.2-pre_20261215 (2026-12-15)
- **RPC:**
  - Avoided redundant disk read and re-serialization in `getblock(verbosity=0)` by returning `HexStr(block_data)` directly from `GetRawBlockChecked()`
  - Documented `flags`, `modifier`, and optional `signature` fields in `getblock` and `getblockheader` `RPCResult` help schemas

## v28.4.2-pre_20261214 (2026-12-14)
- **Wallet & staking:**
  - Fixed `StopStake()` condition-variable lost-wakeup race by updating stop flags under `cv_block_mutex` before notifying and joining, and checked `IsStakeClosing()` before consuming pending `m_new_block_arrived` notifications in `SleepStaker()`
  - Fixed multi-wallet and RPC staking data races: made `IncrementExtraNonce()`'s `hashPrevBlock` `thread_local`, guarded `reservebalance` under `cs_wallet` (throwing `JSONRPCError(RPC_INVALID_PARAMETER)` on invalid inputs), and converted `m_last_coin_stake_search_interval` to `std::atomic<int64_t>`
  - Fixed negative `-donatetodevfund` values wrapping to `MAX_DONATION_PERCENTAGE` (95%) via `std::clamp<int64_t>`, restored the dropped `-paytxfee` high-fee startup warning, read `-minstakingamount` and `-reservebalance` from passed-in `args` instead of `gArgs`, and formatted their CLI help defaults with `FormatMoney()`
  - Replaced uncaught `std::stoi` on `-txversion` with `gArgs.GetIntArg("-txversion", CTransaction::CURRENT_VERSION)` in `ConstructTransaction()` and `CreateTransactionInternal()`
- **RPC:**
  - Validated `checkkernel` inputs once via `ParseHashV` + non-negative `vout` check and capped `pwallet->stakeCache` growth at `10,000` entries; made `optimizeutxoset()` fail fast with `RPC_INVALID_PARAMETER` when no output fits after fees; and returned `"error"` in `staking(true)` when node-level staking is disabled instead of calling `StopStake()`
  - Added `.isNull()` guards on optional parameters in `burn`, `burnwallet`, `staking`, `reservebalance`, and `checkkernel` so explicit JSON `null` and skipped `-named` arguments behave as omitted
  - Allowed `p2sh-segwit` in `getnewaddress` for consistency with `getrawchangeaddress`, `createwalletdescriptor`, and `-addresstype` (keeping `P2SH_SEGWIT` hidden in the Qt Receive dialog) and restored `p2sh-segwit` checks in `test/functional/wallet_descriptor.py`
  - Aligned `RPCResult` help schemas with runtime output for `getdifficulty`, `getdeploymentinfo` (`timeout`), `getstakinginfo`, `checkkernel` (`blocktemplatesignkey` & optional fields), and `staking` (optional `error`)
- **Validation & mempool:**
  - Added an optional `nBlockTime` parameter to `CTxMemPool::check()` and passed the next-block timestamp (`max(tip->GetBlockTime() + 1, now)`) from `validation.cpp`, aligning `-checkmempool` / regtest consistency checks with `MemPoolAccept`
- **Qt:**
  - Restored `if (!relock)` staking-only restoration in `WalletModel::UnlockContext::~UnlockContext()` so staking-only wallets do not remain fully unlocked after `requestUnlock()` flows
  - Initialized `Intro::m_required_space_gb` from `blockchain_size_gb` and populated `sizeWarningLabel` in the Welcome dialog
  - Hid `reserveBalance` and `donationPercentage` controls in `OptionsDialog` when `-disablewallet` is active

## v28.4.2-pre_20261213 (2026-12-13)
- **Wallet & RPC:**
  - Enforced staking-only unlock inside `CWallet::FillPSBT()` (blocking `send` / `sendall` / `walletprocesspsbt` from signing on a staking-only wallet), moved `m_wallet_unlock_staking_only` updates inside `CWallet::Unlock()` under `cs_wallet` (closing the `walletpassphrase` race and handling `null` third args), locked `cs_wallet` before `EnsureWalletIsUnlocked()` in `listdescriptors`, gated `newkeypool` on `EnsureWalletIsUnlocked()` with return-value checking, and masked stale `unlocked_staking_only` in `getwalletinfo` when locked
  - Fixed P2PK output solving (`CWallet::GetSolvingProvider()`), PSBT signing (`DescriptorScriptPubKeyMan::FillPSBT()`), and explicit `pk(...)` signing (`DescriptorScriptPubKeyMan::SignTransaction()`) in descriptor wallets — resolving `sendall` `CHECK_NONFATAL` failures, incomplete `send` / `walletprocesspsbt` results for P2PK UTXOs in `pkh(...)` wallets, and broken `pk(...)` spending/coinstake signing
  - Removed leftover CLI conversion entries (`fee_rate`, `conf_target`, `replaceable`) for `fundrawtransaction` and `walletcreatefundedpsbt` in `src/rpc/client.cpp`
- **Validation & miner:**
  - Guarded remaining `tx.nTime` reads (`BlockAssembler::TestPackageTransactions()`, `GetMaxTransactionTime()`, and `CheckBlock()`'s `bad-cb-time` check) on `version < 2` so locally created v2 transactions and coinbases match wire behavior (`nTime == 0`) without affecting v1 transactions or coinstake handling
- **P2P & networking:**
  - Isolated local and inbound Tor/onion peers in `HeaderSpamFilter` (`ServiceHeaders()` now preserves the port when `address.IsLocal()`, preventing inbound onion peers on `127.0.0.1:<ephemeral>` from colliding in one `127.0.0.1:0` spam bucket, and `MaybeDiscourageAndDisconnect()` erases only that disconnected peer's exact entry), clamped negative `-headerspamfiltermaxsize` / `-headerspamfiltermaxavg` args to `0`, and logged `maxCount` alongside `headers`/`maxSize` in `CNodeHeaders::updateState()`
  - Restored `STALE_CHECK_INTERVAL` from `256s` to `10min`, eliminating excessive stale-tip extra-outbound peer churn during steady state and initial header presync
  - Updated `contrib/devtools/headerssync-params.py` for Blackcoin's chain parameters (64s spacing, 6.132M headers, 52B `CompressedHeader`) and regenerated `HEADER_COMMITMENT_PERIOD` (`617`) and `REDOWNLOAD_BUFFER_SIZE` (`10885`) in `src/headerssync.cpp`
- **Qt:**
  - Fixed `OptionsModel` `ReserveBalance` unit conversion (`qlonglong` satoshis vs. `FormatMoney()` BLK strings in `settings.json`) and legacy `nReserveBalance` `QSettings` migration, fixing the 10^8× inflated reserve balance, zeroed Reserve field display, and spurious restart-required prompt on every Options OK click

## v28.4.2-pre_20261212 (2026-12-12)
- **Validation & mempool:**
  - Guarded `nStakeModifier` updates in `ConnectBlock()` on `!fJustCheck` and marked updated block-index entries dirty so they flush cleanly to disk
  - Guarded `AutoSelectSyncCheckpoint()` / `CheckSyncCheckpoint()` against null tips (fixing a `-loadblock=` crash on fresh datadirs) and aligned `AutoSelectSyncCheckpoint()` with `nMaxReorganizationDepth` on testnet/regtest
  - Disabled leftover RBF/TRUC checks (`m_allow_sibling_eviction`, `PackageTRUCChecks`, `TRUC_VERSION`) and clamped `MaybeSendFeefilter()` / `-minrelaytxfee` to at least `TX_FEE_PER_KB` (`0.001 BLK/kB`)
- **P2P & networking:**
  - Re-enabled 2 block-relay-only outbound peers while staking (additive to the 16 full-relay slots), restoring anchor reconnection and anti-eclipse protection
  - Prevented header-spam double-counting in `ProcessNetBlock()` for already-indexed headers and respected BIP 152 compact-block punishment rules
- **Staking & miner:**
  - Applied CLI `BlockAssembler` options (`-blockmaxweight`, `-blockmintxfee`, `-printpriority`) in `PoSMiner()`, guarded `MsUntilNextWindow()` tip lookup under `cs_main`, and untagged stale non-PKHash `SignKey` entries without leaking keys on restart
- **RPC:**
  - Fixed `send` / `sendall` ignoring the `options` parameter (`params[1]` vs `params[4]`), fixed `sendmany` / `sendtoaddress` `verbose` and CLI parameter indices (removing dead `fee_rate` and PoS-incompatible `avoid_reuse`), and restored `minconf`/`maxconf` checks in `FundTransaction()`
  - Fixed `getblockstats` UTXO deltas, input count, and averages for PoS blocks
  - Fixed `getblocktemplate` SegWit initialization crash, `wtxid` `"hash"` field, and `nLastPOWBlock` boundary check (testnet/regtest PoW)
- **Qt:**
  - Fixed 32-bit unsigned overflow in `BitcoinGUI::updateStakingIcon()` estimated stake time, included `watch_only_stake` in `OverviewPage` watch-only totals, and restored watch-only / external-signer send buttons in `SendCoinsDialog`

## v28.4.2-pre_20261209 (2026-12-09)
- **Validation:**
  - Moved the wall-clock `FutureDrift` (`+15s` under Protocol V2+, `+10m` pre-V2, `+24h` on regtest) header check out of `CheckBlockHeader()` into `ContextualCheckBlockHeader()` returning `BLOCK_TIME_FUTURE`, preventing honest peer bans on slight clock skew and eliminating `BLOCK_FAILED_VALID` poisoning in `ConnectBlock()` on backward clock steps or `-reindex-chainstate` while keeping the `+15s` cutoff strictly enforced
  - Clarified the `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` comment in `GetBlockScriptFlags()` to document that native 32-byte `v1` (P2TR) spends are governed by `SCRIPT_VERIFY_TAPROOT`
- **P2P compact blocks (PoS):**
  - Added a `CheckCanonicalBlockSignature(const CBlock&)` overload and checked it inside `PartiallyDownloadedBlock::FillBlock()` (guarded by `!m_check_block_mock` for fuzz-target compatibility) so compact blocks with high-S or lax-DER `vchBlockSig` return `READ_STATUS_FAILED` and fall back to `GETDATA(MSG_BLOCK)` instead of disconnecting the peer
- **Script, mempool & policy cleanup:**
  - Removed the dead `SCRIPT_VERIFY_DERKEY` flag from `src/script/interpreter.h`, `src/validation.cpp`, and `src/policy/policy.h` (hybrid pubkeys remain rejected in mempool via `SCRIPT_VERIFY_STRICTENC`, matching Bitcoin Core, Qtum, and Peercoin)
  - Removed the unreachable `TRUC_VERSION` zero-fee exemption in `MemPoolAccept::PreChecks()` and leftover `prevScript.IsPayToAnchor()` branch in `IsWitnessStandard()`
- **Staking & wallet:**
  - Guarded `m_last_coin_stake_search_interval` updates in `CreateNewBlock()` against uninitialized `m_last_coin_stake_search_time == 0`, preventing `getstakinginfo`'s `search-interval` from reporting a raw Unix timestamp on a newly loaded wallet's first stake tick
  - Fixed legacy P2PK input combining in `CreateCoinStake()` to derive the counterpart P2PK/P2PKH script from the staked kernel's own pubkey instead of the `OP_RETURN` `SignKey` pubkey (`minterPubKey`), enabling bidirectional same-key `P2PK` ↔ `P2PKH` consolidation
  - Restored Blackcoin's SLIP-44 coin type (`/10h`) for mainnet descriptor wallet derivation paths in `GenerateWalletDescriptor()` (`src/wallet/walletutil.cpp`), matching v26.2.x (testnet/regtest remain `/1h`; existing `wallet.dat` files are unaffected)

## v28.4.2-pre_20261206 (2026-12-06)
- Fixed `DecodeDestination()` rejecting valid mainnet Base58 P2PKH/P2SH addresses starting with `[bB]L[kK]` due to case-insensitive collision with the `"blk"` Bech32 HRP (`CoinBlack/blackcoin-more#55`)
- **Validation:**
  - Normalized `coin.nTime` to `0` for v2+ transactions in `AddCoins()`, `CCoinsViewMemPool::GetCoin()`, and `PackageAddTransaction()`, and guarded the Protocol V3.2 `bad-tx-time` check in `CheckBlock()` to v1 transactions only
  - Moved pre-checkpoint and max-reorg-depth fork header rejection logs in `AcceptBlockHeader()` and `ContextualCheckBlockHeader()` from unconditional `LogPrintf` to `BCLog::VALIDATION` (with block hash included)
- **Staking, miner & wallet:**
  - Masked `pblock->nTime` with `nStakeTimestampMask` before `addPackageTxs()` when assembling PoS blocks and reserved `12,000` weight units for the coinstake transaction
  - Fixed `checkkernel` (`createblocktemplate=true`) on mainnet by skipping `TestBlockValidity()` and passing its masked `pos_block_time` into `CreateNewBlock()`
  - Guarded `GetMinFee()` change reduction in `wallet/spend.cpp` against zero, negative, or dust change, and restored the `nDepth < 0` filter in `AvailableCoins()` to exclude conflicted transactions
- **P2P compact blocks (PoS):**
  - Populated recent-block caches (`m_most_recent_block`, `m_most_recent_compact_block`, `m_most_recent_block_hash`, `m_most_recent_block_txs`) in `PeerManagerImpl::BlockConnected()` for validated PoS blocks (outside IBD/background chainstates) and guaranteed `BLOCK_PROOF_OF_STAKE` on `CBlockHeaderAndShortTxIDs::header.nFlags`, eliminating redundant `ReadBlockFromDisk()` calls under `cs_main` while keeping `NewPoWValidBlock()` PoW-only
  - Treated `"bad-blk-signature"` as `READ_STATUS_FAILED` in `PartiallyDownloadedBlock::FillBlock()` so mutated `vchBlockSig` compact blocks fall back to `GETDATA(MSG_BLOCK)`, and capped `cmpctblock.vchBlockSig` at 73 bytes (`READ_STATUS_INVALID`) in `InitData()`
- **Tests & fuzzing:**
  - Updated `partially_downloaded_block` fuzz harness to mark index `1` as available for PoS blocks with prefilled coinstakes
  - Updated `src/test/data/key_io_valid.json` test vectors to Blackcoin Base58 prefixes and Bech32 HRPs

## v28.4.2-pre_20261205 (2026-12-05)
- **Checkpoints & chain data:** Updated mainnet (`6132000`) and testnet (`3056000`) checkpoints, `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData` for Protocol V3.2
- **Validation:**
  - Enforced hardened checkpoints on cached invalid and new headers in `AcceptBlockHeader()` so peers on pre-V3.2 forks are disconnected and discouraged immediately during header sync
  - Enforced PoW/PoS `nBits` bounds and post-V2 stake timestamp masking in `HasValidProofOfWork()`, and validated PoS/PoW header rules against the block body
  - Fixed `PermittedDifficultyTransition()` to allow single-block PoS difficulty jumps and compact-round `posLimitV2`, eliminating header presync stalls during IBD
  - Enforced coinbase maturity and minimum fee using block time under Protocol V3.2
  - Removed Pay-to-Anchor (P2A) handling from the script interpreter and solver
- **P2P & networking hardening:**
  - Returned `BLOCK_INVALID_HEADER` on `stake-check-kernel-failed` in `CheckProofOfStake()` to discourage peers relaying invalid PoS kernels
  - Bounded the header spam filter (`m_service_headers`) memory with TTL and size-cap eviction, capped single-height header repetition (`maxAvg * 2`), and fixed `CNodeHeaders::addPoint()` replay reset
  - Scaled block download timeouts (`BLOCK_DOWNLOAD_TIMEOUT_BASE` / `BLOCK_DOWNLOAD_TIMEOUT_PER_PEER`) for 64-second block spacing
  - Limited `INV` header-sync fan-out to preferred download peers and fast-forwarded stale `HeadersSyncState` presync peers
  - Honored `MAX_MONEY` feefilter during IBD in `MaybeSendFeefilter()`
  - Removed redundant rolling-checkpoint timestamp check and unused `ProcessNetBlock` declaration
- **Indexing & tests:**
  - Fixed pre-PoSv3 `coinstatsindex` fee double-counting in `effective_subsidy` / `unclaimed_rewards` (`CustomAppend` and `ReverseBlock`), cleaned up dead `ApplyStats` code, and expanded `coinstatsindex_coinstake_awareness` unit tests
  - Fixed `TestChain100Setup` block creation (merkle root commitment and Scrypt PoW)
- **CI & packaging:** Published multi-arch Docker images to GHCR (`ghcr.io`) alongside Docker Hub (`28.4.2`), added rolling GitHub pre-release zip uploads with `SHA256SUMS`, and restricted default workflow `GITHUB_TOKEN` permissions to `contents: read`

## v28.4.1 (2026-11-27)
- **Protocol V3.2 activation:** Scheduled for **Monday, November 30, 2026 at 13:00:00 UTC** (`nProtocolV3_2Time = 1796043600`) — mandatory upgrade before activation
- Fixed transaction fee double-counting bug in `ConnectBlock()` (Protocol V3.2)
- Added block-level conservation-of-money invariant (`bad-blk-inflation`) ensuring net block emission never exceeds the block subsidy (Protocol V3.2)
- Gated unknown witness version (`v > 1`) creation and spend rejection (`bad-unknown-witness-version` and `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`) on Protocol V3.2
- Aligned `bad-tx-time` check under Protocol V3.2 across v26.2 and v28.4
- Used deterministic block timestamp in `Consensus::CheckTxInputs()` for v2+ transactions (Protocol V3.2) and next-block timestamp in mempool `PreChecks()`
- Rejected coinstake transactions at index `>= 2` in proof-of-work blocks (`CheckBlock()`)
- Required `fCheckSig` before caching `block.fChecked` in `CheckBlock()`
- Prevented signed `int64_t` overflow UB in `CAmount` additions across consensus validation (`MAX_MONEY == INT64_MAX`)
- Gated `SCRIPT_VERIFY_WITNESS` and `SCRIPT_VERIFY_TAPROOT` in `CheckProofOfStake()` on active deployments
- Aligned `tx.version` signed comparison for `nTime` serialization and `CheckBlockSignature()` `OP_RETURN` handling with v26.2
- Fixed staker 16s window phase drift (`MsUntilNextWindow()` millisecond alignment) and `search-interval` resetting to `0` on mid-slot wakeups
- Hardened staking, P2P, RPC, and Qt stability: standardized `cs_wallet -> cs_main` lock order, gated `NewPoWValidBlock()` on PoW blocks, prevented `ThreadStakeMiner` spin loop on keypool failure, guarded `StartStake`/`StopStake` with a mutex, fixed `PoSMiner`/`CreateCoinStake` tip race, stopped `BLOCK_HEADER_SYNC` instant-banning peers, evicted immature coinstake spends on reorg, hardened `checkkernel`/`burnwallet`/`optimizeutxoset`/`submitblock` RPCs, and fixed Qt `WalletModel`/`WalletWorker` data races and memory leak
- Updated mainnet `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData` to block `6119546`

## v28.4.0 (2026-09-21)
- Complete integration of Bitcoin Core 28.4.0
- Modernized build system with updated dependencies (secp256k1, leveldb, etc.)
- Header spam protection: Enhanced qtum header spam filter
- Rolling checkpoints: Enhanced qtum rolling checkpoint validation
- V2 transaction support: Proper handling of tx.version v2 
- Time handling: Migrated from `GetAdjustedTime()` to `GetAdjustedTimeSeconds()`
- COutPoint modernization: COutPoint::hash now typed as Txid
- Script validation: Enhanced P2SH and witness script handling
- Bury SegWit Deployment: start BIP-9 for Taproot deployment, July 12th
- SignKey carrier: `OP_RETURN` output with block-signing pubkey and masked timestamp (for block signing and v2 coinstake txid uniqueness)
- Input combining: Fixed COutPoint comparison (was comparing only tx hash, now full `COutPoint`)
- P2PK legacy support: Automatic upgrade of P2PK kernels to P2PKH rewards. Support SegWit v0/v1 staking.
- Staking thresholds: Reduced `GetStakeCombineThreshold` from 500 to 250 BLK
- Cache management: Automatic stake cache clearing when size grows too large
- Burn RPC modernization: Migrated to native `SendMoney` (Bitcoin Core 28.x style)
- Fee handling: Updated minimum and relay fee logic for Bitcoin Core 28.4
- OptimizeUTXO: Fixed weight checking to prevent oversized transactions
- SendMoneyToScript: Replaced with modern Bitcoin Core transaction building
- and many many more changes, and bugfixes


## v26.2.0 (2024-12-18)
- Begin signalling for SegWit activation on mainnet on June 20, 2025

## v26.2.0-beta-2 (2024-11-20)
- Activated SegWit on testnet on Sep 23, 2024
- Changed miner activation window parameters for BIP9 soft fork deployment
- Updated derivation path with the BIP44 coin type for descriptor wallets
- Abandon coinstake transactions when orphaned (Peercoin commit `f6896a4`)
- Show P2PK addresses for coinstake transactions in RPC
- Show the reward value for coinstake transactions in RPC

## v26.2.0-beta-1 (2024-08-07)
- Updated to Bitcoin Core 26.2
- Activated Segwit on regtest
- New mempool.dat format (backport of Core's PR28207)

## v26.1.0-beta-1 (2024-05-24)
- Updated to Bitcoin Core 26.1
- Create V2 transactions by default
- Disconnect from peers older than version 70015
- Increased `DUST_RELAY_TX_FEE` and `DEFAULT_MIN_RELAY_TX_FEE` to 100000
- Eliminated segfault occurring after a power outage
- Enabled V2 P2P transport by default (backport of Core's PR29347 and 29058)
- Enabled `checkkernel` RPC call
- Only delete the PID file if we created it (backport of Core's PR28946)
- Set minimum UTXO value to be used for staking to 0.1 BLK (can be overridden with `-minstakingamount` parameter)

## v26.0.0-beta-1 (2024-02-12)
- Updated to Bitcoin Core 26.0
- Fixed a bug that prevented adding more inputs in the coinstake transaction for legacy wallets
- Fixed a bug causing inability to connect to fixed seeds
- Fixed reindexing

## v25.1.0-alpha-3 (2024-01-30)
- Set mainnet hard fork date to April 24, 2024
- Use virtual transaction size in minimum fee calculation
- Fixed a bug with header syncing between More 25.1 nodes
- Fixed windows build
- Enabled flushing of orphaned stakes also on wallet start
- Enabled staking with P2WPKH inputs

## v25.1.0-alpha-2 (2023-11-24)
- Fixed a bug with segfault on wallet close when staking is enabled
- Added full support for descriptor wallets, including staking
- Added support for staking with multiple wallets simultaneously
- Removed GUI staking warnings due to incompatibility with multiple staking threads
- Enabled `staking` RPC call
- Multiple minor changes to ThreadStakeMiner() algorithm

## v25.1.0-alpha-1 (2023-10-24)
- Updated to Bitcoin Core 25.1
- Removed OpenSSL
- Implemented maximum witness size policy (Peercoin RFC-0027)
- Added `optimizeutxoset` RPC method to simplify splitting coins for efficient staking (Peercoin PR711)
- Added a GUI warning if unable to stake

## v22.1.0-alpha-2 (2023-01-24)
- Flush orphaned stakes prior to each staking attempt
- Enabled checkpoints by default
- Added rolling checkpoints checks

## v22.1.0-alpha-1 (2023-01-20)
- Updated to Bitcoin Core 22.1

## v13.2.3 (2024-05-18)
- Create V2 transactions by default
- Disconnect from peers older than version 70015
- Increased `DEFAULT_MIN_RELAY_TX_FEE` to 100000

## v13.2.2 (2024-01-24)
- Set mainnet hard fork date to April 24, 2024
- Adjusted minimum fee calculations

## v13.2.1 (2023-07-04)
- Reduced the minimum fee after a fork
- Fixed a bug in the derivation of TxTime that could potentially lead to unplanned hard forks
- Fixed a segfault issue occurring during the initial sync

## v13.2.0 (2022-11-24)
- Changed versioning (backport of Core's PR20223)
- Testnet hard fork: Removed transaction timestamp
- Testnet hard fork: Increased transaction fees and set minimum transaction fee of 0.001 BLK
- Testnet hard fork: Enabled relative timelocks (OP_CHECKSEQUENCEVERIFY, BIP62, 112 and 113)
- Enabled compact block relay protocol (BIP152)
- Added an option to donate the specified percentage of staking rewards to the dev fund (20% by default)
- Set default `MAX_OP_RETURN_RELAY` to 223
- Removed `sendfreetransactions` argument
- Get rid of `AA_EnableHighDpiScaling` warning (backport of Core's PR16254)
- Updated multiple dependencies

## v2.13.2.9 (2022-02-24)
- Updated leveldb, which should resolve the "missing UTXO" staking issue
- Updated dependencies and ported build system from Bitcoin Core 0.20+
- Updated crypto and added CRC32 for ARM64
- Updated univalue to v1.0.3
- Updated to Qt v5.12.11
- Updated to OpenSSL v1.1.1m
- Added `getstakereport` RPC call
- Added `--use-sse2` to enable SSE2
- Code cleanup (headers, names, etc)

## v2.13.2.8 (2021-02-24)
- Immediately ban clients operating on forked chains older than nMaxReorganizationDepth
- Fixed IsDust() policy to allow atomic swaps
- Updated fixed seeds for mainnet and testnet
- Updated dependencies for MacOS

## v2.13.2.7 (2020-11-24)
- Dust mitigation in mempool (by JJ12880 from Radium Core) 
- Compile on MacOS Catalina
- Cross-compile MacOS with Xcode 11.3.1
- Updated dependencies for Windows x64, Linux x64, MacOS, ARM64, ARMv7
- Sign/verify compatibility with legacy clients 
- Increased dbcache to 450MB
- Disabled stake cache for now
- Updated fixed seeds for mainnet and testnet

## v2.13.2.6 (2020-07-21)
- Fix staking memory leak (by JJ12880 from Radium Core)
- Updated fixed seeds
- Added secondary Blackcoin DNS seeder

## v2.13.2.5 (2020-04-28)
- Updated Berkeley DB to 6.2.38
- Updated OpenSSL to 1.0.2u
- Updated fixed seeds
- Changed default port on regtest to 35714

## v2.13.2.4 (2019-11-11)
- Updated fixed seeds
- Added `burn` RPC call
- Set default `MAX_OP_RETURN_RELAY` to 15000
- Removed unit selector from status bar

## v2.13.2.3 (2019-04-02)
- Updated fixed seeds
- Some small fixes and refactorings
- Fixed wrongly displayed balances in GUI and RPC
- Added header spam filter (fake stake vulnerability fix)
- Added total balance in RPC call `getwalletinfo`

## v2.13.2.2 (2019-03-13)
- Updated dependencies
- Updated fixed seeds
- Some small fixes and updates
- Fixed `walletpassphrase` RPC call (wallet now can be unlocked for staking only)
- Allowed connections from peers with protocol version 60016
- Disabled BIP 152

## v2.13.2.1 (2018-12-03)
- Updated to Bitcoin Core 0.13.2
- Some small fixes and updates from Bitcoin Core 0.14.x branch
- Fixed testnet and regtest
- Added Qt 5.9 support for cross-compile
- Added Qt support for ARMv7
- Added out-of-sync modal window (backport of Core's PR8371, PR8802, PR8805, PR8906, PR8985, PR9088, PR9461, PR9462)
- Added support for nested commands and simple value queries in RPC console (backport of Core's PR7783)
- Added `abortrescan` RPC call (backport of Core's PR10208)
- Added `reservebalance` RPC call
- Removed SegWit
- Removed replace-by-fee
- Removed address indexes
- Removed relaying of double-spends
- Removed drivechain support using OP_COUNT_ACKS
- Proof-of-stake related code optimized and refactored

## v2.12.1.1 (2018-10-01)
- Rebranded to Blackcoin More
- Some small fixes and updates from Bitcoin Core 0.13.x branch
- Added "Use available balance" button in send coins dialog (backport of Core's PR11316)
- Added a button to open the config file in a text editor (backport of Core's PR9890)
- Added `uptime` RPC call (backport of Core's PR10400)
- Removed P2P alert system (backport of Core's PR7692)
