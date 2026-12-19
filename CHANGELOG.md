# Changelog

## v28.4.2 (2026-12-20)
- **Checkpoints & chain data:**
  - Updated hardened Protocol V3.2 checkpoints, `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData` on mainnet (`6132000`) and testnet (`3056000`), and enforced hardened checkpoints in `AcceptBlockHeader()` so peers on pre-V3.2 forks are disconnected and discouraged immediately during header sync
  - Ignored invalid chains that fork below the last checkpoint in the large-work fork warning, so nodes upgraded from v28.4.1 with the pre-V3.2 fork's headers in their block index no longer warn "We do not appear to fully agree with our peers!" on every block
- **Validation & mempool:**
  - Enforced PoW/PoS `nBits` bounds and post-V2 stake timestamp masking in `HasValidProofOfWork()`, validated PoS/PoW header rules against block bodies, and fixed `PermittedDifficultyTransition()` for single-block PoS difficulty jumps and compact-rounded `posLimitV2` (eliminating IBD header presync stalls)
  - Normalized `coin.nTime` to `0` for v2+ transactions, guarded remaining `tx.nTime` reads (`CheckBlock()`, `GetMaxTransactionTime()`, `BlockAssembler`) to v1 transactions only, and enforced coinbase maturity and minimum fee using block time under Protocol V3.2
  - Moved the wall-clock `FutureDrift` check to `ContextualCheckBlockHeader()` (`BLOCK_TIME_FUTURE`), preventing honest peer bans on slight clock skew and `BLOCK_FAILED_VALID` poisoning during `-reindex-chainstate`
  - Guarded `nStakeModifier` updates in `ConnectBlock()` on `!fJustCheck` with dirty-index tracking, fixed null-tip crashes in `AutoSelectSyncCheckpoint()` / `CheckSyncCheckpoint()`, aligned rolling checkpoint depth with `nMaxReorganizationDepth` on testnet/regtest, and passed next-block time to `CTxMemPool::check()`
  - Disabled leftover RBF/TRUC checks, removed Pay-to-Anchor (P2A) and dead `SCRIPT_VERIFY_DERKEY`, and clamped `MaybeSendFeefilter()` / `-minrelaytxfee` to at least `TX_FEE_PER_KB` (`0.001 BLK/kB`)
  - Fixed strict weak ordering in `CompareTxMemPoolEntryByDescendantScore`, included `m_unbroadcast_txids` in `DynamicMemoryUsage()`, exempted `TX_CONFLICT` / `DIFFERENT_WITNESS` from reject-filter poisoning, and returned `TX_RECONSIDERABLE` for trimmed package transactions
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
  - Masked PoS block timestamps before `addPackageTxs()` with `12,000` WU coinstake reservation, applied CLI `BlockAssembler` options in `PoSMiner()`, validated `stakeCache` on reorgs, hardened `SignKey` / `checkkernel` filtering and `RestoreWallet()` BDB failure cleanup, guarded `GetMinFee()` change reduction, and excluded conflicted transactions in `AvailableCoins()`
- **RPC & indexing:**
  - Fixed `send` / `sendall` `options`, `sendmany` / `sendtoaddress` parameters, `FundTransaction()` `minconf`/`maxconf`, `getblockstats` PoS accounting, `getblocktemplate` SegWit/PoW and longpoll cutoff handling, and `checkkernel` mainnet template creation and input/cache hardening
  - Avoided redundant disk read in `getblock(verbosity=0)`, aligned `RPCResult` help schemas (`getblock`, `getblockheader`, `getdifficulty`, `getdeploymentinfo`, `getstakinginfo`, `checkkernel`, `staking`), added `.isNull()` optional-parameter guards, allowed `p2sh-segwit` in `getnewaddress`, and made `optimizeutxoset()` fail fast
  - Fixed pre-PoSv3 `coinstatsindex` fee double-counting in `effective_subsidy` / `unclaimed_rewards` (nodes upgrading from `v28.4.1` with `-coinstatsindex=1` should delete and rebuild `indexes/coinstats`)
- **Qt:**
  - Fixed `OptionsModel` `ReserveBalance` unit conversion (resolving 10^8× inflation and spurious restart prompts), restored staking-only unlock state in `UnlockContext`, fixed 32-bit overflow in `updateStakingIcon()`, included `watch_only_stake` in Overview watch-only totals, restored watch-only/external-signer send buttons, initialized `Intro` required space warning, and hid staking options under `-disablewallet`
- **CI & packaging:**
  - Updated multi-arch Docker image tags to `28.4.2` (`debian` and `minimal`) and restricted default workflow `GITHUB_TOKEN` permissions to `contents: read`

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


## v26.2.2 (2026-12-20)
### Security & Protocol Validation
- Fixed header `nFlags` vs. block `IsProofOfStake()` desync (`nLastPOWBlock` and PoS difficulty parity enforced across `ProcessNetBlock`, `ContextualCheckBlock`, `AcceptBlock`, and `ConnectBlock`; `CheckMerkleRoot` runs before `CheckBlockHeader`)
- Fixed `CheckTxInputs()` maturity and minimum-fee enforcement under Protocol V3.2 using deterministic block time
- Fixed CVE-2024-52911 (`txsdata` declared before `CCheckQueueControl` in `ConnectBlock()`)
- Normalized v2+ `coin.nTime` to `0` in `AddCoins()` and `CCoinsViewMemPool`, and guarded `tx.nTime` checks to v1 transactions (`nVersion < 2`) across validation and miner
- Guarded `nStakeModifier` persistence on `!fJustCheck` and marked `pindex` dirty on change; removed dead `fInstantBan` variable
- Moved `FutureDrift` header check to `ContextualCheckBlockHeader()` (`BLOCK_TIME_FUTURE`), null-guarded `AutoSelectSyncCheckpoint()` / `CheckSyncCheckpoint()`, and switched `AutoSelectSyncCheckpoint()` to use `nMaxReorganizationDepth`
- Completed buried-SegWit cleanup: moved `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` and `SCRIPT_VERIFY_WITNESS` into `MANDATORY_SCRIPT_VERIFY_FLAGS`, included `SCRIPT_VERIFY_TAPROOT` in `STANDARD_SCRIPT_VERIFY_FLAGS`, removed `fIncludeWitness` / `-prematurewitness`, dead `SCRIPT_VERIFY_DERKEY`, and `MAX_STANDARD_WITNESS_SIZE`, and enforced `TX_FEE_PER_KB` floor parity with `DEFAULT_MIN_RELAY_TX_FEE`
- Updated hardened checkpoints for mainnet (`6,132,000`, locking nodes onto the Protocol V3.2 chain) and testnet (`3,056,000`), along with `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData`
- Ignored invalid chains that fork below the last checkpoint in the large-work fork warning, so nodes upgraded from v26.2.1 with the pre-V3.2 fork's headers in their block index no longer warn "We do not appear to fully agree with our peers!" on every block
- Passed next-block time to `CTxMemPool::check()` from `validation.cpp`
- Fixed strict weak ordering in `CompareTxMemPoolEntryByDescendantScore`, included `m_unbroadcast_txids` in `DynamicMemoryUsage()`, and exempted `TX_CONFLICT` from reject-filter poisoning

### P2P & Networking
- Hardened PoS headers-first sync (`PRESYNC`/`REDOWNLOAD`): validated PoW/PoS `nBits` and post-V2 stake timestamp masking in `HasValidProofOfWork()`, bounded single-block PoS difficulty jumps in `PermittedDifficultyTransition()`, and regenerated `headerssync-params.py` constants for Blackcoin
- Stopped zero-penalty fake PoS block/header spam: penalized invalid PoS kernels (`BLOCK_INVALID_HEADER`), enforced hardened checkpoints on cached invalid headers, fixed `HeaderSpamFilter` peer keying/memory bounds/single-height replay/negative-arg clamping/onion isolation, and avoided double-counting on BIP-152 compact blocks
- Improved compact blocks for PoS: populated compact caches in `BlockConnected()`, capped `vchBlockSig` size, and fell back to `GETDATA` on mutated/non-canonical block signatures
- Scaled block download timeouts for 64s block spacing, limited `INV` header-sync fan-out, fast-forwarded stale presync peers, dropped legacy `OLD_VERSION` (70015) compatibility, restored `NODE_WITNESS` in `GetDesirableServiceFlags()`, and re-enabled pre-SegWit peer rejection in `FetchBlock()`

### Wallet & Staking
- Hardened staking-only wallet unlock across `FillPSBT()`, `walletpassphrase`, `newkeypool`, and `listdescriptors`, and fixed multi-wallet/RPC staking data races
- Masked PoS block time before mempool transaction selection in `CreateNewBlock()` and reserved coinstake weight headroom (`+12,000`)
- Checked `SignTransaction()` return value in `CreateCoinStake()`, guarded change reduction against negative/dust outputs, and skipped conflicted transactions (`nDepth < 0`) in `AvailableCoins()`
- Backported safe failure cleanup for wallet dump, restore, and migration plus BDB `Files()` safety check (`#34370`)
- Fixed P2PK solving, PSBT, and `pk()` signing in descriptor wallets, Base58Check address decoding when matching Bech32 HRP prefix, negative `-donatetodevfund` clamping, `-minstakingamount`/`-reservebalance` arg/help formatting, and `-paytxfee` high-fee warning
- Rejected unsupported Bech32/Bech32m witness versions (`v2–v16`) and non-32-byte `v1` programs in `DecodeDestination()` (preventing `validateaddress` false positives and stuck wallet sends to incompatible fork addresses while preserving historical display), fell back to `raw(...)` descriptors in `InferScript()`, guarded address-book load/write against invalid destinations, and added `TransactionChangeType()` fallback for descriptor wallets without legacy keys
- Replaced uncaught `std::stoi` with `GetIntArg` for `-txversion`

### RPC & Qt GUI
- **Breaking:** Removed `-rpcserialversion` for v28.4.2 parity — RPC, REST, ZMQ, and `checkkernel` now always include witness data; any config or CLI option specifying `-rpcserialversion` (`0` or `1`) will fail startup
- Fixed `checkkernel` on mainnet (`test_block_validity = false`, masked `pos_block_time`, safe 20-byte key-hash derivation), `getblocktemplate` stale `fPreSegWit` / `wtxid` handling, `submitblock` PoS `nFlags` + `cs_main` lock, `optimizeutxoset` (`amount <= 0`, `max_vsize`, empty-output guards), and `getblockstats` PoS accounting
- Fixed RPC parameter indices/CLI conversions (`send`, `sendall`, `sendtoaddress`, `FundTransaction` `minconf`/`maxconf`), added `.isNull()` checks on optional Blackcoin RPC params, fixed `staking(true)` error handling when `!CanStake()`, and enabled post-Taproot `bech32m` addresses, `tr()` descriptor imports, and Qt Receive Bech32m in descriptor wallets (matching v28.4.2 while keeping `LEGACY` default)
- Aligned `RPCResult` schemas for `getdifficulty`, `getdeploymentinfo`, `getblock`, `getstakinginfo`, `checkkernel`, and `staking`
- Fixed Qt `ReserveBalance` unit conversion & QSettings migration, `BitcoinGUI::updateStakingIcon` 32-bit overflow, `OverviewPage` `watch_only_stake` total, `SendCoinsDialog` watch-only button, `Intro` required-space initialization, and hiding staking options when `-disablewallet` is set

## v26.2.1 (2026-11-27)
- **Protocol V3.2 activation:** Scheduled for **Monday, November 30, 2026 at 13:00:00 UTC** (`nProtocolV3_2Time = 1796043600`) — mandatory upgrade before activation
- Fixed transaction fee double-counting bug in `ConnectBlock()` (Protocol V3.2)
- Added block-level conservation-of-money invariant (`bad-blk-inflation`) ensuring net block emission never exceeds the block subsidy (Protocol V3.2)
- Blocked creation and spending of unknown witness versions (`v > 1`) under Protocol V3.2 (`bad-unknown-witness-version` and `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`), and rejected `WITNESS_UNKNOWN` in mempool standardness
- Aligned `bad-tx-time` check under Protocol V3.2 across v26.2 and v28.4
- Used deterministic block timestamp in `Consensus::CheckTxInputs()` for v2+ transactions (Protocol V3.2) and next-block timestamp in mempool `PreChecks()`
- Rejected coinstake transactions at index `>= 2` in proof-of-work blocks (`CheckBlock()`)
- Required `fCheckSig` before caching `block.fChecked` in `CheckBlock()`
- Prevented signed `int64_t` overflow UB in `CAmount` additions across consensus validation (`MAX_MONEY == INT64_MAX`)
- Backported deployment-gated `CheckProofOfStake()` script verification (`P2SH` + SegWit/Taproot when active)
- Hardened PoS relay and reorg handling: gated `NewPoWValidBlock()` on PoW blocks, evicted immature coinstake spends in `MaybeUpdateMempoolForReorg()`, and fixed the PoS coinstake check in `ProcessNetBlock()`
- Buried SegWit deployment (`SegwitHeight`), added BIP-9 Taproot deployment parameters, and updated checkpoints, DNS seeds, `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData`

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
