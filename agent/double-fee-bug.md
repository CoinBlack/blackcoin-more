# Blackcoin More Double-Fee Bug & Mainnet Incident Report

> **At-a-Glance Summary (30-Second Read)**
> - **Status:** **FIXED & ACTIVE** via **Proof-of-Stake Protocol V3.2** (block **`6,131,097`**, `2026-11-30 13:00:32 UTC`).
> - **Affected versions:** `v22.x` through `v26.2.0` and `v28.4.0` (plus unpatched forks).
> - **Fixed versions:** [**`v26.2.1+`** and **`v28.4.1+`**](https://blackcoinmore.org) *(upcoming `v26.2.2` / `v28.4.2` also add a hardened V3.2 checkpoint at `6,132,000`)*.
> - **Net unbacked inflation:** **`+24,801.26 BLK`** (~`0.038%` of supply) — `+33,878.87 BLK` minted across 7 pre-V3.2 blocks, minus `9,077.61 BLK` permanently burned by the dev-fund wallet.
> - **Post-V3.2 split:** At block **`6,131,636`** (`2026-11-30 23:05:20 UTC`), the attacker tried again. Upgraded nodes rejected it; unupgraded nodes accepted it and split onto an invalid chain *(see [Stuck on the Wrong Chain? How to Fix Your Blackcoin More Node](https://blog.blackcoin.nl/stuck-on-the-wrong-chain-how-to-fix-your-blackcoin-more-node/))*.
> - **Where the funds are (verified `2026-12-16`, `H=6,151,401`):** Still **100% unspent on-chain** — none have moved to an exchange (`16,208.58 BLK` on original attacker addresses + `17,117.58 BLK` on `BSUgbg...` from the Dec 3 fee-sweep + `3,360.26 BLK` on `B8BfJFYu...` from a Dec 12 high-fee tx; zero post-V3.2 inflation).

---

## 1. How the Bug Worked (Plain English)

In one line: **normal transaction fees were accidentally added to `nFees` twice (`2×`) during block validation.**

```text
Attacker pays self-tx fee:   -F BLK
Broken validation counts:    2 × F BLK
Attacker claims coinstake:  +2F + 1.5 BLK
-----------------------------------------
Net profit out of thin air:  +F BLK per winning block
```

### How It Entered the Code (`e843e0c1ea`, `2022-10-29`)

It was a classic merge regression during the **Core 0.13 (`2.13.x`) → Core 22.x** rebase:

1. **Old Blackcoin (`2.13` / Core `0.13`, `src/main.cpp:2554-2560`):** `CheckInputs()` did **not** return `txfee`, so Blackcoin summed `nFees` manually once inside `ConnectBlock()`. No bug existed.
2. **Upstream Bitcoin Core `22.x`:** `Consensus::CheckTxInputs()` was refactored to return `txfee`, and `ConnectBlock()` added `nFees += txfee;` right after it.
3. **The 2022 merge (`e843e0c1ea`, `src/validation.cpp:1634-1680`):** Kept Bitcoin Core's new `nFees += txfee;` **and** kept Blackcoin's old `nFees += view.GetValueIn(tx) - tx.GetValueOut();` 35 lines lower:

```cpp
// 1st addition (from Bitcoin Core 22.x):
if (!Consensus::CheckTxInputs(tx, tx_state, view, pindex->nHeight, txfee, ...)) { ... }
nFees += txfee;

// 2nd addition (carried over from Blackcoin 2.13 / Core 0.13):
if (tx.IsCoinStake())
    nActualStakeReward = tx.GetValueOut() - view.GetValueIn(tx);
else
    nFees += view.GetValueIn(tx) - tx.GetValueOut(); // <-- BUG: counted a 2nd time!
```

Then `ConnectBlock()` checked `nActualStakeReward <= nFees + 1.5 BLK` (`src/validation.cpp`) without checking total block outputs against total block inputs.

### Why It Stayed Hidden for 4 Years (2022–2026)

- **Honest stakers only claimed `1×` fees:** `CreateNewBlock()` / `CreateCoinStake()` calculated fees correctly (once).
- **Wallets cap fees:** Standard RPCs enforce `DEFAULT_TRANSACTION_MAXFEE = 1 BLK` and `DEFAULT_MAX_RAW_TX_FEE_RATE = 0.1 BLK/kB`, so normal block fees were tiny (~`0.01 BLK`).
- **Private inclusion required:** Exploiting it required a modified staker that held a huge-fee self-transaction privately until that node won a PoS block.
- **Verified clean history:** `coinstatsindex` confirms **zero inflation** across all `112,128` blocks from `H=6,000,000` through `H=6,112,128` (`delta total_unspendable = +0.00000001`).

---

## 2. Mainnet Incident Timeline (7 Phases)

All heights, hashes, and amounts below were verified directly via mainnet RPC (`txindex` + `coinstatsindex`).

### Phase 1 — Exchange Funding & Setup (`2026-11-15` – `2026-11-21`)

- **`H=6,112,129`** (`2026-11-15 18:45 UTC`, `88536d71...`): Attacker consolidated 4 exchange inputs (`10,336.97351200 BLK`), hopping through 3 addresses (`BDZ22QiB...` → `BSe1HMvA...` → `BHSvwdPe...`, heights `6,112,129` / `6,112,140` / `6,112,184`).
- **`H=6,113,115`** (`2026-11-16 13:14 UTC`): Split `10,330.97 BLK` into four staking UTXOs (`3000`, `3000`, `3000`, `1000 BLK`) on **`BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw`** + `330.97 BLK` change (`BHLUd1n...`).
- **`H=6,118,945` & `6,119,446`** (`2026-11-21`): One normal test stake (`0` inflation) followed by re-splitting inputs to pair staking UTXOs with self-fee UTXOs.

---

### Phase 2 — Seven Pre-V3.2 Exploit Blocks (`2026-11-21` – `2026-11-29`)

Starting at `H=6,119,547`, the attacker compounded their balance across **7 winning PoS blocks**. In each block, their modified staker placed a huge-fee self-tx sending change to **`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`**, claimed `2×` the fee in the coinstake (to **`BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw`**, or **`BK9nPwq2...`** in block `6,121,851`), and even included the standard `0.30 BLK` dev-fund output:

| # | Height | Timestamp (UTC) | Block Hash | Stake In → Out (BLK) | Self-Tx Fee / **Net Inflated (BLK)** |
| :-: | ---: | :--- | :--- | :--- | ---: |
| 1 | `6,119,547` | `2026-11-21 13:20` | `c10aed48e1f4cb87...` | `1,500.60 → 7,500.11` | **`+2,999.00000000`** |
| 2 | `6,121,192` | `2026-11-22 20:01` | `bd32521bd672c025...` | `3,749.91 → 7,639.81` | **`+1,944.19397666`** |
| 3 | `6,121,851` | `2026-11-23 08:13` | `b44db565c5288a72...` | `1,499.60 → 6,593.30` | **`+2,546.09598444`** |
| 4 | `6,123,835` | `2026-11-24 21:04` | `80465ece35ea16ea...` | `1,500.61 → 12,734.22` | **`+5,616.04965111`** |
| 5 | `6,124,583` | `2026-11-25 11:06` | `fad99495e0832121...` | `6,366.95 → 17,076.90` | **`+5,354.22064849`** |
| 6 | `6,127,636` | `2026-11-27 20:16` | `e37ea27bdb54f295...` | `3,819.76 → 15,542.46` | **`+5,860.59450386`** |
| 7 | `6,129,368` | `2026-11-29 04:42` | `128e307319ed482a...` | `7,771.09 → 26,890.03` | **`+9,558.71794826`** |
| | | | | **Gross Inflated (7 blocks)** | **`+33,878.87271282`** |

---

### Phase 3 — Attempt #8 Leaked & Dev-Fund Burn (`2026-11-29` – `2026-11-30`)

- **`H=6,130,396`** (`2026-11-29 23:53 UTC`, `e5b1f83f...`): The attacker's 8th attempt (`8,791.48 → 126.59 BLK`, **fee = `8,664.89397412 BLK`**) leaked into the public mempool. The honest dev-fund staker (`BKDvboD1...`, staking `411.21 BLK`) won the block and claimed only **`1×` fees** (`0` inflation, `9,077.61334412 BLK` total output).
- **`H=6,130,921`** (`2026-11-30 09:42 UTC`, `6e5de60f...`, tx `553db0d581743da9387c150546307a5cb7df9d6338e06515c69fa729ec8c56f9`): Right after 500-block maturity, the dev-fund owner permanently **burned the entire `9,077.61289112 BLK`** coinstake via `OP_RETURN "Blackcoin More Protocol v3.2"` (`6a1c426c61636b636f696e204d6f72652050726f746f636f6c2076332e32`).

---

### Phase 4 — Protocol V3.2 Activates (`2026-11-30 13:00:32 UTC`)

- **`H=6,131,096`** (`13:00:00 UTC`, `eb777df9...`): Final pre-V3.2 block (`nTime == 1796043600`).
- **`H=6,131,097`** (`13:00:32 UTC`, `28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68`): **First Protocol V3.2 block (`nTime > 1796043600`).** Double-fee bug permanently sealed on mainnet.

---

### Phase 5 — Post-V3.2 Exploit Attempt & Chain Split (`2026-11-30 23:05:20 UTC`)

Ten hours after V3.2 activated, right after the last shared block **`6,131,635`** (`abaaa1ea...`), the attacker broadcast another double-fee exploit block at **`H=6,131,636`** (`2eb4f5cae50e962e1b53a6b8086ff58e4148424e3448d074428ace7ef4fb7089`):

- **Inputs used:** All 3 large attacker UTXOs (`13,444.86` coinstake + `13,444.87` fee-tx `18de24c6...` paying `11,054.88 BLK` fee + `8,538.31` fee-tx `37e07c67...` paying `5,527.44 BLK` fee).
- **Attempted reward:** Claimed `22,111.27528169 BLK` on `16,582.32 BLK` of fees (**`~+5,527 BLK` unbacked inflation**).
- **Outcome:**
  - **Upgraded nodes ([`v26.2.1+` / `v28.4.1+`](https://blackcoinmore.org)):** Immediately **rejected** `2eb4f5ca...` (`status=invalid`) and continued on valid block **`6,131,636`** (`6c4cf9de86d9791779f6be345b0679b55e5482c6a10151aaff08b534b7d30352`).
  - **Unupgraded nodes (`v22.x`–`v26.2.0`, `v28.4.0`, etc.):** Accepted `2eb4f5ca...` and forked onto an invalid side-chain *(recovery guide: [Stuck on the Wrong Chain? How to Fix Your Blackcoin More Node](https://blog.blackcoin.nl/stuck-on-the-wrong-chain-how-to-fix-your-blackcoin-more-node/))*.

---

### Phase 6 — Dec 3 Replay / Fee-Sweep on V3.2 (`2026-12-03 19:20:00 UTC`)

Three days after the split, both signed high-fee transactions from the rejected fork block `2eb4f5ca...` (`18de24c6...` and `37e07c67...`) were mined **together** at positions `[2]` and `[3]` of valid V3.2 block **`6,135,278`** (`5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04`):

- **Zero inflation:** Protocol V3.2 enforced `1×` fees strictly (`reward = 16,583.83323777 BLK` = `16,582.32419377` attacker fees + normal fees + `1.50` subsidy).
- **Winner (`BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT`):** An aged UTXO (`534.05 BLK`) with staking history back to March 2021 (`H=3,460,743`), split into two `8,558.79 BLK` outputs (`17,117.58 BLK` total).
- **On-chain observation:** It is unknown whether `BSUgbg...` belongs to an independent 2021 staker who swept the publicly exposed fork transactions or is linked to the attacker; notably, both `8,558.79 BLK` outputs have remained unspent and have not staked since Dec 3, so they are listed separately below for completeness.

---

### Phase 7 — Dec 12 Second High-Fee Transfer on V3.2 (`2026-12-12 08:04:00 UTC`)

Nine days later, the same attacker address **`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`** spent its `3,010.86732806 BLK` change output (`37e07c67...:0` from block `6,135,278`) in transaction **`ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c`**, included in valid V3.2 block **`6,146,226`** (`9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542`):

- **Transaction details:** Sent `247.14662910 BLK` back to `BNEUbSDg...` and paid a **`2,763.72069896 BLK`** fee.
- **Zero inflation:** Protocol V3.2 enforced `1×` fees strictly (`reward = 2,765.22683596 BLK` = `2,763.72069896` attacker fee + `0.00613700` normal fees + `1.50` subsidy; `0.30 BLK` dev-fund output + `3,359.04661386 BLK` split into two `1,679.52 BLK` outputs from the `594.11977790 BLK` staked input).
- **Winner (`B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD`):** A long-history address (`1,223` historical txs) that had been inactive since block `6,106,027` (~33 days earlier) and resumed staking right at block `6,146,226` (staking 6 additional blocks afterward, including restaking `e2e2d419...:2` at block `6,146,999` into two `840.37 BLK` outputs).
- **On-chain observation:** Because `ff3ccdfe...` spends an output controlled by `BNEUbSDg...`, it is assumed to originate from the same attacker. As with `BSUgbg...`, it cannot be determined from on-chain data alone whether `B8BfJFYu...` belongs to the attacker or to an independent returning staker; its `6,146,226` outputs are tracked separately below for completeness.

---

## 3. Supply Reconciliation Receipt (`H=6,112,128` → `H=6,130,971`)

Across the entire `18,843`-block pre-V3.2 window (`coinstatsindex` verified; **zero inflation** after `H=6,131,097`):

| Item | Amount (BLK) | Notes |
| :--- | ---: | :--- |
| Gross exploit inflation (7 blocks, Phase 2) | **`+33,878.87271282`** | Strictly above normal `1.5 BLK`/block subsidy |
| Less dev-fund `OP_RETURN` burn (`H=6,130,921`) | **`-9,077.61289112`** | `8,664.89` leaked fee + `411.21` dev principal + `1.50` subsidy + `0.01` net fees |
| **Net unbacked supply inflation** | **`+24,801.25982170`** | **~`0.038%`** of circulating supply (`~64.6M BLK`) |

*(Raw `coinstatsindex` check: `total_amount` went from `64,545,102.32846056` at `H=6,112,128` to `64,598,168.08828226` at `H=6,130,971` = `+53,065.75982170 BLK` vs. expected normal emission `18,843 × 1.5 = +28,264.50000000 BLK` → exact difference **`+24,801.25982170 BLK`**.)*

---

## 4. Current Location of Funds on V3.2 (Verified `2026-12-16`, `H=6,151,401`)

**100% of the coins remain unspent on-chain** (other than one normal PoS restake of `e2e2d419...:2` onto the same address) — none have moved to an exchange.

### A. Directly Controlled Attacker UTXOs

| Address | Outpoint (`txid:vout`) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| `BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw` | `f7ce044ed5751566695484375f52bee8b3863939a95477ddb89eba727de415e3:1` | `6,129,368` | `13,444.86000000` | **UNSPENT** |
| `BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g` | `5635567f803b99625958110673f2a5178e21a09054ee3a838c774feb63364beb:0` | `6,130,396` | `126.58524816` | **UNSPENT** |
| `BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g` | `18de24c67c857d4c2c3e4c342b3efd37137e52e2e88d8964ba7e26272f08e9fa:0` | `6,135,278` | `2,389.98882171` | **UNSPENT** |
| `BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g` | `ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c:0` | `6,146,226` | `247.14662910` | **UNSPENT** |
| **Subtotal (Direct)** | *(down `2,763.72069896` from `18,972.30139793` after `ff3ccdfe...` fee)* | | **`16,208.58069897`** | **UNSPENT** |

### B. Block `6,135,278` Fee-Sweep Outputs (Attribution Unknown — Listed for Completeness)

| Address | Outpoint (`txid:vout`) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| `BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT` | `a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab:1` | `6,135,278` | `8,558.79000000` | **UNSPENT** |
| `BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT` | `a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab:2` | `6,135,278` | `8,558.79323777` | **UNSPENT** |
| **Subtotal (`6,135,278`)** | *(includes `534.05` staked input + `16,582.32` attacker fees)* | | **`17,117.58323777`** | **UNSPENT** |

### C. Block `6,146,226` Fee-Sweep Outputs (Attribution Unknown — Listed for Completeness)

| Address | Outpoint (`txid:vout`) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| `B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD` | `e2e2d419bcff67139d79692d253f3a5398ec3a10ad444cf03dc41173a3fc7c32:1` | `6,146,226` | `1,679.52000000` | **UNSPENT** |
| `B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD` | `40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9:1` | `6,146,999` | `840.37000000` | **UNSPENT** |
| `B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD` | `40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9:2` | `6,146,999` | `840.37405586` | **UNSPENT** |
| **Subtotal (`6,146,226` lineage)** | *(includes `594.12` staked input + `2,763.72` attacker fee; `:2` restaked at `6,146,999`)* | | **`3,360.26405586`** | **UNSPENT** |

---

## 5. The Technical Fix: Protocol V3.2 & Checkpoint Hardening

Implemented in [**`v26.2.1+`**](https://blackcoinmore.org) (`src/validation.cpp`; commits `9c061979a2`, `fc2ed075c4`, `d71926534a`) and [**`v28.4.1+`**](https://blackcoinmore.org) (`src/validation.cpp`; commits `5062d92893`, `87bf9236c8`, `e5ef59148c`), enforced for every block with `block.GetBlockTime() > 1796043600` (`IsProtocolV3_2`):

1. **Removed the duplicate fee addition** (legacy pre-V3.2 replay branch kept only for historical blocks `<= 1796043600`):
   ```cpp
   if (tx.IsCoinStake()) {
       nActualStakeReward = tx.GetValueOut() - view.GetValueIn(tx);
   } else if (!params.GetConsensus().IsProtocolV3_2(block.GetBlockTime())) {
       // Legacy pre-V3.2 replay only
       ...
       nFees += extra_fee;
   }
   ```
2. **Added a block-level conservation-of-money invariant (`bad-blk-inflation`):**
   ```cpp
   if (params.GetConsensus().IsProtocolV3_2(block.GetBlockTime())) {
       const CAmount subsidy = GetBlockSubsidy(pindex->nHeight, params.GetConsensus(), block.IsProofOfStake());
       if (total_block_out > total_block_in + arith_uint256(static_cast<uint64_t>(subsidy))) {
           return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-blk-inflation");
       }
   }
   ```
3. **Zero MTP activation lag:** Post-V2 `GetMedianTimePast()` returns `GetBlockTime()` (`src/chain.h:312-316`) and `ContextualCheckBlockHeader()` enforces strictly increasing timestamps, so block **`6,131,097`** (`nTime = 1796043632`) permanently locked mainnet into V3.2 with no rollback window.
4. **Hardened V3.2 checkpoint (upcoming `v28.4.2` / `v26.2.2`):** Adds a mainnet checkpoint at block **`6,132,000`** (`ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70`, with matching `defaultAssumeValid` and `nMinimumChainWork`) enforced directly in `AcceptBlockHeader()` so unupgraded fork peers are rejected automatically during header sync.
