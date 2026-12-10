# Staker Timing and Wake/Sleep Design

This document describes the staking timing logic in Blackcoin More, which uses a single-responsibility design for computing sleep boundaries (applied via the Staker Timing Refactor).

---

## Overview

Three mechanisms ensure the staker sleeps correctly and searches each 16-second protocol window exactly once:

1. **`updatedBlockTip()`** — Pure wake signal. Sets `m_new_block_arrived = true` and notifies `cv_new_block`.
2. **`MsUntilNextWindow()`** — Core timing primitive in `miner.cpp` that calculates the milliseconds until the next 16-second window, strictly advancing past the chain's Median Time Past (MTP).
3. **Timer guard** — Per-wallet timestamp + tip barrier (`m_last_coin_stake_search_time`, `m_last_coin_stake_search_tip`) inside `CreateNewBlock()` that prevents re-searching the same 16-second window on the same tip while allowing immediate re-search on a new tip.

---

## 1. `updatedBlockTip()` — Pure Wake Signal

**File:** `src/wallet/wallet.cpp`

```cpp
void CWallet::updatedBlockTip()
{
    m_best_block_time = GetTime();

    if (chain().isInitialBlockDownload()) {
        return;
    }

    if (m_enabled_staking) {
        // blackcoin: safety bump logic moved to miner.cpp
        {
            std::lock_guard<std::mutex> lock(cv_block_mutex);
            m_new_block_arrived.store(true);
        }
        cv_new_block.notify_one();
        LogPrint(BCLog::COINSTAKE, "[%s] WakeOnBlock: staker notified to wake, mtp=%d\n",
                 GetName(),
                 chain().getTip() ? chain().getTip()->GetMedianTimePast() : 0);
    }
}
```

- Updates `m_best_block_time` for wallet rebroadcast scheduling.
- Ignores notifications during IBD or when `m_enabled_staking` is false.
- Wakes the staker thread via condition variable `cv_new_block`.
- **No timing math**: The wallet does not attempt to calculate sleep durations or boundaries. It only wakes the staker.

---

## 2. Wake/Sleep Primitive

**File:** `src/node/miner.cpp`

```cpp
bool SleepStaker(CWallet *pwallet, uint64_t milliseconds) {
    std::unique_lock<std::mutex> lock(pwallet->cv_block_mutex);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);

    if (pwallet->m_new_block_arrived.exchange(false)) return true;

    while (std::chrono::steady_clock::now() < deadline) {
        if (pwallet->IsStakeClosing()) return false;

        auto result = pwallet->cv_new_block.wait_until(lock, deadline);

        if (result == std::cv_status::no_timeout) {
            if (pwallet->m_new_block_arrived.exchange(false)) return true;
        }
    }

    return !pwallet->IsStakeClosing();
}
```

Sleeps for the requested duration unless a new block arrives (`cv_new_block` notified) or the staker is shutting down (`IsStakeClosing()`). It is the only sleep primitive used by `PoSMiner()`.

---

## 3. `MsUntilNextWindow()` — Boundary Calculation

**File:** `src/node/miner.cpp`

```cpp
int64_t MsUntilNextWindow(const Consensus::Params& consensus, int64_t mtp)
{
    const int64_t now_ms = TicksSinceEpoch<std::chrono::milliseconds>(NodeClock::now());
    const int64_t now = now_ms / 1000;
    int64_t nextBoundary = (now & ~consensus.nStakeTimestampMask)
                         + (consensus.nStakeTimestampMask + 1);

    // Advance past MTP. Block timestamp must be strictly greater than MTP.
    while (nextBoundary <= mtp)
        nextBoundary += (consensus.nStakeTimestampMask + 1);

    // Wake 50ms into the next 16s window so GetAdjustedTimeSeconds() has ticked
    // past nextBoundary without drifting up to 999ms late on every cycle.
    return std::max<int64_t>(50, nextBoundary * 1000 - now_ms + 50);
}
```

This helper handles all staking timing logic. It uses millisecond-precision `NodeClock::now()` to mask the current time to the active 16-second boundary, advances past the chain's Median Time Past (MTP), and wakes 50ms into the next window (with a 50ms minimum floor to prevent spin-loops).

If the MTP is pushed far into the future (e.g. by a malicious peer), this function will return a very large sleep duration. This is safe and intended: the staker cannot possibly create a valid block until that time passes anyway. If the chain reorganizes to a normal MTP, `updatedBlockTip()` fires and instantly wakes the staker out of its sleep via `cv_new_block`.

---

## 4. Timer Guard

**File:** `src/node/miner.cpp`

```cpp
int64_t nSearchTime = txCoinStake.nTime;

// Skip staking attempts if search time has not advanced past the current MTP.
if (nSearchTime <= pindexPrev->GetMedianTimePast()) {
    if (pwallet->m_last_coin_stake_search_time > 0 && nSearchTime > pwallet->m_last_coin_stake_search_time) {
        pwallet->m_last_coin_stake_search_interval = nSearchTime - pwallet->m_last_coin_stake_search_time;
    }
    pwallet->m_last_coin_stake_search_time = nSearchTime;
    pwallet->m_last_coin_stake_search_tip = pindexPrev->GetBlockHash();
    *pfPoSCancel = true;
    return nullptr;
}

uint256 currentTipHash = pindexPrev->GetBlockHash();
if (nSearchTime > pwallet->m_last_coin_stake_search_time ||
    (nSearchTime == pwallet->m_last_coin_stake_search_time &&
     currentTipHash != pwallet->m_last_coin_stake_search_tip)) {
    if (nSearchTime - pindexPrev->GetMedianTimePast() < 2) {
        LogPrint(BCLog::COINSTAKE, "[%s] WARNING: Close MTP collision detected...\n", ...);
    }

    if (wallet::CreateCoinStake(*pwallet, pblock->nBits, 1, txCoinStake, nFees, destination)) {
        // ... coinstake found ...
    }
    if (pwallet->m_last_coin_stake_search_time > 0 && nSearchTime > pwallet->m_last_coin_stake_search_time) {
        pwallet->m_last_coin_stake_search_interval = nSearchTime - pwallet->m_last_coin_stake_search_time;
    }
    pwallet->m_last_coin_stake_search_time = nSearchTime;
    pwallet->m_last_coin_stake_search_tip = currentTipHash;
}
```

The timer guard (`nSearchTime > m_last_coin_stake_search_time`, or same `nSearchTime` with a new `currentTipHash`) plus the `nSearchTime <= MTP` early bailout prevents tight-looping and duplicate searches on the same tip/window, while still allowing an immediate re-search when a new block arrives mid-window.

---

## 5. `PoSMiner()` Sleep Paths

**File:** `src/node/miner.cpp`

### 5a. Failed coinstake (`fPoSCancel`)

```cpp
if (fPoSCancel == true)
{
    int64_t sleepTime = MsUntilNextWindow(Params().GetConsensus(), pindexPrev->GetMedianTimePast());

    if (!SleepStaker(pwallet, sleepTime))
        return;

    continue;
}
```

When no kernel is found for the current window, the thread sleeps directly until the next valid 16-second boundary via `MsUntilNextWindow()` (which enforces a 50ms minimum floor and wakes 50ms into the next window). Avoiding `pos_timio` here keeps large-UTXO wallets aligned with the 16-second staking windows; `pos_timio` is reserved for the fallback sleep at the bottom of the loop.

### 5b. After successful block

```cpp
ProcessBlockFound(pblock, pwallet->chain().chainman());
// Rest after successful block
const int64_t tipMtp = WITH_LOCK(cs_main, const CBlockIndex* tip = pwallet->chain().getTip(); return tip ? tip->GetMedianTimePast() : pblock->GetBlockTime());
uint64_t stakerRestTime = MsUntilNextWindow(Params().GetConsensus(), tipMtp);
if (!SleepStaker(pwallet, stakerRestTime))
    return;
continue;
```

After successfully finding and broadcasting a block, the staker immediately rests until the next valid staking window begins.

### 5c. Pre-Search Pauses (Rescan, IBD, Disconnected)

Before attempting to stake, `PoSMiner` checks for unstable or unsynced states:
- **`IsLocked()` / `!m_enabled_staking`**: Pauses (5s) if the wallet is locked or staking is disabled for that wallet.
- **`IsScanning()`**: Pauses (5s) while the wallet is actively rescanning the blockchain and UTXOs are in flux.
- **`m_importing` / `!m_blockfiles_indexed`**: Pauses (5s) during `-reindex` or `-loadblock`.
- **`getNodeCount(Both) == 0` / `isInitialBlockDownload()`**: Pauses (10s) if disconnected or in IBD (skipped on regtest via `MineBlocksOnDemand()`).
- **`GuessVerificationProgress(...) < 0.996`**: Pauses (10s) until chain verification progress reaches at least 99.6%.

These pauses happen *before* any UTXOs are evaluated, ensuring the staker never operates on an inconsistent `mapWallet` or obsolete chain.

---

## 6. Files Involved

| File | Role |
|---|---|
| `src/wallet/wallet.cpp` | `updatedBlockTip()` — pure wake signal |
| `src/wallet/wallet.h` | `cv_new_block`, `cv_block_mutex`, `m_new_block_arrived`, `m_last_coin_stake_search_time`, `m_last_coin_stake_search_tip` |
| `src/node/miner.cpp` | `MsUntilNextWindow()`, `SleepStaker()`, `CreateNewBlock()` (timer guard), `PoSMiner()` (sleep paths) |
| `src/node/miner.h` | `DEFAULT_STAKETIMIO` |
