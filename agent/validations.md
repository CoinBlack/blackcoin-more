# Blackcoin More v28.4.2 — Validation Architecture

All validation checks traced directly from the Blackcoin More `v28.4.2` source code (including Protocol V3.2, `nProtocolV3_2Time = 1796043600` / `2026-11-30 13:00:00 UTC`).

---

## 1. Transaction Validation (`CheckTransaction` in `src/consensus/tx_check.cpp`)

Context-free checks applied to every transaction.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `vin` is not empty | `bad-txns-vin-empty` | 14 |
| 2 | `vout` is not empty | `bad-txns-vout-empty` | 16 |
| 3 | Non-witness serialized size × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT` | `bad-txns-oversize` | 19 |
| 4 | Empty outputs (`txout.IsEmpty()`) forbidden unless tx is coinbase or coinstake | `bad-txns-vout-empty` | 27 |
| 5 | Each `txout.nValue` ≥ 0 | `bad-txns-vout-negative` | 29 |
| 6 | Each `txout.nValue` ≤ `MAX_MONEY` (`INT64_MAX` in Blackcoin) | `bad-txns-vout-toolarge` | 31 |
| 7 | Cumulative sum of all output values ≤ `MAX_MONEY` (overflow-safe pre-addition check: `txout.nValue <= MAX_MONEY - nValueOut`) | `bad-txns-txouttotal-toolarge` | 34 |
| 8 | No duplicate inputs (same `COutPoint`, CVE-2018-17144) | `bad-txns-inputs-duplicate` | 46 |
| 9 | If coinbase: `scriptSig` size must be 2–100 bytes | `bad-cb-length` | 52 |
| 10 | If non-coinbase: no input may have a null `prevout` | `bad-txns-prevout-null` | 58 |

---

## 2. Block Header Validation & Acceptance (`src/validation.cpp`)

### A. Context-Free Header Checks (`CheckBlockHeader` at `src/validation.cpp:3968`)

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `nVersion` ≥ 7 if `IsProtocolV2(block.GetBlockTime())` | `bad-version` | 3971 |
| 2 | PoW hash (`GetPoWHash()` — scrypt) satisfies `nBits` target (`fCheckPOW` — PoW blocks only) | `high-hash` | 3975 |

**Blackcoin note on `FutureDrift` (`src/validation.cpp:145–158`):** Returns `nTime + 15` seconds under Protocol V2+, or `nTime + 10 minutes` pre-V2. When `fPowNoRetargeting && height <= nLastPOWBlock` (regtest), it returns `nTime + 24 hours`. Enforced in `ContextualCheckBlockHeader()` (`4340–4342`) with `BLOCK_TIME_FUTURE`, keeping `CheckBlockHeader()` free of wall-clock checks.

**Blackcoin note on block hashing (`src/primitives/block.cpp:14-26`):** `GetPoWHash()` always uses `scrypt_1024_1_1_256`. For `nVersion > 6`, `GetHash()` uses SHA-256d; for `nVersion <= 6`, `GetHash()` returns `GetPoWHash()`.

### B. Header-Sync Pre-Validation (`HasValidProofOfWork` at `src/validation.cpp:4206`)

Applied to incoming header batches during header sync:
- **PoS-flagged headers (`header.nFlags & BLOCK_PROOF_OF_STAKE`):** Enforces `(header.GetBlockTime() & nStakeTimestampMask) == 0` under Protocol V2+ (`4211`), and checks that compact `nBits` decodes to a non-negative, non-overflow, non-zero target ≤ `max(posLimit, powLimit)` (`4215–4219`).
- **PoW headers:** Runs `CheckProofOfWork(header.GetPoWHash(), header.nBits, ...)` (`4221`).

### C. Header Acceptance Gates (`AcceptBlockHeader` at `src/validation.cpp:4447`)

Before and around calling `CheckBlockHeader` and `ContextualCheckBlockHeader`:

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | Cached invalid header at or below last hardened checkpoint | `bad-fork-hardened-checkpoint` / `bad-fork-prior-to-checkpoint` | 4466 |
| 2 | Cached invalid header above last hardened checkpoint | `duplicate` (`BLOCK_CACHED_INVALID`) | 4473 |
| 3 | New header whose known parent puts `nHeight` ≤ last hardened checkpoint (checked before rolling timestamp guard) | `bad-fork-hardened-checkpoint` / `bad-fork-prior-to-checkpoint` | 4483 |
| 4 | Rolling sync-checkpoint timestamp guard for off-tip headers: `block.GetBlockTime() >= AutoSelectSyncCheckpoint(tip)->nTime` | `older-than-checkpoint` | 4498 |
| 5 | `CheckBlockHeader()` passes (`fCheckPOW = !fProofOfStake`) | *(propagated)* | 4502 |
| 6 | Previous block exists in `m_block_index` | `prev-blk-not-found` | 4513 |
| 7 | Previous block is not marked invalid (`BLOCK_FAILED_MASK`) | `bad-prevblk` | 4518 |
| 8 | `ContextualCheckBlockHeader()` passes | *(propagated)* | 4520 |

---

## 3. Contextual Header Validation (`ContextualCheckBlockHeader` in `src/validation.cpp:4275`)

Contextual checks that depend on `pindexPrev` and the active chain.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `nBits` == `GetNextTargetRequired(pindexPrev, ..., fProofOfStake)` | `bad-diffbits` | 4284 |
| 2 | Fork depth (`chain.Height() - nHeight`) < `nMaxReorganizationDepth` (500 mainnet/testnet/signet; 50 regtest) | `older-than-maxreorg-depth` | 4288 |
| 3 | If `nHeight > nLastPOWBlock` (10,000 on mainnet): block must be PoS (`fProofOfStake`) | `reject-pow` | 4294 |
| 4 | If `nHeight > nLastPOWBlock`: `CheckStakeBlockTimestamp(block.GetBlockTime())` passes | `bad-pos-time` | 4298 |
| 5 | If checkpoints enabled: `nHeight >= pcheckpoint->nHeight` (no fork older than last hardened checkpoint) | `bad-fork-prior-to-checkpoint` | 4307 |
| 6 | If checkpoints enabled: hardened checkpoint hash matches (`CheckHardened`) | `bad-fork-hardened-checkpoint` | 4311 |
| 7 | Synchronized (rolling) checkpoint passes (`CheckSyncCheckpoint`: `nHeight > AutoSelectSyncCheckpoint(tip)->nHeight`) | `bad-fork-prior-to-synch-checkpoint` | 4318 |
| 8 | Block timestamp > `pindexPrev->GetMedianTimePast()` | `time-too-old` | 4322 |
| 9 | If `enforce_BIP94`: first block of difficulty period has `block.GetBlockTime() >= pindexPrev->GetBlockTime() - MAX_TIMEWARP` | `time-timewarp-attack` | 4331 |
| 10 | Block timestamp ≤ `FutureDrift(chain, GetAdjustedTimeSeconds())` (`+15s` V2+, `+10m` pre-V2, `+24h` regtest; returns `BLOCK_TIME_FUTURE`) | `time-too-new` | 4340 |

**Blackcoin note on MTP (`src/chain.h:312`):** Since Protocol V2, `GetMedianTimePast()` returns `GetBlockTime()` (the exact previous block timestamp), NOT the median of 11 blocks. This enforces strictly monotonically increasing block timestamps.

**Blackcoin note on timestamps (`src/pos.cpp:44–57`):** `CheckStakeBlockTimestamp(nTimeBlock)` calls `CheckCoinStakeTimestamp(nTimeBlock, nTimeBlock)`. Under Protocol V2+, this requires `(nTimeBlock == nTimeTx) && ((nTimeTx & nStakeTimestampMask) == 0)`. Since `nStakeTimestampMask = 0xf` (15), PoS block timestamps must be multiples of 16 seconds.

**Blackcoin note on rolling checkpoints (`src/node/blockstorage.cpp:455–475`):** `AutoSelectSyncCheckpoint` walks back `nCoinbaseMaturity` blocks from the active tip (500 on mainnet, 10 on testnet/signet/regtest). `CheckSyncCheckpoint` rejects any non-genesis block at height ≤ that sync checkpoint.

**Blackcoin note on difficulty adjustment (`src/pow.cpp:54–97`):** Difficulty is recalculated **every block** on separate PoW and PoS tracks (`GetLastBlockIndex` walks back to the previous block of the same type). `CalculateNextTargetRequired` uses an exponential moving average:
`bnNew *= ((nInterval - 1) * nTargetSpacing + 2 * nActualSpacing) / ((nInterval + 1) * nTargetSpacing)`
where `nTargetTimespan = 960s` (16 minutes), `nTargetSpacing = 64s` (60s in V1), and `nInterval = 960 / 64 = 15`. Negative `nActualSpacing` is clamped to `nTargetSpacing` (Protocol V1 retarget fix, `pow.cpp:68`), and `nActualSpacing > 10 * nTargetSpacing` is clamped to `10 * nTargetSpacing` (Protocol V3+, `pow.cpp:70`).

**Blackcoin note on `PermittedDifficultyTransition` (`src/pow.cpp:101–131`):** Active during PRESYNC for pure-PoS heights (`height > nLastPOWBlock + 1`, skipped when `fPoSNoRetargeting` is true or during mixed PoW/PoS eras, which includes testnet/signet/regtest where `nLastPOWBlock = 0x7fffffff`). On mainnet (`height > 10001`), it rejects negative/overflow/zero targets and `new_target > posLimit`, and bounds single-block difficulty increases to prevent forged-work PRESYNC chains:
- When `old_target <= posLimitV2` (Protocol V2/V3): requires `new_target >= 0.75 * old_target` (safe margin below the exact `14/16 = 0.875` minimum).
- When `old_target > posLimitV2` (Protocol V1): requires `new_target >= min(old_target / 8, posLimitV2)` to accommodate pre-V1-fix drops and the V1→V2 transition block (`319002`).

**BIP94 status:** `enforce_BIP94 = false` on **all** networks in `src/kernel/chainparams.cpp` (mainnet `:116`, testnet `:236`, testnet4 `:343`, signet `:482`, regtest `:566`). The `MAX_TIMEWARP = 600` (`src/consensus/consensus.h:33`) check at `validation.cpp:4327–4335` and the period-baseline calculation at `pow.cpp:78–87` exist in the codebase but are inactive everywhere.

---

## 4. Block Validation (`CheckBlock` in `src/validation.cpp:4063`)

Context-free checks on the full block (header + transactions). If `block.fChecked` is already `true`, returns immediately (`4067`).

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `CheckMerkleRoot()` passes: Merkle root matches AND no Merkle tree malleability (CVE-2012-2459). Runs **before** header checks so a mutated body cannot mark a valid PoS header as `BLOCK_FAILED_VALID` | `bad-txnmrklroot` / `bad-txns-duplicate` | 4072 |
| 2 | `CheckBlockHeader()` passes (PoW checked only when `fCheckPOW && block.IsProofOfWork()`) | *(propagated)* | 4078 |
| 3 | **Signet only:** `CheckSignetBlockSolution()` passes (when `signet_blocks && fCheckPOW`) | `bad-signet-blksig` | 4082 |
| 4 | Block not empty, tx count × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT`, non-witness serialized size × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT` | `bad-blk-length` | 4093 |
| 5 | `vtx[0]` is coinbase | `bad-cb-missing` | 4097 |
| 6 | No other tx (`i >= 1`) is a coinbase | `bad-cb-multiple` | 4099 |
| 7 | Coinbase timestamp: `block.GetBlockTime() <= FutureDrift(..., vtx[0]->nTime ? vtx[0]->nTime : block.GetBlockTime())` | `bad-cb-time` | 4104 |
| 8 | **PoS only:** Coinstake timestamp: `CheckCoinStakeTimestamp(block.GetBlockTime(), vtx[1]->nTime ? vtx[1]->nTime : block.GetBlockTime())` | `bad-cs-time` | 4108 |
| 9 | **PoS only, no SegWit commitment:** coinbase has exactly 1 output and `vout[0].IsEmpty()` | `bad-cb-not-empty` | 4115 |
| 10 | **PoS only, with SegWit commitment:** coinbase has exactly 2 outputs, `vout[0].IsEmpty()`, and `vout[1].nValue == 0` | `bad-cb-not-empty` | 4118 |
| 11 | **PoS only:** `vtx.size() >= 2` and `vtx[1]->IsCoinStake()` | `bad-cs-missing` | 4123 |
| 12 | **All blocks (PoS and PoW):** No tx at index `i >= 2` is a coinstake | `bad-cs-multiple` | 4128 |
| 13 | `fCheckSig && CheckBlockSignature()` passes (see below) | `bad-blk-signature` | 4133 |
| 14 | `CheckTransaction()` passes for every tx | *(propagated)* | 4140 |
| 15 | **Protocol V3.2, v1 txs only (`static_cast<int32_t>(tx->version) < 2`):** if `tx->nTime != 0`, `block.GetBlockTime() >= tx->nTime` | `bad-tx-time` | 4149 |
| 16 | Legacy SigOps × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_SIGOPS_COST` | `bad-blk-sigops` | 4157 |

**Note on `fChecked` caching (`4161`):** `block.fChecked` is only set to `true` when `fCheckPOW && fCheckMerkleRoot && fCheckSig` are all `true`, preventing partial callers (e.g., `submitblock`) from caching a block without verifying `CheckBlockSignature()`.

### `CheckCanonicalBlockSignature` (`src/validation.cpp:4795, 4885–4908`) & `CheckBlockSignature` (`src/validation.cpp:3928`)

Before `CheckBlock()`, `ProcessNewBlock()` (`4795`) and P2P block receipt (`src/net_processing.cpp:1929`) call `CheckCanonicalBlockSignature()` (`4894–4908`, helper `IsCanonicalBlockSignature()` at `4885–4892`; `PartiallyDownloadedBlock::FillBlock()` at `src/blockencodings.cpp:240` also calls the `const CBlock&` overload so non-canonical compact-block signatures fall back to `GETDATA`):
- **PoW:** `vchBlockSig` must be empty.
- **PoS:** `vchBlockSig` must satisfy both strict DER (`IsDERSignature`) and low-S (`IsLowDERSignature`) without hashtype byte (`haveHashType = false`). Failure sets `BLOCK_INVALID_HEADER` (`bad-signature-encoding`). *(Not called inside `CheckBlock()`, `TestBlockValidity()`, or `ConnectBlock()`.)*

Inside `CheckBlock()`, `CheckBlockSignature()` checks cryptographic validity (using `CPubKey::Verify()`, which uses lax DER parsing and normalizes S):

| Block type | Rule |
|---|---|
| **PoW** | `vchBlockSig` must be **empty** (`3930–3931`) |
| **PoS** | `vchBlockSig` must be **non-empty** (`3933–3934`) |
| **PoS with P2PK `vout[1]`** | Extract pubkey from `vout[1]` via `Solver()`, verify `CPubKey(vchPubKey).Verify(block.GetHash(), vchBlockSig)` (`3940–3943`) |
| **PoS with `OP_RETURN` `vout[1]`** | Used for SegWit / Taproot / non-P2PK coinstakes (handled in the `else` branch for `v26.2` parity): read first push after `OP_RETURN`, verify `IsCompressedOrUncompressedPubKey()`, verify `CPubKey.Verify(block.GetHash(), vchBlockSig)` (`3944–3963`) |

---

## 5. Contextual Block Validation (`ContextualCheckBlock` in `src/validation.cpp:4353`)

Contextual checks on the full block before writing to disk or connecting to the UTXO set.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | Body-derived PoS/PoW target check (`pindexPrev != nullptr`): `block.nBits == GetNextTargetRequired(pindexPrev, ..., block.IsProofOfStake())` | `bad-diffbits` | 4362 |
| 2 | Body-derived PoW cutoff (`nHeight > nLastPOWBlock`): `block.IsProofOfStake()` must be true | `reject-pow` | 4366 |
| 3 | Body-derived PoS timestamp (`nHeight > nLastPOWBlock`): `CheckStakeBlockTimestamp(block.GetBlockTime())` | `bad-pos-time` | 4370 |
| 4 | All transactions are final: `IsFinalTx(tx, nHeight, nLockTimeCutoff)` | `bad-txns-nonfinal` | 4389 |
| 5 | Coinbase `scriptSig` starts with serialized block height (BIP34 — always active) | `bad-cb-height` | 4398 |
| 6 | `CheckWitnessMalleation()` (`4015`): if SegWit active and witness commitment exists, coinbase witness stack must be 1 item of 32 bytes and witness Merkle root must match commitment | `bad-witness-nonce-size` / `bad-witness-merkle-match` | 4412 |
| 7 | `CheckWitnessMalleation()` (`4015`): if SegWit not active (or no commitment), no transaction may contain witness data | `unexpected-witness` | 4412 |
| 8 | Full block weight (`GetBlockWeight(block)`) ≤ `MAX_BLOCK_WEIGHT` | `bad-blk-weight` | 4422 |
| 9 | **Protocol V3.2:** No output in any transaction may be a witness program with `witness_version > 1` (only v0 SegWit and v1 Taproot allowed) | `bad-unknown-witness-version` | 4437 |

**Why checks #1–#3 repeat header checks:** `CBlockHeader::nFlags` is not covered by the block hash, so `ContextualCheckBlock` re-validates difficulty, PoW cutoff, and PoS timestamp against `block.IsProofOfStake()` from the actual block body. `AcceptBlock` (`src/validation.cpp:4726`) then reconciles `pindex->nFlags` with the validated body.

**Blackcoin note on MTP cutoff (`4374–4382`):** `nLockTimeCutoff` uses `pindexPrev->GetMedianTimePast()` when BIP113 (`DEPLOYMENT_CSV`) is active, and `block.GetBlockTime()` otherwise. Because Blackcoin's MTP returns the exact previous block timestamp under Protocol V2+, time-based `nLockTime` evaluates against `pindexPrev->GetBlockTime()`.

---

## 6. Coinbase vs. Coinstake Structural Definitions

Defined in `src/primitives/transaction.h:377–386` and `src/primitives/block.h:132–140`.

| Property | `IsCoinBase()` (`transaction.h:377`) | `IsCoinStake()` (`transaction.h:382`) |
|---|---|---|
| Input count | Exactly 1 | ≥ 1 |
| `vin[0].prevout` | Must be null (all zeros) | Must NOT be null (real UTXO) |
| Output count | Any | ≥ 2 |
| `vout[0]` | No constraint | Must be empty (`nValue == 0 && scriptPubKey.empty()`) |

A block is classified as Proof-of-Stake (`CBlock::IsProofOfStake()`) iff `vtx.size() > 1 && vtx[1]->IsCoinStake()`.

---

## 7. Input Validation (`Consensus::CheckTxInputs` in `src/consensus/tx_verify.cpp:165`)

Called from `ConnectBlock` for every non-coinbase transaction (passing `pindex->GetBlockTime()` under Protocol V3.2, `0` pre-V3.2) and from `MemPoolAccept::PreChecks` (passing `max(tip->GetBlockTime() + 1, GetAdjustedTimeSeconds())`, `validation.cpp:918–920`).

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | All inputs exist and are unspent in the UTXO set (`inputs.HaveInputs(tx)`) | `bad-txns-inputs-missingorspent` | 168 |
| 2 | If prev output is coinbase or coinstake: must be matured (`nSpendHeight - coin.nHeight >= nMaturity`). `nMaturity` is `nCoinbaseMaturity` (500 mainnet; 10 testnet/signet/regtest) when `is_v3_2 \|\| IsProtocolV3_1(nTimeTx)`, and `0` for pre-V3.1 historical replay | `bad-txns-premature-spend-of-coinbase` | 196 |
| 3 | Each input's coin timestamp ≤ transaction timestamp (`coin.nTime <= nTimeTx`) | `bad-txns-time-earlier-than-input` | 203 |
| 4 | All input values in `MoneyRange` and overflow-safe cumulative sum (`coin.out.nValue <= MAX_MONEY - nValueIn`) | `bad-txns-inputvalues-outofrange` | 207 |
| 5 | **Non-coinstake only:** `nValueIn >= tx.GetValueOut()` | `bad-txns-in-belowout` | 216 |
| 6 | **Non-coinstake only:** `txfee_aux = nValueIn - value_out` is in `MoneyRange` | `bad-txns-fee-outofrange` | 223 |
| 7 | **Non-coinstake only (Protocol V3.1+):** `txfee_aux >= GetMinFee(tx, nRuleTime)` | `bad-txns-fee-not-enough` | 228 |

**Blackcoin note on `nTimeTx` & `nRuleTime` (`tx_verify.cpp:177–187`):**
- `v2+` transactions (`static_cast<int32_t>(tx.version) >= 2`) do not serialize `nTime`. When `tx.nTime == 0`, `nTimeTx` uses the caller-provided deterministic `nBlockTime` when non-zero (Protocol V3.2 blocks and `MemPoolAccept`), falling back to `GetAdjustedTimeSeconds()` only when `nBlockTime == 0` (pre-V3.2 `ConnectBlock` / default callers).
- `nRuleTime` is `nBlockTime` under Protocol V3.2 (`nBlockTime && IsProtocolV3_2(nBlockTime)`), and `nTimeTx` otherwise.
- `AddCoins()` (`src/coins.cpp:128`) normalizes `coin.nTime = 0` for all `v2+` transactions so UTXOs are identical across peers regardless of local clock.

**Blackcoin note on `GetMinFee` (`tx_verify.cpp:238–261`, `src/validation.h:78–80`):**
- Uses `GetVirtualTransactionSize(tx)` (`vsize`).
- Under Protocol V3.1+: `TX_FEE_PER_KB` (`100,000` sat = `0.001 BLK/kvB`), with a flat floor of `MIN_TX_FEE` (`10,000` sat = `0.0001 BLK`) when `vsize <= 100`.
- For coinstakes, outputs may exceed inputs (net gain is the stake reward) and fee checks are skipped here.

---

## 8. Execution Validation (`ConnectBlock` in `src/validation.cpp:2473`)

Final step: validates against the UTXO set and applies the block.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | If checkpoints enabled: re-check hardened checkpoint (`CheckHardened`) | `bad-fork-hardened-checkpoint` | 2488 |
| 2 | `CheckBlock()` passes (re-run inside `ConnectBlock`; `BLOCK_MUTATED` triggers fatal disk-corruption error) | *(propagated)* | 2505 |
| 3 | Defense-in-depth PoW cutoff (`nHeight > nLastPOWBlock && block.IsProofOfWork()`) | `reject-pow` | 2521 |
| 4 | Header/body PoS parity (`!fJustCheck && pindex->IsProofOfStake() != block.IsProofOfStake()`) | `bad-block-type-mismatch` | 2525 |
| 5 | **PoS (Protocol V3+):** `CheckProofOfStake()` passes (with `vtx[1]->nTime ? vtx[1]->nTime : block.nTime`) | *(propagated)* | 2536 |
| 6 | BIP30: no existing unspent outputs with same txid (always active in Blackcoin) | `bad-txns-BIP30` | 2594 |
| 7 | `Consensus::CheckTxInputs()` passes for every non-coinbase tx (passes `pindex->GetBlockTime()` under V3.2, `0` pre-V3.2) | *(propagated)* | 2645 |
| 8 | Accumulated fees remain in `MoneyRange` (`!MoneyRange(txfee) \|\| txfee > MAX_MONEY - nFees`) | `bad-txns-accumulated-fee-outofrange` | 2653 |
| 9 | BIP68 sequence locks satisfied (`SequenceLocks`, enforced when `DEPLOYMENT_CSV` is active) | `bad-txns-nonfinal` | 2667 |
| 10 | Cumulative `GetTransactionSigOpCost()` (legacy + P2SH + witness) ≤ `MAX_BLOCK_SIGOPS_COST` | `bad-blk-sigops` | 2678 |
| 11 | Script verification (`CheckInputScripts` + parallel `control.Wait()`) passes for all non-coinbase txs (unless skipped under `defaultAssumeValid`) | *(tx reject reason)* / `block-validation-failed` | 2699, 2766 |
| 12 | **PoW:** `nFees <= MAX_MONEY - subsidy` (`bad-txns-accumulated-fee-outofrange`) and `vtx[0]->GetValueOut() <= nFees + subsidy` | `bad-cb-amount` | 2733, 2737 |
| 13 | **PoS (Protocol V3+):** `nFees <= MAX_MONEY - subsidy` (`bad-txns-accumulated-fee-outofrange`) and `nActualStakeReward <= nFees + subsidy` | `bad-cs-amount` | 2746, 2750 |
| 14 | **Protocol V3.2:** Block-wide conservation-of-money invariant: `total_block_out <= total_block_in + subsidy` (`arith_uint256`, independent of `nFees` / `IsCoinStake`) | `bad-blk-inflation` | 2760 |
| 15 | Stake modifier computed: `ComputeStakeModifier(pindex->pprev, kernel_or_blockhash)` | *(stored, no reject)* | 2779 |

**Blackcoin note on block subsidy (`src/validation.cpp:1968–1985`):**
- PoW: `GetProofOfWorkSubsidy()` = `10,000 BLK`
- PoS: `GetProofOfStakeSubsidy()` = `1.5 BLK` (`COIN * 3 / 2`)

**Blackcoin note on fee & reward accounting (`2653–2694`, `2743–2764`):**
- `nActualStakeReward = tx.GetValueOut() - view.GetValueIn(tx)` for the coinstake.
- Pre-Protocol V3.2, a historical legacy branch (`2687–2694`) added non-coinstake transaction fees a second time; this branch is kept **only** for pre-V3.2 historical IBD replay and is disabled under Protocol V3.2.
- Under Protocol V3.2, `nFees` is counted exactly once, AND check #14 (`bad-blk-inflation`) enforces the independent block-wide invariant that total block outputs can never exceed total block inputs plus the block subsidy.

### Script Verification Flags (`GetBlockScriptFlags` in `src/validation.cpp:2407`)

| Activation gate | Script flags added | Line |
|---|---|---|
| Always active (unless overridden in `script_flag_exceptions`) | `SCRIPT_VERIFY_P2SH \| SCRIPT_VERIFY_DERSIG \| SCRIPT_VERIFY_LOW_S` *(dead `SCRIPT_VERIFY_DERKEY` flag removed — see §11.2)* | 2426 |
| `DEPLOYMENT_SEGWIT` active (and `P2SH` set) | `SCRIPT_VERIFY_WITNESS` | 2436 |
| `IsProtocolV3(blockTime)` | `SCRIPT_VERIFY_CHECKLOCKTIMEVERIFY \| SCRIPT_VERIFY_NULLDUMMY` | 2441–2442 |
| `DEPLOYMENT_CSV` active | `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` | 2447 |
| `DEPLOYMENT_TAPROOT` active | `SCRIPT_VERIFY_TAPROOT` | 2452 |
| `IsProtocolV3_2(blockTime)` | `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` *(rejects spending `v > 1` and non-32-byte/P2SH `v1`; see §11.3 for pre-Taproot 32-byte native `v1`)* | 2463 |

---

## 9. Proof-of-Stake Kernel Validation (`CheckProofOfStake` in `src/pos.cpp:131`)

Called from `ConnectBlock` for PoS blocks under Protocol V3+. Requires the UTXO set.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | Transaction is a coinstake (`tx.IsCoinStake()`) | *(logged error, returns `false`)* | 133 |
| 2 | Kernel input (`vin[0].prevout`) exists in `CCoinsViewCache` | `stake-prevout-not-exist` | 143 |
| 3 | Kernel coin maturity: `(pindexPrev->nHeight + 1) - coinPrev.nHeight >= nCoinbaseMaturity` | `stake-prevout-not-mature` | 148 |
| 4 | Block at `coinPrev.nHeight` loaded via `pindexPrev->GetAncestor(coinPrev.nHeight)` | `stake-prevout-not-loaded` | 152 |
| 5 | All coinstake `vin` spent outputs exist in `CCoinsViewCache` (collected into `PrecomputedTransactionData` for SegWit/Taproot sighash) | `stake-prevout-not-exist` | 163 |
| 6 | `VerifyScript()` passes on coinstake input 0 using deployment-gated flags (`SCRIPT_VERIFY_P2SH`, plus `SCRIPT_VERIFY_WITNESS` when SegWit active and `SCRIPT_VERIFY_TAPROOT` when Taproot active) | `stake-verify-signature-failed` | 185 |
| 7 | `CheckStakeKernelHash()` (`pos.cpp:78`) passes: `nTimeTx >= blockFromTime`, `prevoutValue != 0`, and `hash(nStakeModifier \|\| blockFromTime \|\| prevout.hash \|\| prevout.n \|\| nTimeTx) <= bnTarget * prevoutValue` | `stake-check-kernel-failed` | 191 |

**Blackcoin note on `blockFromTime` (`pos.cpp:191`):** Passed as `coinPrev.nTime ? coinPrev.nTime : blockFrom->nTime`. Legacy v1 UTXOs carry a non-zero `coinPrev.nTime`; v2+ UTXOs have `coinPrev.nTime == 0` (normalized by `AddCoins`) and deterministically use the birth block's timestamp `blockFrom->nTime`.

**Blackcoin note on kernel hash (`pos.cpp:78–128`):** The target is weight-proportional (`bnTarget *= arith_uint256(prevoutValue)`), so the probability of finding a valid kernel scales linearly with the staked UTXO's value. The check fails when `UintToArith256(hashProofOfStake) > bnTarget` (`116`).

---

## 10. Identified Overlaps & Defense-in-Depth Validations

To fail fast without wasting UTXO/script work and to close edge cases across `-reindex-chainstate` or spoofed headers, the codebase intentionally checks several rules at multiple stages.

### A. Size & Weight Limits
1. **Transaction Level (`CheckTransaction`):** Non-witness serialized tx size × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT`.
2. **Block Level (`CheckBlock`):** Block tx count × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT` and non-witness block size × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT`.
3. **Contextual Block Level (`ContextualCheckBlock`):** Full block weight (`GetBlockWeight(block)`) including witness data ≤ `MAX_BLOCK_WEIGHT`.

### B. SigOps Validation
1. **Context-Free (`CheckBlock`):** Counts legacy SigOps × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_SIGOPS_COST`.
2. **Contextual (`ConnectBlock`):** Recalculates legacy + P2SH + witness SigOps using UTXO inputs (`GetTransactionSigOpCost`), enforcing `MAX_BLOCK_SIGOPS_COST` again.

### C. Merkle Tree Malleability
1. **Transaction Tree (`CheckMerkleRoot`):** Rejects repeating transaction hash sequences that yield the same Merkle root (CVE-2012-2459).
2. **Witness Tree (`CheckWitnessMalleation`):** Skips the witness-tree malleation flag (`mutated = nullptr`) because transaction-tree malleability is already blocked in `CheckMerkleRoot`.

### D. Time & Sequence Constraints
1. **Future Drift:** Header time ≤ `FutureDrift(chain, now)` (`ContextualCheckBlockHeader`, `BLOCK_TIME_FUTURE`) and block time ≤ `FutureDrift(chainstate, coinbase.nTime)` (`CheckBlock`, falling back to `block.nTime` for v2+ coinbases).
2. **Transaction Pacing (`CheckBlock`):** Under Protocol V3.2, `v1` transactions with non-zero `nTime` must satisfy `block.nTime >= tx.nTime` (`v2+` transactions do not serialize `nTime`).
3. **Input Pacing (`CheckTxInputs`):** Every spent UTXO must satisfy `coin.nTime <= nTimeTx` (with `coin.nTime = 0` for v2+ UTXOs and deterministic `nBlockTime` under Protocol V3.2).
4. **Coinstake Alignment:** PoS blocks require `block.nTime == coinstake.nTime` (falling back to `block.nTime` for v2+ coinstakes) and `(nTime & 0xf) == 0` (Protocol V2+).

### E. PoS/PoW Classification & Cutoff
1. **Header (`ContextualCheckBlockHeader`):** Checks `nBits`, `nLastPOWBlock`, and `CheckStakeBlockTimestamp` against `header.nFlags`.
2. **Block Body (`ContextualCheckBlock`):** Re-checks all three against actual `block.IsProofOfStake()` (since `header.nFlags` is not hashed), and `AcceptBlock` reconciles `pindex->nFlags`.
3. **Execution (`ConnectBlock`):** Re-checks `nLastPOWBlock` (`reject-pow`) and header/body parity (`bad-block-type-mismatch`) for defense-in-depth during `-reindex-chainstate`.

### F. Hardened Checkpoints
1. **Early Header Gate (`AcceptBlockHeader`):** Rejects cached-invalid and new headers at or below the last hardened checkpoint before the rolling timestamp check.
2. **Contextual Header (`ContextualCheckBlockHeader`):** Re-checks `bad-fork-prior-to-checkpoint` and `CheckHardened`.
3. **Execution (`ConnectBlock`):** Re-checks `CheckHardened` because contextual header checks are not re-invoked during `ConnectBlock`.

### G. Unknown Witness Versions (Protocol V3.2)
1. **Creation (`ContextualCheckBlock`):** Rejects any block creating an output with `witness_version > 1` (`bad-unknown-witness-version`).
2. **Spending (`GetBlockScriptFlags`):** Enables `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`, rejecting spends of `v > 1` and non-32-byte/P2SH `v1` outputs so they cannot be treated as anyone-can-spend.

---

## 11. Validation Audit — Edge Cases (Cross-Checked Against Bitcoin Core 28.4, Qtum & Peercoin)

Audited against `v28.4.2` and cross-checked with Bitcoin Core `28.4`, Qtum, Peercoin, and Blackcoin More `13.2` to separate genuine Blackcoin-specific validation gaps from intentional upstream architecture.

### A. Confirmed Blackcoin-Specific Edge Cases

#### 11.1 [HIGH — ✅ FIXED] `FutureDrift` (+15s wall-clock check) moved from `CheckBlockHeader()` to `ContextualCheckBlockHeader()` (`src/validation.cpp:4340` / `262:3999`)
- **Cross-check:** **Bitcoin Core** (`validation.cpp:3911, 4202`), **Qtum** (`validation.cpp:5532, 5884–5887`), and **Peercoin** (`validation.cpp:3315, 3604–3606`) all keep `CheckBlockHeader()` free of wall-clock time checks and enforce future-time limits **only** in `ContextualCheckBlockHeader()`, returning `BLOCK_TIME_FUTURE`.
- **What was wrong:** Previously, `CheckBlockHeader()` enforced `block.GetBlockTime() > FutureDrift(chainstate, GetAdjustedTimeSeconds())` (+15s) and returned `BLOCK_INVALID_HEADER` (`time-too-new`), causing permanent `BLOCK_FAILED_VALID` poisoning in `ConnectBlock()` on backward clock steps/reindex (Test 1B), false peer bans on >15s clock skew (Test 1A), and masking `BLOCK_TIME_FUTURE`.
- **Fix applied & live-verified (2026-12-09 — both `v28.4.2` and `v26.2.x`):** Removed the wall-clock `FutureDrift` check (and unused `Chainstate&` param) from `CheckBlockHeader()`, added a `const CChain&` overload of `FutureDrift()`, and enforced `FutureDrift()` inside `ContextualCheckBlockHeader()` returning `BLOCK_TIME_FUTURE`. Verified live across Mainnet, Testnet, and Regtest (Test 1A: 6/6 future-drifted PoS headers rejected without peer disconnect; Test 1B: 2/2 backward-clock `reconsiderblock` reconnected cleanly with zero `BLOCK_FAILED_VALID` poisoning).

#### 11.2 [MEDIUM — ✅ CLEANED UP (Option A)] Dead `SCRIPT_VERIFY_DERKEY` flag removed (`src/script/interpreter.h`, `src/validation.cpp:2426`, `src/policy/policy.h:91`)
- **Cross-check:** Neither **Bitcoin Core**, **Qtum**, nor **Peercoin** defines `SCRIPT_VERIFY_DERKEY` (all three enforce `IsCompressedOrUncompressedPubKey()` only via mempool policy `SCRIPT_VERIFY_STRICTENC`). **Blackcoin `v1.2.5`** (`src/script.cpp:331–336, 973, 1037`) checked it unconditionally in `OP_CHECKSIG`/`OP_CHECKMULTISIG`, and **Blackcoin More `13.2`** (`src/script/interpreter.cpp:222`, `src/main.cpp:2472`) explicitly enforced `SCRIPT_VERIFY_DERKEY` inside `CheckPubKeyEncoding()`.
- **What happened:** During the Core 22.x upgrade (`e843e0c1ea`, `2022-10-29`), the check in `interpreter.cpp:224` was dropped while the flag remained defined and set in `GetBlockScriptFlags()` and `MANDATORY_SCRIPT_VERIFY_FLAGS` (confirmed live in Test 2: hybrid `0x06`/`0x07` pubkeys were blocked by mempool `STRICTENC` and accepted in blocks on both `v28.4.2` and `v26.2.1`). *(PoS block signatures are unaffected — `CheckBlockSignature()` at `validation.cpp:3955` and `miner.cpp:683` still call `IsCompressedOrUncompressedPubKey()` directly.)*
- **Fix applied & live-verified (2026-12-09 — Option A in both `v28.4.2` and `v26.2.x`):** Removed the dead `SCRIPT_VERIFY_DERKEY` flag from `interpreter.h`, `validation.cpp`, and `policy.h` so the code accurately reflects what is enforced and aligns with Bitcoin Core, Qtum, and Peercoin (zero behavior change, 100% PoS V3.2 compatible; verified live on Regtest that hybrid `0x06` pubkeys remain rejected in mempool via `SCRIPT_VERIFY_STRICTENC`).

#### 11.3 [MEDIUM — Pre-Taproot Window; Comments & `v26.2` Mempool Fixed] 32-byte native `v1` (P2TR) remains anyone-can-spend in blocks until Taproot activates (`src/validation.cpp:2451–2459`, `src/script/interpreter.cpp:1920–1969`)
- **Cross-check:** Neither Bitcoin Core nor Qtum puts `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` in `GetBlockScriptFlags()` (upstream treats it as mempool policy only). Blackcoin added it under Protocol V3.2 to block unknown witness versions in blocks.
- **Actual behavior:** In `VerifyWitnessProgram()` (`src/script/interpreter.cpp:1920–1922`), native 32-byte `v1` matches **before** the `else` branch and returns `set_success(serror)` whenever `SCRIPT_VERIFY_TAPROOT` is off — never reaching `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` (`1964`).
- **Impact & status:**
  - Native P2TR outputs remain anyone-can-spend in blocks until BIP-9 Taproot activates (~height `6,165,000`, when `SCRIPT_VERIFY_TAPROOT` closes the window automatically; misleading comment in `validation.cpp` **fixed** in both `v28.4.2` `2451–2457` and `v26.2.x` `2153–2159`).
  - **`v26.2.x` mempool gap fixed & live-verified (2026-12-09):** `blackcoin-more-262/src/policy/policy.h:111` previously omitted `SCRIPT_VERIFY_TAPROOT` from `STANDARD_SCRIPT_VERIFY_FLAGS` (causing pre-Taproot mempool acceptance of empty-witness P2TR spends AND post-Taproot `Assume(false)` / `"BUG! PLEASE REPORT THIS!"` in `262/src/validation.cpp:1092–1093`); **fixed** by adding `SCRIPT_VERIFY_TAPROOT` to match `v28.4.2` (verified live on Regtest: identical rejections on empty-witness and bad-Schnorr P2TR spends).
  - Non-32-byte `v1` outputs (e.g., `OP_1 <2 bytes>`) are allowed to be *created* in blocks (`ContextualCheckBlock` only blocks `v > 1`) and permanently unspendable (confirmed live on Regtest).
- **Introduced / merged:** Added in `286b97dd60` (`2026-07-05`, originally gated on `DEPLOYMENT_TAPROOT`), moved to Protocol V3.2 in `f24c57cbcb` (`2026-11-26`).

#### 11.4 [LOW — Blackcoin-Specific Edge Mismatches & Cleanup]
- **Compact block high-S / lax-DER `vchBlockSig` ban — ✅ FIXED & LIVE-VERIFIED (`blockencodings.cpp:240–242` / `262:224–226`, `validation.cpp:4885–4908`):** Previously, because `CPubKey::Verify()` uses lax DER parsing and normalizes high-S (`pubkey.cpp:287–293`), a compact block with a mutated high-S/lax-DER `vchBlockSig` passed `CheckBlock()` in `FillBlock()` and then triggered `Misbehaving()` in `ProcessBlock()` (`net_processing.cpp:1929`) without `GETDATA(MSG_BLOCK)` fallback. **Fixed** in both `v28.4.2` and `v26.2.x` by checking `CheckCanonicalBlockSignature(block)` inside `FillBlock()` (guarded by `!m_check_block_mock` for fuzz tests) and returning `READ_STATUS_FAILED`. Verified live on Regtest (2026-12-09): both nodes send `getdata` and keep the peer connected (`got_pong=True`), while accepting the low-S twin.
- **Explicit `-acceptnonstdtxn=1` (testnet/regtest only) `v > 1` mempool gap:** `DEFAULT_ACCEPT_NON_STD_TXN` is `false` (`mempool_options.h:28, 55`; `mempool_args.cpp:95`), so `require_standard` defaults to `true` on mainnet, testnet, and regtest, and default testnet rejects `v > 1` outputs (`scriptpubkey`). Only when started with `-acceptnonstdtxn=1` does `MemPoolAccept` skip `IsStandard()` (`policy.cpp:92`) and admit a `v2`–`v16` tx that fails `ContextualCheckBlock` (`bad-unknown-witness-version`). *(Since `286b97dd60` / `f24c57cbcb`.)*
- **Pre-V3.2 `v1` UTXO `coin.nTime > masked_block_time` in `TestPackageTransactions` (`miner.cpp:358`):** `TestPackageTransactions()` filters `tx.nTime` (`1c48ef9daa`, `2023-02-19`) but not spent `coin.nTime`, so a `v2` tx spending a pre-V3.2 confirmed `v1` UTXO with `coin.nTime` above `now & ~0xf` could be included and fail `ConnectBlock` (`bad-txns-time-earlier-than-input`). Static `12000` WU coinstake headroom (`miner.cpp:192`, `9a20f60ed9`, `2026-12-05`) also assumes coinstakes fit in 12,000 WU on a full block.
- **Core 28.0 leftovers — ✅ CLEANED UP & LIVE-VERIFIED (`v28.4.2`):** Removed dead `TRUC_VERSION` zero-fee exemption (`validation.cpp:971`) and leftover `prevScript.IsPayToAnchor()` (`policy.cpp:233`). The explicit `// Blackcoin: Minimum fee check` (`GetMinFee`) in `MemPoolAccept::PreChecks()` (`validation.cpp:924–927` / `262:834–837`) is kept intentionally in both branches for defense-in-depth and cross-version parity (verified live across Mainnet, Testnet, and Regtest: `bad-txns-fee-not-enough`, `version`, and `scriptpubkey` match identically).

---

### B. Verified Intentional (Matches Bitcoin Core / Qtum / Peercoin — Not Bugs)

Cross-checking confirmed these patterns are standard upstream behavior rather than Blackcoin defects:
- **`CreateNewBlock()` skipping `TestBlockValidity()` for PoS (`miner.cpp:310`):** Matches **Qtum** (`qtum/src/node/miner.cpp:329, 444`) — required because `CreateNewBlock()` returns an unsigned PoS block before `SignBlock()` attaches `vchBlockSig`.
- **`CheckCanonicalBlockSignature()` outside `CheckBlock()`/`ConnectBlock()`:** Matches **Qtum** (`qtum/src/validation.cpp:6057`, `net_processing.cpp:6759`).
- **`ContextualCheckBlock()` skipped on `-reindex-chainstate`:** Standard **Bitcoin Core** (`28.4:2422–2433`) and **Qtum** (`3485–3496`) design.
- **`CheckProofOfStake()` unconditional signature check & `BLOCK_INVALID_HEADER`:** Matches **Qtum** (`qtum/src/pos.cpp:128–273`).
- **`CheckBlock()` `nTime ? nTime : block.GetBlockTime()` fallback for coinbase/coinstake (`4103, 4107`):** Matches **Peercoin** (`peercoin/src/validation.cpp:3427, 3431`) and `v26.2.2`.

