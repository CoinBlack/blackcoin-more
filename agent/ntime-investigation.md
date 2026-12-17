# nTime / Block Time / nTimeSmart Investigation

**Last updated:** 2026-12-17
**Status:** Original block 5944947 regression is fixed on current `26.2.2` (`26.x`) and `28.4.2` (`28.x` / `v28.x-dev`). This document was updated because the earlier July 2026 version still described the intermediate reverted state and no longer matched the current code.
**Scope:** Current `26.2.2`, current `28.4.2`, and relevant historical July 2026 changes.

---

## 1. Executive Summary

The original failure was a v2 transaction spending a v2 output in the same block. The block header time was slightly ahead of the validating node's local wall clock:

- `coin.nTime`: non-zero value derived from block time in the intermediate code
- `nTimeTx`: local wall-clock time
- `coin.nTime > nTimeTx`: true, causing `bad-txns-time-earlier-than-input`

Current code resolves this by keeping the consensus UTXO representation deterministic while using deterministic block time where the current protocol requires it:

1. `AddCoins()` stores `Coin.nTime = 0` for all v2+ transactions in both branches.
2. `CCoinsViewMemPool::GetCoin()` and `PackageAddTransaction()` likewise use `0` for v2+ coins.
3. `CheckTxInputs()` accepts an optional `int64_t nBlockTime` parameter on both branches.
4. Block validation passes `pindex->GetBlockTime()` for Protocol V3.2 blocks; mempool validation passes the next-block timestamp; `CTxMemPool::check()` receives the same timestamp.
5. The `bad-tx-time` check in `CheckBlock()` is restricted to v1 transactions and gated on Protocol V3.2.
6. Miner and validation paths restrict remaining `tx.nTime` checks to v1 transactions.

Because v2+ coins now always have `coin.nTime == 0`, the legacy `coin.nTime > nTimeTx` check cannot reject a v2 input, including the block 5944947 parent/child case.

The July 2026 “full revert” description in the previous version of this document is historical. Current code is not the old no-`nBlockTime` state: both current branches include the Protocol V3.2 deterministic-time changes, while `AddCoins()` deliberately keeps v2+ coin time at zero.

---

## 2. Original Incident (Historical)

On July 8, 2026, mainnet block `5944947` failed during `ConnectBlock()` with:

```text
ConnectBlock: Consensus::CheckTxInputs:
9e700f20065123baa62196448ac70a0533866a9f3c68475da3e23690e8ae30f6,
bad-txns-time-earlier-than-input
```

The failing transaction was v2 and spent an output created by another v2 transaction in the same block.

- Block time: `1783531440`
- Node wall-clock time at log: `1783531433`
- `coin.nTime` in the intermediate code: `1783531440`
- `nTimeTx` in the intermediate code: `1783531433`

The intermediate change `002b58d84f` populated v2 `Coin.nTime` from the block time. The time check was still using the node's wall-clock time for `nTimeTx`, so a block time seven seconds ahead of the local clock caused:

```cpp
if (coin.nTime > nTimeTx)
    return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-txns-time-earlier-than-input");
```

The July 17, 2026 revert restored v262 behavior and fixed the immediate incident. The current code retains the safe coin-time normalization while adding deterministic block-time handling for Protocol V3.2.

---

## 3. Current Coin/UTXO Time Handling

### 3.1 `AddCoins()`

Current implementation in both branches normalizes v2+ coins to time zero:

```cpp
void AddCoins(CCoinsViewCache& cache, const CTransaction& tx, int nHeight, bool check_for_overwrite)
{
    bool fCoinbase = tx.IsCoinBase();
    bool fCoinstake = tx.IsCoinStake();
    const Txid& txid = tx.GetHash();

    // v2+ transactions do not serialize nTime on the wire/disk; store 0 so local
    // UTXOs match peers and PoS kernel hashing consistently falls back to block time.
    const uint32_t coin_time = (static_cast<int32_t>(tx.version) >= 2) ? 0 : tx.nTime;
    ...
}
```

Version comparison is kept compatible across branches:

- `26.2.2`: uses `tx.nVersion >= 2`
- `28.4.2`: uses `static_cast<int32_t>(tx.version) >= 2`

Both preserve the signed-version behavior for high-bit transaction versions.

### 3.2 Mempool coin views

Both branches apply the same v2+ normalization in:

- `CCoinsViewMemPool::GetCoin()`
- `CCoinsViewMemPool::PackageAddTransaction()`

This keeps coins viewed from the mempool consistent with coins read from disk or received from peers.

### 3.3 What `Coin.nTime` means now

| Coin source | v1 transaction | v2+ transaction |
|---|---|---|
| Confirmed UTXO (`AddCoins`) | `tx.nTime` | `0` |
| Mempool UTXO view | `tx.nTime` | `0` |
| Peer/wire/disk transaction | serialized `tx.nTime` | always deserializes as `0` |

For v2+ coins, consumers that need an effective transaction time fall back to the containing block time. For example, PoS kernel code uses:

```cpp
coinPrev.nTime ? coinPrev.nTime : blockFrom->nTime
```

This is also why `const uint32_t coin_time = ... ? 0 : tx.nTime` matters for locally created transactions that may still have an in-memory non-zero `nTime`.

---

## 4. Current `CheckTxInputs()` Behavior

Both current branches have the same six-argument `CheckTxInputs()` signature:

```cpp
bool Consensus::CheckTxInputs(
    const CTransaction& tx,
    TxValidationState& state,
    const CCoinsViewCache& inputs,
    int nSpendHeight,
    CAmount& txfee,
    int64_t nBlockTime = 0);
```

Relevant behavior:

```cpp
int64_t nTimeTx = tx.nTime;
if (!nTimeTx && static_cast<int32_t>(tx.version) >= 2)
    nTimeTx = nBlockTime ? nBlockTime : GetAdjustedTimeSeconds();

const Consensus::Params& consensus = ::Params().GetConsensus();
const bool is_v3_2 = nBlockTime && consensus.IsProtocolV3_2(nBlockTime);
const int64_t nRuleTime = is_v3_2 ? nBlockTime : nTimeTx;
const int nMaturity = (is_v3_2 || consensus.IsProtocolV3_1(nTimeTx))
    ? consensus.nCoinbaseMaturity
    : 0;
```

### 4.1 Callers passing `nBlockTime`

**Block validation (`ConnectBlock`)**

```cpp
const int64_t nBlockTime =
    params.GetConsensus().IsProtocolV3_2(block.GetBlockTime())
        ? pindex->GetBlockTime()
        : 0;
```

So post-Protocol V3.2 block validation uses the block timestamp, not local wall-clock time. Pre-V3.2 blocks pass `0` and retain historical behavior.

**Mempool (`PreChecks`)**

```cpp
const CBlockIndex* const tip = m_active_chainstate.m_chain.Tip();
const int64_t nMempoolBlockTime = tip
    ? std::max<int64_t>(tip->GetBlockTime() + 1, GetAdjustedTimeSeconds())
    : GetAdjustedTimeSeconds();
```

**Mempool consistency check (`CTxMemPool::check`)**

Both branches pass `nBlockTime` into `CheckTxInputs()` from `CTxMemPool::check()`; the timestamp is supplied by the validation callers (`ActivateBestChainStep()` and `ProcessTransaction()`).

### 4.2 What remains true for v2 inputs

The `coin.nTime > nTimeTx` check is still present, but for v2+ inputs:

- `coin.nTime == 0`
- `nTimeTx` is either the supplied block time or the wall-clock fallback
- `0 > nTimeTx` is false

Therefore the timestamp check remains effectively a v1-input check. This is the deliberate legacy behavior; it is not what caused the original bug anymore because the left side is no longer populated from block time for v2 coins.

### 4.3 Maturity and fee rule selection

The deterministic `nBlockTime` path is also used to select Protocol V3.2 maturity and minimum-fee rules in block validation. The pre-V3.1 maturity behavior is preserved as `0` in the current code comment and logic.

---

## 5. Block/Miner/Wallet Time Rules

### 5.1 `CheckBlock()`

Current code gates `bad-tx-time` on Protocol V3.2 and applies it only to v1 transactions (28.4.2 shown; 26.2.2 uses `tx->nVersion`):

```cpp
if (consensusParams.IsProtocolV3_2(block.GetBlockTime()) &&
    static_cast<int32_t>(tx->version) < 2 &&
    tx->nTime &&
    block.GetBlockTime() < (int64_t)tx->nTime) {
    return state.Invalid(...);
}
```

Coinbase timestamp handling also checks only v1 coinbase time; v2+ transactions have no serialized `nTime`.

### 5.2 Miner and validation timestamp reads

The miner path restricts `tx.nTime` reads to v1 transactions:

- `GetMaxTransactionTime()`
- `BlockAssembler::TestPackageTransactions()`

This keeps v2+ transactions from influencing block timestamps through an in-memory field that disappears on the wire.

### 5.3 Wallet `nTimeSmart`

Wallet code uses `nTimeSmart` for transaction-time heuristics and for constructing `Coin` objects passed to signing. It is not the consensus UTXO `Coin.nTime`.

- Current `28.4.2` forces `nTimeSmart = blocktime` for confirmed coinstakes and includes v2-coinstake `nTime` recovery in wallet loading.
- Current `26.2.2` retains the older generic `ComputeTimeSmart()` behavior and does not contain those later v28-specific coinstake recovery additions.

Do **not** document the old invariant:

```text
Coin.nTime == block.nTime == wtx.nTimeSmart
```

It is false for current code:

- v2+ consensus `Coin.nTime` is `0`
- `wtx.nTimeSmart` is a wallet heuristic/time value and may be block time
- `block.nTime` is the header time

Those are separate concepts and should remain separate.

---

## 6. Coinstatsindex / Muhash Notes

Current `28.4.2` coinstatsindex work is coinstake-aware:

- `TxOutSer()` encodes `fCoinBase` and `fCoinStake` in separate low bits: `(height << 2) | coinbase_bit | coinstake_bit`
- `nTime` is intentionally excluded from the muhash serialization
- `fCoinStake` is structural and therefore deterministic across memory, disk, and peers
- `CCoinsStats` tracks coinstake output/input amounts for RPC reporting

Current `26.2.2` retains the older coinstatsindex format without that coinstake-aware extension.

Excluding `nTime` from the muhash is the safe design: including a time field would require every historical/locally-created coin to agree on exactly the same time and would make undo/reorg handling more fragile. The structural `fCoinStake` bit provides coinstake distinction without that dependency.

---

## 7. Witness Version Handling (Current 26.2.2 and 28.4.2)

### 7.1 Valid witness versions

The script encoding allows witness versions `0` through `16`:

- `OP_0` for v0
- `OP_1` through `OP_16` for v1–v16

Versions above 16 are not valid witness programs at the opcode layer. Bech32 address parsing also rejects versions above 16.

### 7.2 Solver and policy

Current solver behavior classifies non-zero unknown witness versions as `WITNESS_UNKNOWN`. The old Pay-to-Anchor special case is no longer handled by the current interpreter/solver path; a v1 anchor-shaped script is not given a special anyone-can-spend anchor rule in current code. (The helper methods may remain in script code for type checks/tests, but there is no active P2A consensus/policy branch in `VerifyWitnessProgram()` or `Solver()`.)

Policy rejects `WITNESS_UNKNOWN` outputs from standard mempool acceptance. `WITNESS_UNKNOWN` transactions are not a standard relay path.

### 7.3 Consensus creation and spending rules

Current branches use Protocol V3.2 gating rather than chain-type-specific Taproot/SegWit activation branches:

```cpp
if (chainman.GetConsensus().IsProtocolV3_2(block.GetBlockTime())) {
    for (const auto& tx : block.vtx) {
        for (const auto& txout : tx->vout) {
            if (txout.scriptPubKey.IsWitnessProgram(version, program) && version > 1) {
                return state.Invalid(..., "bad-unknown-witness-version", ...);
            }
        }
    }
}
```

`GetBlockScriptFlags()` similarly adds `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` under `IsProtocolV3_2(...)`. Native 32-byte v1 (Taproot) remains governed by `SCRIPT_VERIFY_TAPROOT` / the Taproot deployment, while the V3.2 flag covers the remaining unknown/upgradable witness cases as documented in the current source comments.

There is no current chain-type-specific legacy-testnet block in `ContextualCheckBlock()` matching the old account in this investigation.

### 7.4 Test coverage

Current tests cover `IsWitnessProgram_Valid`, `OP_16`/`WITNESS_UNKNOWN` solver behavior, invalid witness versions, unknown witness policy/consensus behavior, and the updated v2 coin `nTime` normalization. The old test names from the intermediate July code (`addcoins_v2_ntime_uses_block_time`) no longer exist.

---

## 8. Known Limitations and Follow-ups

1. **v2 time-warp check is intentionally bypassed**
   - `coin.nTime` is `0` for v2+ coins, so `coin.nTime > nTimeTx` never fires for v2 inputs.
   - This is legacy-compatible behavior and is not a regression from the current fix. If future code populates v2 `Coin.nTime` again, the historical block 5944947 failure class must be revisited.

2. **`nBlockTime` default remains `0`**
   - Production block-validation and mempool paths pass an explicit time.
   - Tests/fuzz callers that omit the parameter use the wall-clock fallback and therefore do not exercise the deterministic V3.2 path unless they pass a value.

3. **Regression tests differ by branch**
   - `28.4.2` contains `addcoins_v2_ntime_is_zero_restored` and `checktxinputs_v2_chained_in_same_block_restored` in `src/test/coins_tests.cpp`.
   - I did not find the equivalent tests in the `26.2.2` branch. Backporting them would make parity easier to maintain.

4. **Do not reintroduce `nBlockTime` into `AddCoins()` casually**
   - The current consensus-safe model stores `0` for v2+ coins and passes deterministic time only to `CheckTxInputs()` under the V3.2 rules.
   - Re-adding `nBlockTime` to `AddCoins()` without a consensus plan would recreate the original mismatch that broke block 5944947.

5. **Wallet/consensus `Coin` objects are not identical concepts**
   - Wallet signing constructs `Coin` objects with `nTimeSmart`.
   - Consensus UTXO `Coin` objects for v2+ outputs have `nTime == 0`.
   - Tests and future code must not assume those fields are equal.

---

## 9. Recommendations

1. Keep the current two-part design:
   - `AddCoins()` / mempool views store `0` for v2+ coins.
   - `CheckTxInputs()` receives deterministic block time under Protocol V3.2.
2. Remove the obsolete “re-apply Option A” and “restore the old invariant” guidance from any older notes; the current implementation is a later refinement, not the July state.
3. Backport the 28.4.2 regression tests to 26.2.2 if both branches are expected to stay aligned.
4. Document the limitation of the v2 timestamp check explicitly rather than claiming that it validates v2 coin age.
5. Keep P2A references out of current witness-version analysis unless the code paths are reinstated.

---

## Appendix A: Historical Timeline

| Date | Change / Event |
|---|---|
| Before v262 | v1 transactions carry `nTime`; no v2 transaction-time check existed. |
| v262 era | v2 transactions omit `nTime` on wire; `Coin.nTime` is effectively zero for v2 outputs. |
| July 1, 2026 | Intermediate change `002b58d84f` populates v2 `Coin.nTime` from block time during coinstatsindex work. |
| July 8, 2026 | Block `5944947` fails with `bad-txns-time-earlier-than-input` because block time is slightly ahead of wall clock. |
| July 17, 2026 | July fix reverts the intermediate coin-time change and restores v262 behavior. |
| Nov–Dec 2026 | Protocol V3.2 revisions add deterministic `nBlockTime` handling in `CheckTxInputs()`, normalize v2+ coin time to zero, update mempool/time-check callers, and guard v1-only `tx.nTime` checks across both branches. |
| Current | `26.2.2` and `28.4.2` share the core nTime/coin-time behavior described above, with branch-specific wallet/coinstatsindex history noted in this document. |

---

## Appendix B: Relevant Current Code Areas

| Area | Files |
|---|---|
| Coin creation and normalization | `src/coins.cpp`, `src/coins.h` |
| Mempool coin views and checks | `src/txmempool.cpp`, `src/validation.cpp` |
| Transaction input validation | `src/consensus/tx_verify.cpp`, `src/consensus/tx_verify.h` |
| Block and contextual validation | `src/validation.cpp` |
| Mining timestamp handling | `src/node/miner.cpp`, `src/node/miner.h` |
| Wallet time heuristics | `src/wallet/wallet.cpp`, `src/wallet/staking.cpp` |
| Coinstats/muhash behavior | `src/kernel/coinstats.cpp`, `src/kernel/coinstats.h`, `src/index/coinstatsindex.cpp` |
| Witness version handling | `src/script/script.cpp`, `src/script/solver.cpp`, `src/script/interpreter.cpp`, `src/policy/policy.cpp` |
