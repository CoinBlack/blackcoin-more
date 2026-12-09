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

### A. Context-Free Header Checks (`CheckBlockHeader` at `src/validation.cpp:3963`)

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `nVersion` ≥ 7 if `IsProtocolV2(block.GetBlockTime())` | `bad-version` | 3966 |
| 2 | PoW hash (`GetPoWHash()` — scrypt) satisfies `nBits` target (`fCheckPOW` — PoW blocks only) | `high-hash` | 3970 |
| 3 | Block timestamp ≤ `FutureDrift(chainstate, GetAdjustedTimeSeconds())` | `time-too-new` | 3975 |

**Blackcoin note on `FutureDrift` (`src/validation.cpp:145`):** Returns `nTime + 15` seconds under Protocol V2+, or `nTime + 10 minutes` pre-V2. When `fPowNoRetargeting && height <= nLastPOWBlock` (regtest), it returns `nTime + 24 hours`.

**Blackcoin note on block hashing (`src/primitives/block.cpp:14-26`):** `GetPoWHash()` always uses `scrypt_1024_1_1_256`. For `nVersion > 6`, `GetHash()` uses SHA-256d; for `nVersion <= 6`, `GetHash()` returns `GetPoWHash()`.

### B. Header-Sync Pre-Validation (`HasValidProofOfWork` at `src/validation.cpp:4205`)

Applied to incoming header batches during header sync:
- **PoS-flagged headers (`header.nFlags & BLOCK_PROOF_OF_STAKE`):** Enforces `(header.GetBlockTime() & nStakeTimestampMask) == 0` under Protocol V2+ (`4210`), and checks that compact `nBits` decodes to a non-negative, non-overflow, non-zero target ≤ `max(posLimit, powLimit)` (`4214–4218`).
- **PoW headers:** Runs `CheckProofOfWork(header.GetPoWHash(), header.nBits, ...)` (`4220`).

### C. Header Acceptance Gates (`AcceptBlockHeader` at `src/validation.cpp:4444`)

Before and around calling `CheckBlockHeader` and `ContextualCheckBlockHeader`:

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | Cached invalid header at or below last hardened checkpoint | `bad-fork-hardened-checkpoint` / `bad-fork-prior-to-checkpoint` | 4463 |
| 2 | Cached invalid header above last hardened checkpoint | `duplicate` (`BLOCK_CACHED_INVALID`) | 4470 |
| 3 | New header whose known parent puts `nHeight` ≤ last hardened checkpoint (checked before rolling timestamp guard) | `bad-fork-hardened-checkpoint` / `bad-fork-prior-to-checkpoint` | 4480 |
| 4 | Rolling sync-checkpoint timestamp guard for off-tip headers: `block.GetBlockTime() >= AutoSelectSyncCheckpoint(tip)->nTime` | `older-than-checkpoint` | 4495 |
| 5 | `CheckBlockHeader()` passes (`fCheckPOW = !fProofOfStake`) | *(propagated)* | 4499 |
| 6 | Previous block exists in `m_block_index` | `prev-blk-not-found` | 4510 |
| 7 | Previous block is not marked invalid (`BLOCK_FAILED_MASK`) | `bad-prevblk` | 4515 |
| 8 | `ContextualCheckBlockHeader()` passes | *(propagated)* | 4517 |

---

## 3. Contextual Header Validation (`ContextualCheckBlockHeader` in `src/validation.cpp:4274`)

Contextual checks that depend on `pindexPrev` and the active chain.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `nBits` == `GetNextTargetRequired(pindexPrev, ..., fProofOfStake)` | `bad-diffbits` | 4283 |
| 2 | Fork depth (`chain.Height() - nHeight`) < `nMaxReorganizationDepth` (500 mainnet/testnet/signet; 50 regtest) | `older-than-maxreorg-depth` | 4287 |
| 3 | If `nHeight > nLastPOWBlock` (10,000 on mainnet): block must be PoS (`fProofOfStake`) | `reject-pow` | 4293 |
| 4 | If `nHeight > nLastPOWBlock`: `CheckStakeBlockTimestamp(block.GetBlockTime())` passes | `bad-pos-time` | 4297 |
| 5 | If checkpoints enabled: `nHeight >= pcheckpoint->nHeight` (no fork older than last hardened checkpoint) | `bad-fork-prior-to-checkpoint` | 4306 |
| 6 | If checkpoints enabled: hardened checkpoint hash matches (`CheckHardened`) | `bad-fork-hardened-checkpoint` | 4310 |
| 7 | Synchronized (rolling) checkpoint passes (`CheckSyncCheckpoint`: `nHeight > AutoSelectSyncCheckpoint(tip)->nHeight`) | `bad-fork-prior-to-synch-checkpoint` | 4317 |
| 8 | Block timestamp > `pindexPrev->GetMedianTimePast()` | `time-too-old` | 4321 |
| 9 | If `enforce_BIP94`: first block of difficulty period has `block.GetBlockTime() >= pindexPrev->GetBlockTime() - MAX_TIMEWARP` | `time-timewarp-attack` | 4330 |
| 10 | Block timestamp ≤ `NodeClock::now() + MAX_FUTURE_BLOCK_TIME` (`600s` / 10 minutes, `src/chain.h:30`) | `time-too-new` | 4337 |

**Blackcoin note on MTP (`src/chain.h:312`):** Since Protocol V2, `GetMedianTimePast()` returns `GetBlockTime()` (the exact previous block timestamp), NOT the median of 11 blocks. This enforces strictly monotonically increasing block timestamps.

**Blackcoin note on timestamps (`src/pos.cpp:44–57`):** `CheckStakeBlockTimestamp(nTimeBlock)` calls `CheckCoinStakeTimestamp(nTimeBlock, nTimeBlock)`. Under Protocol V2+, this requires `(nTimeBlock == nTimeTx) && ((nTimeTx & nStakeTimestampMask) == 0)`. Since `nStakeTimestampMask = 0xf` (15), PoS block timestamps must be multiples of 16 seconds.

**Blackcoin note on rolling checkpoints (`src/node/blockstorage.cpp:455–475`):** `AutoSelectSyncCheckpoint` walks back `nCoinbaseMaturity` blocks from the active tip (500 on mainnet, 10 on testnet/signet/regtest). `CheckSyncCheckpoint` rejects any non-genesis block at height ≤ that sync checkpoint.

**Blackcoin note on difficulty adjustment (`src/pow.cpp:54–97`):** Difficulty is recalculated **every block** on separate PoW and PoS tracks (`GetLastBlockIndex` walks back to the previous block of the same type). `CalculateNextTargetRequired` uses an exponential moving average:
`bnNew *= ((nInterval - 1) * nTargetSpacing + 2 * nActualSpacing) / ((nInterval + 1) * nTargetSpacing)`
where `nTargetTimespan = 960s` (16 minutes), `nTargetSpacing = 64s` (60s in V1), and `nInterval = 960 / 64 = 15`. Negative `nActualSpacing` is clamped to `nTargetSpacing` (Protocol V1 retarget fix, `pow.cpp:68`), and `nActualSpacing > 10 * nTargetSpacing` is clamped to `10 * nTargetSpacing` (Protocol V3+, `pow.cpp:70`).

**Blackcoin note on `PermittedDifficultyTransition` (`src/pow.cpp:101–131`):** Active during PRESYNC for pure-PoS heights (`height > nLastPOWBlock + 1`, skipped when `fPoSNoRetargeting` is true or during mixed PoW/PoS eras, which includes testnet/signet/regtest where `nLastPOWBlock = 0x7fffffff`). On mainnet (`height > 10001`), it rejects negative/overflow/zero targets and `new_target > posLimit`, and bounds single-block difficulty increases to prevent forged-work PRESYNC chains:
- When `old_target <= posLimitV2` (Protocol V2/V3): requires `new_target >= 0.75 * old_target` (safe margin below the exact `14/16 = 0.875` minimum).
- When `old_target > posLimitV2` (Protocol V1): requires `new_target >= min(old_target / 8, posLimitV2)` to accommodate pre-V1-fix drops and the V1→V2 transition block (`319002`).

**BIP94 status:** `enforce_BIP94 = false` on **all** networks in `src/kernel/chainparams.cpp` (mainnet `:116`, testnet `:236`, testnet4 `:343`, signet `:482`, regtest `:566`). The `MAX_TIMEWARP = 600` (`src/consensus/consensus.h:33`) check at `validation.cpp:4326–4334` and the period-baseline calculation at `pow.cpp:78–87` exist in the codebase but are inactive everywhere.

---

## 4. Block Validation (`CheckBlock` in `src/validation.cpp:4062`)

Context-free checks on the full block (header + transactions). If `block.fChecked` is already `true`, returns immediately (`4066`).

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | `CheckMerkleRoot()` passes: Merkle root matches AND no Merkle tree malleability (CVE-2012-2459). Runs **before** header checks so a mutated body cannot mark a valid PoS header as `BLOCK_FAILED_VALID` | `bad-txnmrklroot` / `bad-txns-duplicate` | 4071 |
| 2 | `CheckBlockHeader()` passes (PoW checked only when `fCheckPOW && block.IsProofOfWork()`) | *(propagated)* | 4077 |
| 3 | **Signet only:** `CheckSignetBlockSolution()` passes (when `signet_blocks && fCheckPOW`) | `bad-signet-blksig` | 4081 |
| 4 | Block not empty, tx count × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT`, non-witness serialized size × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_WEIGHT` | `bad-blk-length` | 4092 |
| 5 | `vtx[0]` is coinbase | `bad-cb-missing` | 4096 |
| 6 | No other tx (`i >= 1`) is a coinbase | `bad-cb-multiple` | 4098 |
| 7 | Coinbase timestamp: `block.GetBlockTime() <= FutureDrift(..., vtx[0]->nTime ? vtx[0]->nTime : block.GetBlockTime())` | `bad-cb-time` | 4103 |
| 8 | **PoS only:** Coinstake timestamp: `CheckCoinStakeTimestamp(block.GetBlockTime(), vtx[1]->nTime ? vtx[1]->nTime : block.GetBlockTime())` | `bad-cs-time` | 4107 |
| 9 | **PoS only, no SegWit commitment:** coinbase has exactly 1 output and `vout[0].IsEmpty()` | `bad-cb-not-empty` | 4114 |
| 10 | **PoS only, with SegWit commitment:** coinbase has exactly 2 outputs, `vout[0].IsEmpty()`, and `vout[1].nValue == 0` | `bad-cb-not-empty` | 4117 |
| 11 | **PoS only:** `vtx.size() >= 2` and `vtx[1]->IsCoinStake()` | `bad-cs-missing` | 4122 |
| 12 | **All blocks (PoS and PoW):** No tx at index `i >= 2` is a coinstake | `bad-cs-multiple` | 4127 |
| 13 | `fCheckSig && CheckBlockSignature()` passes (see below) | `bad-blk-signature` | 4132 |
| 14 | `CheckTransaction()` passes for every tx | *(propagated)* | 4139 |
| 15 | **Protocol V3.2, v1 txs only (`static_cast<int32_t>(tx->version) < 2`):** if `tx->nTime != 0`, `block.GetBlockTime() >= tx->nTime` | `bad-tx-time` | 4148 |
| 16 | Legacy SigOps × `WITNESS_SCALE_FACTOR` ≤ `MAX_BLOCK_SIGOPS_COST` | `bad-blk-sigops` | 4156 |

**Note on `fChecked` caching (`4160`):** `block.fChecked` is only set to `true` when `fCheckPOW && fCheckMerkleRoot && fCheckSig` are all `true`, preventing partial callers (e.g., `submitblock`) from caching a block without verifying `CheckBlockSignature()`.

### `CheckCanonicalBlockSignature` (`src/validation.cpp:4792, 4882–4900`) & `CheckBlockSignature` (`src/validation.cpp:3923`)

Before `CheckBlock()`, `ProcessNewBlock()` (`4792`) and P2P block receipt (`src/net_processing.cpp:1929`) call `CheckCanonicalBlockSignature()` (`4891–4900`, helper `IsCanonicalBlockSignature()` at `4882–4889`):
- **PoW:** `vchBlockSig` must be empty.
- **PoS:** `vchBlockSig` must satisfy both strict DER (`IsDERSignature`) and low-S (`IsLowDERSignature`) without hashtype byte (`haveHashType = false`). Failure sets `BLOCK_INVALID_HEADER` (`bad-signature-encoding`). *(Not called inside `CheckBlock()`, `TestBlockValidity()`, or `ConnectBlock()`.)*

Inside `CheckBlock()`, `CheckBlockSignature()` checks cryptographic validity (using `CPubKey::Verify()`, which uses lax DER parsing and normalizes S):

| Block type | Rule |
|---|---|
| **PoW** | `vchBlockSig` must be **empty** (`3925–3926`) |
| **PoS** | `vchBlockSig` must be **non-empty** (`3928–3929`) |
| **PoS with P2PK `vout[1]`** | Extract pubkey from `vout[1]` via `Solver()`, verify `CPubKey(vchPubKey).Verify(block.GetHash(), vchBlockSig)` (`3935–3938`) |
| **PoS with `OP_RETURN` `vout[1]`** | Used for SegWit / Taproot / non-P2PK coinstakes (handled in the `else` branch for `v26.2` parity): read first push after `OP_RETURN`, verify `IsCompressedOrUncompressedPubKey()`, verify `CPubKey.Verify(block.GetHash(), vchBlockSig)` (`3939–3958`) |

---

## 5. Contextual Block Validation (`ContextualCheckBlock` in `src/validation.cpp:4350`)

Contextual checks on the full block before writing to disk or connecting to the UTXO set.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | Body-derived PoS/PoW target check (`pindexPrev != nullptr`): `block.nBits == GetNextTargetRequired(pindexPrev, ..., block.IsProofOfStake())` | `bad-diffbits` | 4359 |
| 2 | Body-derived PoW cutoff (`nHeight > nLastPOWBlock`): `block.IsProofOfStake()` must be true | `reject-pow` | 4363 |
| 3 | Body-derived PoS timestamp (`nHeight > nLastPOWBlock`): `CheckStakeBlockTimestamp(block.GetBlockTime())` | `bad-pos-time` | 4367 |
| 4 | All transactions are final: `IsFinalTx(tx, nHeight, nLockTimeCutoff)` | `bad-txns-nonfinal` | 4386 |
| 5 | Coinbase `scriptSig` starts with serialized block height (BIP34 — always active) | `bad-cb-height` | 4395 |
| 6 | `CheckWitnessMalleation()` (`4014`): if SegWit active and witness commitment exists, coinbase witness stack must be 1 item of 32 bytes and witness Merkle root must match commitment | `bad-witness-nonce-size` / `bad-witness-merkle-match` | 4409 |
| 7 | `CheckWitnessMalleation()` (`4014`): if SegWit not active (or no commitment), no transaction may contain witness data | `unexpected-witness` | 4409 |
| 8 | Full block weight (`GetBlockWeight(block)`) ≤ `MAX_BLOCK_WEIGHT` | `bad-blk-weight` | 4419 |
| 9 | **Protocol V3.2:** No output in any transaction may be a witness program with `witness_version > 1` (only v0 SegWit and v1 Taproot allowed) | `bad-unknown-witness-version` | 4434 |

**Why checks #1–#3 repeat header checks:** `CBlockHeader::nFlags` is not covered by the block hash, so `ContextualCheckBlock` re-validates difficulty, PoW cutoff, and PoS timestamp against `block.IsProofOfStake()` from the actual block body. `AcceptBlock` (`src/validation.cpp:4723`) then reconciles `pindex->nFlags` with the validated body.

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

Called from `ConnectBlock` for every non-coinbase transaction (passing `pindex->GetBlockTime()` under Protocol V3.2, `0` pre-V3.2) and from `MemPoolAccept::PreChecks` (passing `max(tip->GetBlockTime() + 1, GetAdjustedTimeSeconds())`, `validation.cpp:913–915`).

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

## 8. Execution Validation (`ConnectBlock` in `src/validation.cpp:2468`)

Final step: validates against the UTXO set and applies the block.

| # | Check | Reject reason | Line |
|---|-------|---------------|------|
| 1 | If checkpoints enabled: re-check hardened checkpoint (`CheckHardened`) | `bad-fork-hardened-checkpoint` | 2483 |
| 2 | `CheckBlock()` passes (re-run inside `ConnectBlock`; `BLOCK_MUTATED` triggers fatal disk-corruption error) | *(propagated)* | 2500 |
| 3 | Defense-in-depth PoW cutoff (`nHeight > nLastPOWBlock && block.IsProofOfWork()`) | `reject-pow` | 2516 |
| 4 | Header/body PoS parity (`!fJustCheck && pindex->IsProofOfStake() != block.IsProofOfStake()`) | `bad-block-type-mismatch` | 2520 |
| 5 | **PoS (Protocol V3+):** `CheckProofOfStake()` passes (with `vtx[1]->nTime ? vtx[1]->nTime : block.nTime`) | *(propagated)* | 2531 |
| 6 | BIP30: no existing unspent outputs with same txid (always active in Blackcoin) | `bad-txns-BIP30` | 2589 |
| 7 | `Consensus::CheckTxInputs()` passes for every non-coinbase tx (passes `pindex->GetBlockTime()` under V3.2, `0` pre-V3.2) | *(propagated)* | 2640 |
| 8 | Accumulated fees remain in `MoneyRange` (`!MoneyRange(txfee) \|\| txfee > MAX_MONEY - nFees`) | `bad-txns-accumulated-fee-outofrange` | 2648 |
| 9 | BIP68 sequence locks satisfied (`SequenceLocks`, enforced when `DEPLOYMENT_CSV` is active) | `bad-txns-nonfinal` | 2662 |
| 10 | Cumulative `GetTransactionSigOpCost()` (legacy + P2SH + witness) ≤ `MAX_BLOCK_SIGOPS_COST` | `bad-blk-sigops` | 2673 |
| 11 | Script verification (`CheckInputScripts` + parallel `control.Wait()`) passes for all non-coinbase txs (unless skipped under `defaultAssumeValid`) | *(tx reject reason)* / `block-validation-failed` | 2694, 2761 |
| 12 | **PoW:** `nFees <= MAX_MONEY - subsidy` (`bad-txns-accumulated-fee-outofrange`) and `vtx[0]->GetValueOut() <= nFees + subsidy` | `bad-cb-amount` | 2728, 2732 |
| 13 | **PoS (Protocol V3+):** `nFees <= MAX_MONEY - subsidy` (`bad-txns-accumulated-fee-outofrange`) and `nActualStakeReward <= nFees + subsidy` | `bad-cs-amount` | 2741, 2745 |
| 14 | **Protocol V3.2:** Block-wide conservation-of-money invariant: `total_block_out <= total_block_in + subsidy` (`arith_uint256`, independent of `nFees` / `IsCoinStake`) | `bad-blk-inflation` | 2755 |
| 15 | Stake modifier computed: `ComputeStakeModifier(pindex->pprev, kernel_or_blockhash)` | *(stored, no reject)* | 2774 |

**Blackcoin note on block subsidy (`src/validation.cpp:1964–1981`):**
- PoW: `GetProofOfWorkSubsidy()` = `10,000 BLK`
- PoS: `GetProofOfStakeSubsidy()` = `1.5 BLK` (`COIN * 3 / 2`)

**Blackcoin note on fee & reward accounting (`2648–2689`, `2738–2759`):**
- `nActualStakeReward = tx.GetValueOut() - view.GetValueIn(tx)` for the coinstake.
- Pre-Protocol V3.2, a historical legacy branch (`2682–2689`) added non-coinstake transaction fees a second time; this branch is kept **only** for pre-V3.2 historical IBD replay and is disabled under Protocol V3.2.
- Under Protocol V3.2, `nFees` is counted exactly once, AND check #14 (`bad-blk-inflation`) enforces the independent block-wide invariant that total block outputs can never exceed total block inputs plus the block subsidy.

### Script Verification Flags (`GetBlockScriptFlags` in `src/validation.cpp:2403`)

| Activation gate | Script flags added | Line |
|---|---|---|
| Always active (unless overridden in `script_flag_exceptions`) | `SCRIPT_VERIFY_P2SH \| SCRIPT_VERIFY_DERSIG \| SCRIPT_VERIFY_DERKEY \| SCRIPT_VERIFY_LOW_S` *(note: `SCRIPT_VERIFY_DERKEY` was dropped from `interpreter.cpp` in Core 22.x — see §11.2)* | 2422 |
| `DEPLOYMENT_SEGWIT` active (and `P2SH` set) | `SCRIPT_VERIFY_WITNESS` | 2432 |
| `IsProtocolV3(blockTime)` | `SCRIPT_VERIFY_CHECKLOCKTIMEVERIFY \| SCRIPT_VERIFY_NULLDUMMY` | 2437–2438 |
| `DEPLOYMENT_CSV` active | `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` | 2443 |
| `DEPLOYMENT_TAPROOT` active | `SCRIPT_VERIFY_TAPROOT` | 2448 |
| `IsProtocolV3_2(blockTime)` | `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` *(rejects spending `v > 1` and non-32-byte/P2SH `v1`; see §11.3 for pre-Taproot 32-byte native `v1`)* | 2458 |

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
1. **Future Drift:** Header time ≤ `FutureDrift(now)` (`CheckBlockHeader`), header time ≤ `now + 10m` (`ContextualCheckBlockHeader`), and block time ≤ `FutureDrift(coinbase.nTime)` (`CheckBlock`, falling back to `block.nTime` for v2+ coinbases).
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

#### 11.1 [HIGH — Over-Validation / Block Poisoning] `FutureDrift` (+15s wall-clock check) inside `CheckBlockHeader()` (`src/validation.cpp:3975`)
- **Cross-check:** **Bitcoin Core** (`validation.cpp:3911, 4202`), **Qtum** (`validation.cpp:5532, 5884–5887`), and **Peercoin** (`validation.cpp:3315, 3604–3606`) all keep `CheckBlockHeader()` free of wall-clock time checks and enforce future-time limits **only** in `ContextualCheckBlockHeader()`, returning `BLOCK_TIME_FUTURE`.
- **What Blackcoin does differently:** `CheckBlockHeader()` enforces `block.GetBlockTime() > FutureDrift(chainstate, GetAdjustedTimeSeconds())` (+15s) and returns `BLOCK_INVALID_HEADER` (`time-too-new`).
- **Impact (3 failure modes):**
  1. **Permanent block poisoning in `ConnectBlock()`:** `ConnectBlock()` (`2500`) re-invokes `CheckBlock()` → `CheckBlockHeader()`. If a valid block has `fChecked == false` (loaded from disk on restart, `-reindex-chainstate`, or after a >15s backward NTP step) and `block.nTime > now + 15`, `ConnectBlock()` fails → `ConnectTip()` (`3187`) calls `InvalidBlockFound()` → permanently marks the valid block `BLOCK_FAILED_VALID`.
  2. **False peer bans on slight clock skew:** Returning `BLOCK_INVALID_HEADER` instead of `BLOCK_TIME_FUTURE` causes `MaybePunishNodeForBlock()` (`src/net_processing.cpp:2247`) to immediately call `Misbehaving()` on peers whose clock is >15s ahead (whereas `BLOCK_TIME_FUTURE` at `2261` does not punish).
  3. **Masks `MAX_FUTURE_BLOCK_TIME`:** `ContextualCheckBlockHeader()` (`4337`, 10m, `BLOCK_TIME_FUTURE`) is unreachable for normal headers because `CheckBlockHeader()` already rejected anything `> +15s` with `BLOCK_INVALID_HEADER`.
- **Also present in `v26.2.2`** (`src/validation.cpp:3644`).
- **Introduced / merged:** Blackcoin Lore (`2fdd12b2ea`, `2017-05-30`); carried into `src/validation.cpp` with `BLOCK_INVALID_HEADER` in Core 22.x (`e843e0c1ea`, `2022-10-29`) and Core 25.0 (`6f9f6a9cc0`, `2023-08-09`).

#### 11.2 [MEDIUM — Regression from `13.2`] `SCRIPT_VERIFY_DERKEY` is set in `GetBlockScriptFlags()` but never checked in `interpreter.cpp` (`src/validation.cpp:2422`, `src/script/interpreter.cpp:224`)
- **Cross-check:** Neither **Bitcoin Core**, **Qtum**, nor **Peercoin** defines `SCRIPT_VERIFY_DERKEY` (all three enforce `IsCompressedOrUncompressedPubKey()` only via mempool policy `SCRIPT_VERIFY_STRICTENC`). **Blackcoin `v1.2.5`** (`src/script.cpp:331–336, 973, 1037`) checked it unconditionally in `OP_CHECKSIG`/`OP_CHECKMULTISIG`, and **Blackcoin More `13.2`** (`src/script/interpreter.cpp:222`, `src/main.cpp:2472`) explicitly enforced `SCRIPT_VERIFY_DERKEY` inside `CheckPubKeyEncoding()`:
  `if ((flags & (SCRIPT_VERIFY_DERKEY | SCRIPT_VERIFY_STRICTENC)) != 0 && !IsCompressedOrUncompressedPubKey(...))`.
- **What happened:** During the Core 22.x upgrade, `SCRIPT_VERIFY_DERKEY` remained defined (`interpreter.h:105`, moved to `1U << 31`) and set in `GetBlockScriptFlags()` (`validation.cpp:2422`) and `MANDATORY_SCRIPT_VERIFY_FLAGS` (`policy.h:92`), but the check in `interpreter.cpp:224` was dropped. Hybrid (`0x06`/`0x07`, 65-byte) pubkeys are accepted by `libsecp256k1` (`eckey_impl.h:21–31`) and `CPubKey::GetLen()` (`pubkey.h:64`), rejected by mempool policy (`STRICTENC`), yet accepted in blocks. *(PoS block signatures are unaffected — `CheckBlockSignature()` at `validation.cpp:3955` and `miner.cpp:683` still call `IsCompressedOrUncompressedPubKey()` directly.)*
- **Also present in `v26.2.2`** (`src/validation.cpp:2125`, `src/script/interpreter.cpp:225`) — so `v28.4.2` and `v26.2.x` agree with each other (no split between them, only vs legacy `13.2`).
- **Introduced / merged:** Originally active in `v1.2.5` (`3a162d6d`, `2014-12-07`) / Blackcoin Lore (`2fdd12b2ea`, `2017-05-30`) / `13.2`; dropped from `interpreter.cpp` in Core 22.x (`e843e0c1ea`, `2022-10-29`).
- **Historical rationale vs 2026 necessity:**
  - *Why Blackcoin added it (2014 → 2017):* Pre-2016 nodes verified keys with OpenSSL (where non-canonical `0x06`/`0x07` hybrid keys risked cross-version mismatches and pre-SegWit malleability). Starting from a clean 2014 chain, `v1.2.5` banned hybrid keys alongside `DERSIG`/`LOW_S`, and `13.2` created `SCRIPT_VERIFY_DERKEY` to preserve `v1.2.5` compatibility without pulling in `STRICTENC`'s extra sighash checks.
  - *Why it is no longer needed (2026):* Bundled `libsecp256k1` is deterministic across platforms, SegWit/Taproot eliminate txid malleability, legacy mempool policy still blocks hybrid keys via `SCRIPT_VERIFY_STRICTENC` (`policy.h:107`), `v1.2.5`/`13.2` compatibility is obsolete under Protocol V3.2, and neither Bitcoin Core, Qtum, nor Peercoin enforces this in blocks.
- **Decision options (pending review — do NOT re-enable retroactively without checking historical blocks or gating):**
  - **Option A — Delete the dead flag (recommended; align with Bitcoin / Qtum / Peercoin):** Remove `SCRIPT_VERIFY_DERKEY` from `interpreter.h`, `validation.cpp`, and `policy.h` (keeping hybrid pubkeys blocked by mempool `SCRIPT_VERIFY_STRICTENC` only). Zero fork risk against `v26.2.x`; code stops misrepresenting what is enforced.
  - **Option B — Re-wire behind a future protocol upgrade:** Re-add `SCRIPT_VERIFY_DERKEY` to `CheckPubKeyEncoding()` (`interpreter.cpp:225`) gated on a future protocol activation (after verifying no historical post-Oct-2022 block used a hybrid pubkey), so `v28.4.x` and `v26.2.x` cannot split before upgrade.

#### 11.3 [MEDIUM — Comment / Pre-Taproot Assumption Gap] 32-byte native `v1` (P2TR) remains anyone-can-spend in blocks until Taproot activates (`src/validation.cpp:2451–2459`, `src/script/interpreter.cpp:1920–1969`)
- **Cross-check:** Neither Bitcoin Core nor Qtum puts `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` in `GetBlockScriptFlags()` (upstream treats it as mempool policy only). Blackcoin added it under Protocol V3.2 to block unknown witness versions in blocks.
- **Actual behavior:** In `VerifyWitnessProgram()` (`src/script/interpreter.cpp:1920–1922`), native 32-byte `v1` matches **before** the `else` branch and returns `set_success(serror)` whenever `SCRIPT_VERIFY_TAPROOT` is off — never reaching `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` (`1964`).
- **Impact:** Contrary to the comment at `validation.cpp:2452`, native P2TR outputs are anyone-can-spend in blocks until BIP-9 Taproot activates (~height `6,165,000`, when `SCRIPT_VERIFY_TAPROOT` closes the window automatically). Additionally, **`v26.2.x` (`blackcoin-more-262/src/policy/policy.h:102–116`) omits `SCRIPT_VERIFY_TAPROOT` from `STANDARD_SCRIPT_VERIFY_FLAGS`** (present in `v28.4.2` at `src/policy/policy.h:113`), so pre-Taproot `v26.2.x` nodes also accept and relay empty-witness P2TR spends in their mempool (`allowed=True`, confirmed live on Regtest). Non-32-byte `v1` outputs (e.g., `OP_1 <2 bytes>`) are allowed to be *created* in blocks (`ContextualCheckBlock` only blocks `v > 1`) and permanently unspendable.
- **Introduced / merged:** Added in `286b97dd60` (`2026-07-05`, originally gated on `DEPLOYMENT_TAPROOT`), moved to Protocol V3.2 in `f24c57cbcb` (`2026-11-26`).

#### 11.4 [LOW — Blackcoin-Specific Edge Mismatches & Cleanup]
- **Compact block high-S / lax-DER `vchBlockSig` ban (`net_processing.cpp:1929, 4040`, `validation.cpp:4792`, `pubkey.cpp:287–293`):** Because `CPubKey::Verify()` uses lax DER parsing and normalizes high-S, a compact block with a high-S / lax-DER mutated `vchBlockSig` passes `CheckBlock()` inside `PartiallyDownloadedBlock::FillBlock()`. `ProcessBlock()` (`net_processing.cpp:4040`) then runs `CheckCanonicalBlockSignature()` at `net_processing.cpp:1929` and immediately calls `Misbehaving()` (and `ProcessNewBlock()` at `validation.cpp:4792` returns `BLOCK_INVALID_HEADER`), bypassing `!via_compact_block` protection instead of falling back to `GETDATA(MSG_BLOCK)`. *(Introduced across `3f8e372861` `2023-01-13`, `e7112d7805` `2024-01-07`, `a86700192f` `2026-07-04`, `384d966f34` `2026-11-27`.)*
- **Explicit `-acceptnonstdtxn=1` (testnet/regtest only) `v > 1` mempool gap:** `DEFAULT_ACCEPT_NON_STD_TXN` is `false` (`mempool_options.h:28, 55`; `mempool_args.cpp:95`), so `require_standard` defaults to `true` on mainnet, testnet, and regtest, and default testnet rejects `v > 1` outputs (`scriptpubkey`). Only when started with `-acceptnonstdtxn=1` does `MemPoolAccept` skip `IsStandard()` (`policy.cpp:92`) and admit a `v2`–`v16` tx that fails `ContextualCheckBlock` (`bad-unknown-witness-version`). *(Since `286b97dd60` / `f24c57cbcb`.)*
- **Pre-V3.2 `v1` UTXO `coin.nTime > masked_block_time` in `TestPackageTransactions` (`miner.cpp:358`):** `TestPackageTransactions()` filters `tx.nTime` (`1c48ef9daa`, `2023-02-19`) but not spent `coin.nTime`, so a `v2` tx spending a pre-V3.2 confirmed `v1` UTXO with `coin.nTime` above `now & ~0xf` could be included and fail `ConnectBlock` (`bad-txns-time-earlier-than-input`). Static `12000` WU coinstake headroom (`miner.cpp:192`, `9a20f60ed9`, `2026-12-05`) also assumes coinstakes fit in 12,000 WU on a full block.
- **Harmless redundancies / Core 28.0 leftovers:** Duplicate `GetMinFee` check in `MemPoolAccept::PreChecks()` (`915` vs `920–922`, from `e843e0c1ea` / `c051adec3a`); dead `TRUC_VERSION` exemption (`validation.cpp:967`) and `prevScript.IsPayToAnchor()` (`policy.cpp:234`) from Core 28.0 (`e8c35ef14b`, `2024-11-21`; P2A removed in `645cce07db`, `2026-12-01`).

---

### B. Verified Intentional (Matches Bitcoin Core / Qtum / Peercoin — Not Bugs)

Cross-checking confirmed these patterns are standard upstream behavior rather than Blackcoin defects:
- **`CreateNewBlock()` skipping `TestBlockValidity()` for PoS (`miner.cpp:310`):** Matches **Qtum** (`qtum/src/node/miner.cpp:329, 444`) — required because `CreateNewBlock()` returns an unsigned PoS block before `SignBlock()` attaches `vchBlockSig`.
- **`CheckCanonicalBlockSignature()` outside `CheckBlock()`/`ConnectBlock()`:** Matches **Qtum** (`qtum/src/validation.cpp:6057`, `net_processing.cpp:6759`).
- **`ContextualCheckBlock()` skipped on `-reindex-chainstate`:** Standard **Bitcoin Core** (`28.4:2422–2433`) and **Qtum** (`3485–3496`) design.
- **`CheckProofOfStake()` unconditional signature check & `BLOCK_INVALID_HEADER`:** Matches **Qtum** (`qtum/src/pos.cpp:128–273`).
- **`CheckBlock()` `nTime ? nTime : block.GetBlockTime()` fallback for coinbase/coinstake (`4103, 4107`):** Matches **Peercoin** (`peercoin/src/validation.cpp:3427, 3431`) and `v26.2.2`.

