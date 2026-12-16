# Blackcoin More Double-Fee Bug & Mainnet Incident Report

> **At-a-Glance Summary (30-Second Read)**
> - **Status:** **FIXED & ACTIVE** via **Proof-of-Stake Protocol V3.2** (block [**`6,131,097`**](https://chainz.cryptoid.info/blk/block.dws?28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68), `2026-11-30 13:00:32 UTC`).
> - **Affected versions:** `v22.x` through `v26.2.0` and `v28.4.0` (plus unpatched forks).
> - **Fixed versions:** [**`v26.2.1+`** and **`v28.4.1+`**](https://blackcoinmore.org) *(upcoming `v26.2.2` / `v28.4.2` also add a hardened V3.2 checkpoint at [`6,132,000`](https://chainz.cryptoid.info/blk/block.dws?ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70))*.
> - **Net unbacked inflation:** **`+24,801.26 BLK`** (~`0.038%` of supply) — `+33,878.87 BLK` minted across 7 pre-V3.2 blocks, minus `9,077.61 BLK` permanently burned by the dev-fund wallet.
> - **Post-V3.2 split:** At block [**`6,131,636`**](https://chainz.cryptoid.info/blk/block.dws?6c4cf9de86d9791779f6be345b0679b55e5482c6a10151aaff08b534b7d30352) (`2026-11-30 23:05:20 UTC`), the attacker tried again. Upgraded nodes rejected it; unupgraded nodes accepted it and split onto an invalid chain *(see [Stuck on the Wrong Chain? How to Fix Your Blackcoin More Node](https://blog.blackcoin.nl/stuck-on-the-wrong-chain-how-to-fix-your-blackcoin-more-node/))*.
> - **Where the funds are (verified `2026-12-16`, `H=6,151,401`):** Still **100% unspent on-chain** — none have moved to an exchange (`16,208.58 BLK` on original attacker addresses + `17,117.58 BLK` on [`BSUgbg...`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT) from the Dec 3 fee-sweep + `3,360.26 BLK` on [`B8BfJFYu...`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD) from a Dec 12 high-fee tx; zero post-V3.2 inflation).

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

- [**`H=6,112,129`**](https://chainz.cryptoid.info/blk/block.dws?16dcbaf99ff50ff44f26aa1616ab85c0f0353be1a52352e9b31ad6d514f5c82d) (`2026-11-15 18:45 UTC`, tx [`88536d71...`](https://chainz.cryptoid.info/blk/tx.dws?88536d71efac22c04f540c88b2a8e5e03939e1fa72d9c4c9139d6a64a8660285)): Attacker consolidated 4 exchange inputs (`10,336.97351200 BLK`), hopping through 3 addresses ([`BDZ22QiB...`](https://chainz.cryptoid.info/blk/address.dws?BDZ22QiBcQXCKGRiEN9iFwgNEav8rTnZhB) → [`BSe1HMvA...`](https://chainz.cryptoid.info/blk/address.dws?BSe1HMvArrf2dRZzSYkSdHf8tzf6BAfhgD) → [`BHSvwdPe...`](https://chainz.cryptoid.info/blk/address.dws?BHSvwdPe99Nz8ck8CbcZJQdk6vmiWv5e9r), heights [`6,112,129`](https://chainz.cryptoid.info/blk/block.dws?16dcbaf99ff50ff44f26aa1616ab85c0f0353be1a52352e9b31ad6d514f5c82d) / [`6,112,140`](https://chainz.cryptoid.info/blk/block.dws?cca25d2fb4e9aaeaaf462cafa7043796ec5949d3b78d3f966c5c0962e350fbe6) / [`6,112,184`](https://chainz.cryptoid.info/blk/block.dws?60a2fbbd71d01e39597833d74679d43f94306b688a2d3948d510abd162bf835f)).
- [**`H=6,113,115`**](https://chainz.cryptoid.info/blk/block.dws?d182a82333d30a3ab3d486bbeca9bbcde1d384ac74e487d31fb40f91458568f5) (`2026-11-16 13:14 UTC`): Split `10,330.97 BLK` into four staking UTXOs (`3000`, `3000`, `3000`, `1000 BLK`) on [**`BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw`**](https://chainz.cryptoid.info/blk/address.dws?BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw) + `330.97 BLK` change ([`BHLUd1n...`](https://chainz.cryptoid.info/blk/address.dws?BHLUd1ndgHiYmWBiddSppmPrFiFb8v6XUM)).
- [**`H=6,118,945`**](https://chainz.cryptoid.info/blk/block.dws?975a2974167e1793bc8441c0840e6aea97a6c5235ff4d329df67fe01c66d46d7) & [**`6,119,446`**](https://chainz.cryptoid.info/blk/block.dws?27e8b68c2a94b779e06b0ea324ed6585c56ca1c99450019a03105decc874da68) (`2026-11-21`): One normal test stake (`0` inflation) followed by re-splitting inputs to pair staking UTXOs with self-fee UTXOs.

---

### Phase 2 — Seven Pre-V3.2 Exploit Blocks (`2026-11-21` – `2026-11-29`)

Starting at [`H=6,119,547`](https://chainz.cryptoid.info/blk/block.dws?c10aed48e1f4cb879b41a26fe9c05443f3a9e0f33a61dea36b55e243e9e77f8c), the attacker compounded their balance across **7 winning PoS blocks**. In each block, their modified staker placed a huge-fee self-tx sending change to [**`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`**](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g), claimed `2×` the fee in the coinstake (to [**`BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw`**](https://chainz.cryptoid.info/blk/address.dws?BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw), or [**`BK9nPwq2...`**](https://chainz.cryptoid.info/blk/address.dws?BK9nPwq2YoDn6r8ypExHvYomzHeQ9N7gG9) in block [`6,121,851`](https://chainz.cryptoid.info/blk/block.dws?b44db565c5288a727c43f6e7e66ddd3d186f4a2de9ad7365dbf7408fce0bab63)), and even included the standard `0.30 BLK` dev-fund output:

| # | Height | Timestamp (UTC) | Block (CryptoID) | Self-Tx (CryptoID) | Stake In → Out (BLK) | **Net Inflated (BLK)** |
| :-: | ---: | :--- | :--- | :--- | :--- | ---: |
| 1 | `6,119,547` | `2026-11-21 13:20` | [`c10aed48e1f4cb87...`](https://chainz.cryptoid.info/blk/block.dws?c10aed48e1f4cb879b41a26fe9c05443f3a9e0f33a61dea36b55e243e9e77f8c) | [`5924c82eb7b9f16e...`](https://chainz.cryptoid.info/blk/tx.dws?5924c82eb7b9f16e15518e2df1a84d1b8338bb3063fa2f95486eb21c2bb505a9) | `1,500.60 → 7,500.11` | **`+2,999.00000000`** |
| 2 | `6,121,192` | `2026-11-22 20:01` | [`bd32521bd672c025...`](https://chainz.cryptoid.info/blk/block.dws?bd32521bd672c0252e9d525fd1958e0a1dfdcb2aaefd3b5d1c3123660d349514) | [`1b7aafdfcbbcd2c2...`](https://chainz.cryptoid.info/blk/tx.dws?1b7aafdfcbbcd2c2ec4178bafc82e6ef0c524f1faca935ccb1ba35b377131509) | `3,749.91 → 7,639.81` | **`+1,944.19397666`** |
| 3 | `6,121,851` | `2026-11-23 08:13` | [`b44db565c5288a72...`](https://chainz.cryptoid.info/blk/block.dws?b44db565c5288a727c43f6e7e66ddd3d186f4a2de9ad7365dbf7408fce0bab63) | [`cecae72923aa5342...`](https://chainz.cryptoid.info/blk/tx.dws?cecae72923aa53423b2ca7d706b3b3ca129020942092ab04dd435c165ebfd989) | `1,499.60 → 6,593.30` | **`+2,546.09598444`** |
| 4 | `6,123,835` | `2026-11-24 21:04` | [`80465ece35ea16ea...`](https://chainz.cryptoid.info/blk/block.dws?80465ece35ea16eaaad26999d41a18539e5cbf343c772a9e6f27f4eb98c83343) | [`ab3f1beba4ca0149...`](https://chainz.cryptoid.info/blk/tx.dws?ab3f1beba4ca0149398b94c6351a6c2c7c22a54a6cf18a16dbc6d541f92207dd) | `1,500.61 → 12,734.22` | **`+5,616.04965111`** |
| 5 | `6,124,583` | `2026-11-25 11:06` | [`fad99495e0832121...`](https://chainz.cryptoid.info/blk/block.dws?fad99495e0832121f7340189136cefcc7d8bc00f90ef6fc8e4e80102396b49b5) | [`7902aee553a6e6b5...`](https://chainz.cryptoid.info/blk/tx.dws?7902aee553a6e6b50d0cbecd2d760e28a97c8cbc823fcc617c4baa4df1632a9b) | `6,366.95 → 17,076.90` | **`+5,354.22064849`** |
| 6 | `6,127,636` | `2026-11-27 20:16` | [`e37ea27bdb54f295...`](https://chainz.cryptoid.info/blk/block.dws?e37ea27bdb54f295ff050e60b62bb806ded7b4c7f2dbfdfa99805e01ed8c3cc3) | [`8c8a12e431ac8053...`](https://chainz.cryptoid.info/blk/tx.dws?8c8a12e431ac8053af4db2df454604051b06d4c31fef3af14e9224169630c66b) | `3,819.76 → 15,542.46` | **`+5,860.59450386`** |
| 7 | `6,129,368` | `2026-11-29 04:42` | [`128e307319ed482a...`](https://chainz.cryptoid.info/blk/block.dws?128e307319ed482ae86e3b374848c8d7259203abfac6ba89f8ab077b50fec3c5) | [`a898f0ab704da8eb...`](https://chainz.cryptoid.info/blk/tx.dws?a898f0ab704da8eb6bee7aa7ae83d2d44488950f2cecb88daa1ab54f1239ec67) | `7,771.09 → 26,890.03` | **`+9,558.71794826`** |
| | | | | | **Gross Inflated (7 blocks)** | **`+33,878.87271282`** |

---

### Phase 3 — Attempt #8 Leaked & Dev-Fund Burn (`2026-11-29` – `2026-11-30`)

- [**`H=6,130,396`**](https://chainz.cryptoid.info/blk/block.dws?e5b1f83f9c585ff4bd119f757d1aef7d86b9e6880ab55e84e7c64eeebc53d3d0) (`2026-11-29 23:53 UTC`, [`e5b1f83f...`](https://chainz.cryptoid.info/blk/block.dws?e5b1f83f9c585ff4bd119f757d1aef7d86b9e6880ab55e84e7c64eeebc53d3d0), tx [`5635567f...`](https://chainz.cryptoid.info/blk/tx.dws?5635567f803b99625958110673f2a5178e21a09054ee3a838c774feb63364beb)): The attacker's 8th attempt (`8,791.48 → 126.59 BLK`, **fee = `8,664.89397412 BLK`**) leaked into the public mempool. The honest dev-fund staker ([`BKDvboD1...`](https://chainz.cryptoid.info/blk/address.dws?BKDvboD1CzZ5KycP1FRSXRoi7XXhHoQhS1), staking `411.21 BLK`) won the block and claimed only **`1×` fees** (`0` inflation, `9,077.61334412 BLK` total output).
- [**`H=6,130,921`**](https://chainz.cryptoid.info/blk/block.dws?6e5de60fe44997c3482bfc7b217dbf89d549dd7a3306ea647ca9c864ffe846f4) (`2026-11-30 09:42 UTC`, [`6e5de60f...`](https://chainz.cryptoid.info/blk/block.dws?6e5de60fe44997c3482bfc7b217dbf89d549dd7a3306ea647ca9c864ffe846f4), tx [`553db0d581743da9387c150546307a5cb7df9d6338e06515c69fa729ec8c56f9`](https://chainz.cryptoid.info/blk/tx.dws?553db0d581743da9387c150546307a5cb7df9d6338e06515c69fa729ec8c56f9)): Right after 500-block maturity, the dev-fund owner permanently **burned the entire `9,077.61289112 BLK`** coinstake via `OP_RETURN "Blackcoin More Protocol v3.2"` (`6a1c426c61636b636f696e204d6f72652050726f746f636f6c2076332e32`).

---

### Phase 4 — Protocol V3.2 Activates (`2026-11-30 13:00:32 UTC`)

- [**`H=6,131,096`**](https://chainz.cryptoid.info/blk/block.dws?eb777df99b17f9a973e94e62a28c1bca93c84d0329a7053ffe45b76114575a9a) (`13:00:00 UTC`, [`eb777df9...`](https://chainz.cryptoid.info/blk/block.dws?eb777df99b17f9a973e94e62a28c1bca93c84d0329a7053ffe45b76114575a9a)): Final pre-V3.2 block (`nTime == 1796043600`).
- [**`H=6,131,097`**](https://chainz.cryptoid.info/blk/block.dws?28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68) (`13:00:32 UTC`, [`28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68`](https://chainz.cryptoid.info/blk/block.dws?28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68)): **First Protocol V3.2 block (`nTime > 1796043600`).** Double-fee bug permanently sealed on mainnet.

---

### Phase 5 — Post-V3.2 Exploit Attempt & Chain Split (`2026-11-30 23:05:20 UTC`)

Ten hours after V3.2 activated, right after the last shared block [**`6,131,635`**](https://chainz.cryptoid.info/blk/block.dws?abaaa1ea16035826738a5d312a5b6b79e519c64de9164b74320e4b200e4a6d7b) ([`abaaa1ea...`](https://chainz.cryptoid.info/blk/block.dws?abaaa1ea16035826738a5d312a5b6b79e519c64de9164b74320e4b200e4a6d7b)), the attacker broadcast another double-fee exploit block at **`H=6,131,636`** (`2eb4f5cae50e962e1b53a6b8086ff58e4148424e3448d074428ace7ef4fb7089`):

- **Inputs used:** All 3 large attacker UTXOs (`13,444.86` coinstake + `13,444.87` fee-tx [`18de24c6...`](https://chainz.cryptoid.info/blk/tx.dws?18de24c67c857d4c2c3e4c342b3efd37137e52e2e88d8964ba7e26272f08e9fa) paying `11,054.88 BLK` fee + `8,538.31` fee-tx [`37e07c67...`](https://chainz.cryptoid.info/blk/tx.dws?37e07c67b18761a672be7ac4a3eca45b1e38768343ad1381ece9c0766d119c20) paying `5,527.44 BLK` fee).
- **Attempted reward:** Claimed `22,111.27528169 BLK` on `16,582.32 BLK` of fees (**`~+5,527 BLK` unbacked inflation**).
- **Outcome:**
  - **Upgraded nodes ([`v26.2.1+` / `v28.4.1+`](https://blackcoinmore.org)):** Immediately **rejected** `2eb4f5ca...` (`status=invalid`) and continued on valid block [**`6,131,636`**](https://chainz.cryptoid.info/blk/block.dws?6c4cf9de86d9791779f6be345b0679b55e5482c6a10151aaff08b534b7d30352) ([`6c4cf9de86d9791779f6be345b0679b55e5482c6a10151aaff08b534b7d30352`](https://chainz.cryptoid.info/blk/block.dws?6c4cf9de86d9791779f6be345b0679b55e5482c6a10151aaff08b534b7d30352)).
  - **Unupgraded nodes (`v22.x`–`v26.2.0`, `v28.4.0`, etc.):** Accepted `2eb4f5ca...` and forked onto an invalid side-chain *(recovery guide: [Stuck on the Wrong Chain? How to Fix Your Blackcoin More Node](https://blog.blackcoin.nl/stuck-on-the-wrong-chain-how-to-fix-your-blackcoin-more-node/))*.

---

### Phase 6 — Dec 3 Replay / Fee-Sweep on V3.2 (`2026-12-03 19:20:00 UTC`)

Three days after the split, both signed high-fee transactions from the rejected fork block `2eb4f5ca...` ([`18de24c6...`](https://chainz.cryptoid.info/blk/tx.dws?18de24c67c857d4c2c3e4c342b3efd37137e52e2e88d8964ba7e26272f08e9fa) and [`37e07c67...`](https://chainz.cryptoid.info/blk/tx.dws?37e07c67b18761a672be7ac4a3eca45b1e38768343ad1381ece9c0766d119c20)) were mined **together** at positions `[2]` and `[3]` of valid V3.2 block [**`6,135,278`**](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04) ([`5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04)):

- **Zero inflation:** Protocol V3.2 enforced `1×` fees strictly (`reward = 16,583.83323777 BLK` = `16,582.32419377` attacker fees + normal fees + `1.50` subsidy).
- **Winner ([`BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT)):** An aged UTXO (`534.05 BLK`) with staking history back to March 2021 ([`H=3,460,743`](https://chainz.cryptoid.info/blk/block.dws?8bbb4c398045eb7603df4805354d7010a7c17613b769bcb45210f3e735b760f7)), split into two `8,558.79 BLK` outputs (`17,117.58 BLK` total).
- **On-chain observation:** It is unknown whether [`BSUgbg...`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT) belongs to an independent 2021 staker who swept the publicly exposed fork transactions or is linked to the attacker; notably, both `8,558.79 BLK` outputs have remained unspent and have not staked since Dec 3, so they are listed separately below for completeness.

---

### Phase 7 — Dec 12 Second High-Fee Transfer on V3.2 (`2026-12-12 08:04:00 UTC`)

Nine days later, the same attacker address [**`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`**](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g) spent its `3,010.86732806 BLK` change output ([`37e07c67...:0`](https://chainz.cryptoid.info/blk/tx.dws?37e07c67b18761a672be7ac4a3eca45b1e38768343ad1381ece9c0766d119c20) from block [`6,135,278`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04)) in transaction [**`ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c`**](https://chainz.cryptoid.info/blk/tx.dws?ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c), included in valid V3.2 block [**`6,146,226`**](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542) ([`9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542`](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542)):

- **Transaction details:** Sent `247.14662910 BLK` back to [`BNEUbSDg...`](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g) and paid a **`2,763.72069896 BLK`** fee.
- **Zero inflation:** Protocol V3.2 enforced `1×` fees strictly (`reward = 2,765.22683596 BLK` = `2,763.72069896` attacker fee + `0.00613700` normal fees + `1.50` subsidy; `0.30 BLK` dev-fund output + `3,359.04661386 BLK` split into two `1,679.52 BLK` outputs from the `594.11977790 BLK` staked input).
- **Winner ([`B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD)):** A long-history address (`1,223` historical txs) that had been inactive since block [`6,106,027`](https://chainz.cryptoid.info/blk/block.dws?1807a3b17b111ac312e2f5aee755184439987ec62c264be05ad71d689847764f) (~33 days earlier) and resumed staking right at block [`6,146,226`](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542) (staking 6 additional blocks afterward, including restaking [`e2e2d419...:2`](https://chainz.cryptoid.info/blk/tx.dws?e2e2d419bcff67139d79692d253f3a5398ec3a10ad444cf03dc41173a3fc7c32) at block [`6,146,999`](https://chainz.cryptoid.info/blk/block.dws?a656b2099f4c5d8e1be6001982ea9201b94a63c05c3f1b9d4b41044aa07bf227) into two `840.37 BLK` outputs).
- **On-chain observation:** Because [`ff3ccdfe...`](https://chainz.cryptoid.info/blk/tx.dws?ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c) spends an output controlled by [`BNEUbSDg...`](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g), it is assumed to originate from the same attacker. As with [`BSUgbg...`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT), it cannot be determined from on-chain data alone whether [`B8BfJFYu...`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD) belongs to the attacker or to an independent returning staker; its `6,146,226` outputs are tracked separately below for completeness.

---

## 3. Supply Reconciliation Receipt ([`H=6,112,128`](https://chainz.cryptoid.info/blk/block.dws?2342d4911ef696f816091e5fa5e78625a1a1d94a48e0b66d8ec9024b2ae76de5) → [`H=6,130,971`](https://chainz.cryptoid.info/blk/block.dws?39a8f0c1719346eb31e8b522b04a9cb3016fa6083e50c30f294a1e3374c6d5e8))

Across the entire `18,843`-block pre-V3.2 window (`coinstatsindex` verified; **zero inflation** after [`H=6,131,097`](https://chainz.cryptoid.info/blk/block.dws?28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68)):

| Item | Amount (BLK) | Notes |
| :--- | ---: | :--- |
| Gross exploit inflation (7 blocks, Phase 2) | **`+33,878.87271282`** | Strictly above normal `1.5 BLK`/block subsidy |
| Less dev-fund `OP_RETURN` burn ([`H=6,130,921`](https://chainz.cryptoid.info/blk/block.dws?6e5de60fe44997c3482bfc7b217dbf89d549dd7a3306ea647ca9c864ffe846f4)) | **`-9,077.61289112`** | `8,664.89` leaked fee + `411.21` dev principal + `1.50` subsidy + `0.01` net fees |
| **Net unbacked supply inflation** | **`+24,801.25982170`** | **~`0.038%`** of circulating supply (`~64.6M BLK`) |

*(Raw `coinstatsindex` check: `total_amount` went from `64,545,102.32846056` at [`H=6,112,128`](https://chainz.cryptoid.info/blk/block.dws?2342d4911ef696f816091e5fa5e78625a1a1d94a48e0b66d8ec9024b2ae76de5) to `64,598,168.08828226` at [`H=6,130,971`](https://chainz.cryptoid.info/blk/block.dws?39a8f0c1719346eb31e8b522b04a9cb3016fa6083e50c30f294a1e3374c6d5e8) = `+53,065.75982170 BLK` vs. expected normal emission `18,843 × 1.5 = +28,264.50000000 BLK` → exact difference **`+24,801.25982170 BLK`**.)*

---

## 4. Current Location of Funds on V3.2 (Verified `2026-12-16`, `H=6,151,401`)

**100% of the coins remain unspent on-chain** (other than one normal PoS restake of [`e2e2d419...:2`](https://chainz.cryptoid.info/blk/tx.dws?e2e2d419bcff67139d79692d253f3a5398ec3a10ad444cf03dc41173a3fc7c32) onto the same address) — none have moved to an exchange.

### A. Directly Controlled Attacker UTXOs

| Address (CryptoID) | Outpoint (`txid:vout`, CryptoID) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| [`BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw`](https://chainz.cryptoid.info/blk/address.dws?BTkBpzBKX2gafuBQjaMuj5tUigAmyBBDVw) | [`f7ce044ed5751566695484375f52bee8b3863939a95477ddb89eba727de415e3:1`](https://chainz.cryptoid.info/blk/tx.dws?f7ce044ed5751566695484375f52bee8b3863939a95477ddb89eba727de415e3) | [`6,129,368`](https://chainz.cryptoid.info/blk/block.dws?128e307319ed482ae86e3b374848c8d7259203abfac6ba89f8ab077b50fec3c5) | `13,444.86000000` | **UNSPENT** |
| [`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g) | [`5635567f803b99625958110673f2a5178e21a09054ee3a838c774feb63364beb:0`](https://chainz.cryptoid.info/blk/tx.dws?5635567f803b99625958110673f2a5178e21a09054ee3a838c774feb63364beb) | [`6,130,396`](https://chainz.cryptoid.info/blk/block.dws?e5b1f83f9c585ff4bd119f757d1aef7d86b9e6880ab55e84e7c64eeebc53d3d0) | `126.58524816` | **UNSPENT** |
| [`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g) | [`18de24c67c857d4c2c3e4c342b3efd37137e52e2e88d8964ba7e26272f08e9fa:0`](https://chainz.cryptoid.info/blk/tx.dws?18de24c67c857d4c2c3e4c342b3efd37137e52e2e88d8964ba7e26272f08e9fa) | [`6,135,278`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04) | `2,389.98882171` | **UNSPENT** |
| [`BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g`](https://chainz.cryptoid.info/blk/address.dws?BNEUbSDgDqe5pKZ8HTgdPsS675DpbMhD6g) | [`ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c:0`](https://chainz.cryptoid.info/blk/tx.dws?ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c) | [`6,146,226`](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542) | `247.14662910` | **UNSPENT** |
| **Subtotal (Direct)** | *(down `2,763.72069896` from `18,972.30139793` after [`ff3ccdfe...`](https://chainz.cryptoid.info/blk/tx.dws?ff3ccdfe4dbc4944f46bff275f172521f7e83869d3d9a38e121e162433fac16c) fee)* | | **`16,208.58069897`** | **UNSPENT** |

### B. Block [`6,135,278`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04) Fee-Sweep Outputs (Attribution Unknown — Listed for Completeness)

| Address (CryptoID) | Outpoint (`txid:vout`, CryptoID) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| [`BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT) | [`a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab:1`](https://chainz.cryptoid.info/blk/tx.dws?a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab) | [`6,135,278`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04) | `8,558.79000000` | **UNSPENT** |
| [`BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT`](https://chainz.cryptoid.info/blk/address.dws?BSUgbgNJLJPuAiDcakzyPtN3wchMmBExhT) | [`a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab:2`](https://chainz.cryptoid.info/blk/tx.dws?a3975fcb917befe5fd2f66b30257c93f5aad9f86b162815398c587430c1a66ab) | [`6,135,278`](https://chainz.cryptoid.info/blk/block.dws?5335d6e5dd1f82eb06b9956683814eea090e52598fdf465b6313b0f49fcf9c04) | `8,558.79323777` | **UNSPENT** |
| **Subtotal (`6,135,278`)** | *(includes `534.05` staked input + `16,582.32` attacker fees)* | | **`17,117.58323777`** | **UNSPENT** |

### C. Block [`6,146,226`](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542) Fee-Sweep Outputs (Attribution Unknown — Listed for Completeness)

| Address (CryptoID) | Outpoint (`txid:vout`, CryptoID) | Created At | Amount (BLK) | Status |
| :--- | :--- | ---: | ---: | :---: |
| [`B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD) | [`e2e2d419bcff67139d79692d253f3a5398ec3a10ad444cf03dc41173a3fc7c32:1`](https://chainz.cryptoid.info/blk/tx.dws?e2e2d419bcff67139d79692d253f3a5398ec3a10ad444cf03dc41173a3fc7c32) | [`6,146,226`](https://chainz.cryptoid.info/blk/block.dws?9f57a2dde2ab4cd06299ecf6d8f048ece151d19a8cb2c2ed31a78982e66a3542) | `1,679.52000000` | **UNSPENT** |
| [`B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD) | [`40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9:1`](https://chainz.cryptoid.info/blk/tx.dws?40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9) | [`6,146,999`](https://chainz.cryptoid.info/blk/block.dws?a656b2099f4c5d8e1be6001982ea9201b94a63c05c3f1b9d4b41044aa07bf227) | `840.37000000` | **UNSPENT** |
| [`B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD`](https://chainz.cryptoid.info/blk/address.dws?B8BfJFYuriDS6fCWWtXdANniQbzMDnH2oD) | [`40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9:2`](https://chainz.cryptoid.info/blk/tx.dws?40291a3c12b8dc45659f09e9c7e317f8fcf52ab0f93e7b34608f742da28f0bc9) | [`6,146,999`](https://chainz.cryptoid.info/blk/block.dws?a656b2099f4c5d8e1be6001982ea9201b94a63c05c3f1b9d4b41044aa07bf227) | `840.37405586` | **UNSPENT** |
| **Subtotal (`6,146,226` lineage)** | *(includes `594.12` staked input + `2,763.72` attacker fee; `:2` restaked at [`6,146,999`](https://chainz.cryptoid.info/blk/block.dws?a656b2099f4c5d8e1be6001982ea9201b94a63c05c3f1b9d4b41044aa07bf227))* | | **`3,360.26405586`** | **UNSPENT** |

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
3. **Zero MTP activation lag:** Post-V2 `GetMedianTimePast()` returns `GetBlockTime()` (`src/chain.h:312-316`) and `ContextualCheckBlockHeader()` enforces strictly increasing timestamps, so block [**`6,131,097`**](https://chainz.cryptoid.info/blk/block.dws?28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68) (`nTime = 1796043632`) permanently locked mainnet into V3.2 with no rollback window.
4. **Hardened V3.2 checkpoint (upcoming `v28.4.2` / `v26.2.2`):** Adds a mainnet checkpoint at block [**`6,132,000`**](https://chainz.cryptoid.info/blk/block.dws?ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70) ([`ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70`](https://chainz.cryptoid.info/blk/block.dws?ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70), with matching `defaultAssumeValid` and `nMinimumChainWork`) enforced directly in `AcceptBlockHeader()` so unupgraded fork peers are rejected automatically during header sync.
