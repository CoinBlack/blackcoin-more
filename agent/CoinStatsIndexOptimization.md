# CoinStatsIndex — Coinstake Awareness & Performance Notes

## Overview

Blackcoin More `28.4.x` extends Bitcoin Core's `CoinStatsIndex` to be coinstake-aware for Proof-of-Stake (PoS) without modifying consensus rules or introducing `nTime` into the UTXO MuHash.

> **Critical Design Invariant — Do NOT Add `nTime` to `TxOutSer` or `AddCoins`:**  
> An earlier attempt (`002b58d84f`, reverted in `01e05165a4`) serialized `Coin::nTime` into `TxOutSer()` and passed `nBlockTime` into `AddCoins()`. Because v2 transactions do not serialize `nTime` on the wire (`tx.nTime == 0`), that change caused:
> 1. MuHash drift and reorg assertion crashes when undo data (`nTime == 0`) disagreed with newly created outputs (`block.nTime`).
> 2. Activation of the latent `coin.nTime > nTimeTx` check in `CheckTxInputs`, rejecting valid historical blocks with `bad-txns-time-earlier-than-input`.
>
> `TxOutSer()` intentionally hashes only structural, deterministic fields (`outpoint`, `nHeight`, `fCoinBase`, `fCoinStake`, `out`) and **never** `nTime`.

---

## Technical Implementation

### 1. MuHash Encoding (`src/kernel/coinstats.cpp`)

`TxOutSer()` packs `fCoinBase` in bit 0, `fCoinStake` in bit 1, and `nHeight` in bits 2–31:

```cpp
ss << static_cast<uint32_t>((coin.nHeight << 2) | (coin.fCoinBase ? 1u : 0u) | (coin.fCoinStake ? 2u : 0u));
```

- **Bit-identical to Qtum** (`(coin.nHeight << 2) + (fCoinBase ? 1u : 0u) + (fCoinStake ? 2u : 0u)`).
- **Differs from Bitcoin Core upstream**, which shifts by 1 bit (`(coin.nHeight << 1) + coin.fCoinBase`).
- **`nTime` excluded:** Keeps `MuHash3072` identical across in-memory coins, UTXO scans, and `rev*.dat` undo records.

### 2. UTXO Statistics Tracking (`src/kernel/coinstats.h`, `src/index/coinstatsindex.*`)

| Location | Field / Member | Type | Purpose |
|---|---|---|---|
| `src/kernel/coinstats.h` | `total_coinstake_amount` | `std::optional<CAmount>` | Cumulative gross coinstake output value (index path only) |
| `src/kernel/coinstats.h` | `total_coinstake_input_amount` | `std::optional<CAmount>` | Cumulative value of inputs spent by coinstake transactions (index path only) |
| `src/index/coinstatsindex.h` | `m_total_coinstake_amount` | `CAmount` | Running total of spendable coinstake outputs |
| `src/index/coinstatsindex.h` | `m_total_coinstake_input_amount` | `CAmount` | Running total of spent coinstake inputs |
| `src/index/coinstatsindex.cpp` | `DBVal::total_coinstake_amount` / `total_coinstake_input_amount` | `CAmount` | Persisted in LevelDB per block height/hash |

During `CustomAppend()` and `ReverseBlock()`, spendable outputs are split into three categories:
1. `tx->IsCoinBase()` → `m_total_coinbase_amount`
2. `tx->IsCoinStake()` → `m_total_coinstake_amount`
3. Regular transactions → `m_total_new_outputs_ex_coinbase_amount`

The direct non-index scan (`ComputeUTXOStats` / `ApplyStats`) does not compute `total_coinstake_amount` or `total_coinstake_input_amount`; those fields are index-only (as documented in `src/kernel/coinstats.h`).

### 3. Subsidy & Unclaimed Rewards Accounting (`src/index/coinstatsindex.cpp`)

- **Genesis block (`height == 0`):** Blackcoin's genesis coinbase value is `0 BLK` (while `GetBlockSubsidy(0)` returns `10,000 BLK`). `CustomAppend()` does not add `GetBlockSubsidy(0)` to `m_total_subsidy`; it walks genesis outputs directly.
- **PoW and PoSv3+ blocks:** Use `GetBlockSubsidy(height, consensus, is_pos)`. Regular transaction fees collected by the miner/staker cancel out in the conservation equation, so `unclaimed_rewards == 0` when full rewards + fees are claimed.
- **Pre-PoSv3 PoS blocks (`!IsProtocolV3(nTime)`):** Pre-PoSv3 PoS rewards were coin-age-based (`nSubsidy + nFees`). Because coinstake outputs also collect regular transaction fees, computing `effective_subsidy` as `coinstake_out - coinstake_in` previously double-counted regular tx fees as both `m_total_subsidy` and `m_total_unspendables_unclaimed_rewards` (pushing `total_unspendable_amount` to `39.22700000 BLK` by height `10,001` and `28,848.25436287 BLK` by height `900,000`).
  - **Fix:** Compute net newly created coins across the whole block (mirrored identically in `ReverseBlock()`):
    ```cpp
    const CAmount block_net_created = (m_total_amount - total_amount_before) +
                                      (m_total_unspendables_scripts - unspendables_scripts_before);
    effective_subsidy = std::max<CAmount>(0, block_net_created);
    ```
  - Regular tx fees cancel out cleanly (`unclaimed_rewards == 0`), `OP_RETURN` burns are still accounted in `m_total_unspendables_scripts`, and any uncollected fees (`block_net_created < 0`) still register as `unclaimed_rewards`.
  - **Live mainnet verification (rebuilt index):** Heights `10,001`, `20,025`, and `20,064` all report `unclaimed_rewards = 0.00000000` and `total_unspendable_amount = 0.00000000`, with identical `total_amount` and bit-for-bit identical `muhash` (`ba8937b7043ddaad6cc741c6ef55ac8fff875f2904e744aa31664ad260588df8` at height `10,001`).
  - *(Note: Nodes with an existing `indexes/coinstats` DB built prior to this fix will only reflect the corrected historical pre-PoSv3 `total_subsidy` / `total_unspendable_amount` after rebuilding the index. `muhash` and `total_amount` are unchanged.)*

### 4. RPC Integration (`src/rpc/blockchain.cpp`)

`gettxoutsetinfo` (when using `coinstatsindex`) exposes net coinstake reward + fees under `block_info.coinstake`:

```json
{
  "block_info": {
    "prevout_spent": "...",
    "coinbase": "...",
    "coinstake": "(coinstake_out_delta) - (coinstake_in_delta)",
    "new_outputs_ex_coinbase": "...",
    "unspendable": "...",
    "unspendables": {
      "genesis_block": "...",
      "scripts": "...",
      "unclaimed_rewards": "..."
    }
  }
}
```

> **Accounting note:** `block_info.coinstake` reports **net** `(coinstake_out - coinstake_in)`, whereas `block_info.prevout_spent` includes `coinstake_in` (and `new_outputs_ex_coinbase` excludes `coinstake_out`). Consequently, `new_outputs_ex_coinbase + coinbase + coinstake - prevout_spent` differs from `Δtotal_amount` by `-coinstake_in`.

### 5. Unit Tests (`src/test/coinstatsindex_tests.cpp`)

All 3 tests in `./test_blackmore -t coinstatsindex_tests` pass (`coinstatsindex_initial_sync`, `coinstatsindex_unclean_shutdown`, and `coinstatsindex_coinstake_awareness`). `coinstatsindex_coinstake_awareness` exercises `kernel::ApplyCoinHash` and `kernel::RemoveCoinHash` directly on `MuHash3072`:
- Verifies coinbase, coinstake, and regular `Coin`s at the same outpoint and height (including height `0`) hash to distinct digests.
- Verifies varying `Coin::nTime` produces the **identical** digest and that `ApplyCoinHash` / `RemoveCoinHash` with mismatched `nTime` values cleanly cancel back to the empty `MuHash3072` identity.
- Verifies `kernel::GetBogoSize()`.

---

## Comparison: Bitcoin Core `28.4` vs Qtum (`time/core28`) vs Blackcoin More `28.4.2`

| Aspect | Bitcoin Core `28.4` | Qtum (`time/core28`) | Blackcoin More `28.4.2` |
|---|---|---|---|
| `Coin` PoS fields | None | `fCoinStake` | `fCoinStake`, `nTime` |
| `TxOutSer` encoding | `(nHeight << 1) + fCoinBase` | `(nHeight << 2) + fCoinBase + 2*fCoinStake` | `(nHeight << 2) \| fCoinBase \| (fCoinStake << 1)` (bit-identical to Qtum) |
| `nTime` in MuHash | N/A | No | No |
| `coinstatsindex.cpp` diff vs Bitcoin | Baseline | 2 lines (passes `tx->IsCoinStake()` to `Coin`) | Coinstake output/input totals, pre-PoSv3 net-creation `effective_subsidy`, genesis output walk, no BIP30 field |
| `DBVal` schema | 13 fields (with BIP30) | Identical to Bitcoin Core | 14 fields (replaces BIP30 with coinstake output & input totals) |
| `gettxoutsetinfo` RPC | Standard `block_info` | Identical to Bitcoin Core | Adds `block_info.coinstake` |
| `MuHash3072` (`src/crypto/muhash.cpp`) | Upstream | Identical | Byte-for-byte identical |

---

## Performance Analysis: Why Initial `CoinStatsIndex` Sync Is Slow

`CoinStatsIndex` sync speed is governed by the same bottlenecks as Bitcoin Core and Qtum, amplified ~7× by Blackcoin's higher block count (~6.1M+ blocks vs Bitcoin's ~870k):

1. **Dominant CPU bottleneck — `MuHash3072::Finalize()` every block (`src/index/coinstatsindex.cpp`):**
   - `CustomAppend()` calls `m_muhash.Finalize(out)` → `Num3072::Divide()` → `Num3072::GetInverse()` (`src/crypto/muhash.cpp`) on **every single block**, executing **3,071 squarings + 25 multiplications** of 3072-bit integers (~3.6M 128-bit mul-adds per block), even for tiny 1–2 tx PoS blocks (and even when `m_denominator == 1`, since `Divide()` has no identity fast path).
   - Over 6.1M+ blocks, that is 6.1M+ full 3072-bit modular inversions during initial catch-up (measured live at ~180 blocks/sec, ~5.5 ms/block, ~9.5 hours for a full mainnet rebuild).
2. **Per-block LevelDB and disk I/O overhead:**
   - `src/init.cpp` constructs `CoinStatsIndex` with `cache_size = 0`.
   - Every block performs `ReadBlockFromDisk` (`blk*.dat`), `UndoReadFromDisk` (`rev*.dat`), a LevelDB `Read(DBHeightKey(height - 1))` purely for a prev-hash sanity check, and an unbatched `m_db->Write(DBHeightKey(height), value)`.

### Safe Future Optimizations (Zero DB-Format or Semantic Changes)

If faster initial `coinstatsindex` catch-up becomes a priority:
1. **Montgomery batch inversion during `ThreadSync` catch-up:** Accumulate per-block `(numerator, denominator)` deltas over batches of `N` blocks (e.g. `N = 1000`) and invert all `N` denominators with **1** `GetInverse()` + `3*N` multiplications instead of `N` inversions, producing bit-for-bit identical per-height `muhash` DB entries.
2. **Batch LevelDB writes + in-memory `m_last_block_hash`:** Flush height records via `CDBBatch` during initial sync (e.g. every commit interval) and validate `expected_block_hash` against a cached member instead of calling `m_db->Read(height - 1)` on every block.
3. **Non-zero LevelDB cache + `Num3072::Divide` identity fast path:** Pass a modest LevelDB cache size when constructing `CoinStatsIndex` and skip `GetInverse()` when `m_denominator == 1`.
