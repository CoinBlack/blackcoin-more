# Staking Without P2PK (`v28.4.2` Guide & Architecture)

**Branch:** `28.x-blackdoindev` (`v28.4.2`, originally designed on `v28-SEGWIT`)
**Updated:** `2026-12-09` (cross-verified line-by-line against `blackcoin-more-284`, `blackcoin-more-262`, and `peercoin`)
**Status:** ✅ **Shipped & live-verified** across `v28.4.2` and `v26.2.x` (including real `P2WPKH` and Taproot `P2TR` BIP-340 Schnorr PoS blocks)

---

## TL;DR (30-Second Overview)

Old Blackcoin forced every staking reward into bare **P2PK** because block verification needed a raw public key in `vout[1]`.
`v28.4.2` fixes this **with zero hard fork** by moving the block-signing key into an unspendable `OP_RETURN` carrier:

```text
Coinstake transaction:
  vin[0]  : Your staked coin (P2PK / P2PKH / P2WPKH / P2TR)  <-- signed by YOUR coin's key
  vout[0] : Empty coinstake marker (0 BLK)
  vout[1] : OP_RETURN <33B SignKey pubkey> <4B LE timestamp> <-- 0 BLK, NOT in UTXO set
  vout[2] : Your coins + 1.5 BLK reward                      <-- keeps native type (P2PK -> P2PKH)
  vout[3] : Optional split output (if >= 500 BLK) / dev fund
Block tail:
  vchBlockSig : ECDSA signature over block.GetHash()         <-- signed by SignKey (vout[1])
```

### The Good vs. The Trade-Offs (At a Glance)
- **✅ Good:** Zero hard fork; `P2WPKH` & `P2TR` keep their native script types; old `P2PK` auto-upgrades to `P2PKH`; full witness/Taproot kernel signature verification (`902a3372f2`); fixes `v2` txid collisions; **zero UTXO set bloat** (only 49 bytes/block on disk).
- **⚠️ Trade-offs (all wallet-only, fixable later with zero fork):**
  1. One shared `"SignKey"` per wallet links addresses staked by the same wallet *(fixable with an ephemeral 1-time `CKey` in RAM)*.
  2. `PoSMiner()` currently requires a legacy `pkh(...)` descriptor to create `"SignKey"` *(also solved by an ephemeral `CKey`)*.
  3. Reusing the same address on `vout[2]` reveals the staked address's pubkey after its first stake *(fixable with per-stake address rotation on `vout[2]`)*.

### Quick Map
1. [How `v28.4.2` Staking Works Today](#1-how-v2842-staking-works-today)
2. [Why Migrate Away from P2PK?](#2-why-migrate-away-from-p2pk)
3. [`SignKey` Explained (and Ephemeral Key Option)](#3-signkey-explained-and-ephemeral-key-option)
4. [Solving `v2` Coinstake TxID Collisions](#4-solving-v2-coinstake-txid-collisions-no-fork)
5. [Input Combining, Split Thresholds & `optimizeutxoset`](#5-input-combining-split-thresholds--optimizeutxoset)
6. [Witness Kernel Verification (`CheckProofOfStake`)](#6-witness-kernel-verification-checkproofofstake)
7. [Post-Quantum Security Assessment](#7-post-quantum-security-assessment)
8. [Rejected Hard-Fork Alternatives (Historical Reference)](#8-rejected-hard-fork-alternatives-historical-reference)
9. [Appendix: Source Code References](#appendix-source-code-references-v2842--peercoin)

---

## 1. How `v28.4.2` Staking Works Today

### 1.1 Output & Support Matrix

| Staked Kernel (`vin[0]`) | Wallet Type | `vout[1]` (Carrier) | `vout[2]` (Reward) | Kernel Sig Checked? | Block Signing | Status |
|---|---|---|---|---|---|---|
| **P2PK** (`2`) | Legacy / Descriptor | `OP_RETURN <SignKey> <time>` | **P2PKH** *(auto-upgraded)* | ✅ Always | `SignKey` ECDSA | ✅ Works |
| **P2PKH** (`3`) | Legacy / Descriptor | `OP_RETURN <SignKey> <time>` | **P2PKH** | ✅ Always | `SignKey` ECDSA | ✅ Works |
| **P2WPKH** (`8`) | Legacy / Descriptor | `OP_RETURN <SignKey> <time>` | **P2WPKH** | ✅ Once SegWit active | `SignKey` ECDSA | ✅ **Verified live (`28.4.2` & `26.2.x`)** |
| **P2TR** (`9`) | Descriptor only | `OP_RETURN <SignKey> <time>` | **P2TR** | ✅ Once Taproot active | `SignKey` ECDSA | ✅ **Verified live (`28.4.2` & `26.2.x`)** |
| **P2TR** (`9`) | Legacy (BDB) | — | — | — | — | ❌ Not supported (`scriptpubkeyman.cpp:117, 309`) |
| **P2SH / P2WSH** (`4`/`7`) | Any | — | — | — | — | ❌ Rejected (`staking.cpp:319-323`) |

> **Why no fork is needed:** `CheckBlockSignature()` (`src/validation.cpp:3944-3963`) already accepts `OP_RETURN <33B pubkey>` in `vout[1]`, reads exactly 2 `GetOp`s (`OP_RETURN` + pubkey), checks `IsCompressedOrUncompressedPubKey()`, and ignores trailing bytes. Proven on-chain by historical block `acd7b37c...` (`OP_RETURN <pubkey> "STAND FOR PEACE!"`).

### 1.2 Taproot & Signing Status (December 2026)

| Network | Taproot Status |
|---|---|
| **Mainnet** | BIP9 signaling started in `v28.4.0`, activating around block `~6,165,000` |
| **Testnet** | **Active** since block `2,865,000` (chain past `3,067,500`) |
| **Regtest** | `ALWAYS_ACTIVE` |

- **P2TR signing fix** (June 2026; backported to `v26.2.x` in `4da383d3f2`, Dec 2026): `SCRIPT_VERIFY_TAPROOT` is in `STANDARD_SCRIPT_VERIFY_FLAGS` (`src/policy/policy.h:112`) on both `v28.4.2` and `v26.2.x` so `::SignTransaction` never treats P2TR as a no-op and mempools reject empty-witness P2TR spends pre-activation. `SCRIPT_VERIFY_WITNESS` and `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` are in `MANDATORY_SCRIPT_VERIFY_FLAGS` (`policy.h:91-97`). See `agent/P2TRSigningFix.md`.

### 1.3 `debug.log` `TxoutType` Cheat Sheet (`src/script/solver.h`)

When reading `CreateCoinStake: added kernel type=N` in `debug.log`:

| Code | Enum | Meaning |
|---|---|---|
| `0` | `NONSTANDARD` | Unrecognized script |
| `1` | `ANCHOR` | Enum retained (`solver.h:25`), but P2A removed from `Solver()` (`645cce07db`); never returned (`51024e73` → `10`) |
| `2` | `PUBKEY` | Legacy P2PK |
| `3` | `PUBKEYHASH` | Legacy P2PKH (`B...`) |
| `4` | `SCRIPTHASH` | P2SH (`b...`) |
| `5` | `MULTISIG` | Bare multisig |
| `6` | `NULL_DATA` | `OP_RETURN` |
| `7` | `WITNESS_V0_SCRIPTHASH` | P2WSH |
| `8` | `WITNESS_V0_KEYHASH` | P2WPKH (`blk1q...`) |
| `9` | `WITNESS_V1_TAPROOT` | P2TR (`blk1p...`) |
| `10` | `WITNESS_UNKNOWN` | Unknown witness version / non-32B `v1` |

---

## 2. Why Migrate Away from P2PK?

1. **Keep SegWit & Taproot coins modern:** Without the `OP_RETURN` carrier, staking a `blk1q...` (`P2WPKH`) or `blk1p...` (`P2TR`) coin immediately downgraded the reward back into legacy `P2PK` on the very first stake.
2. **Core 28.x wallet & explorer compatibility:** Bare `P2PK` has no Base58/Bech32 address format, causing awkward handling across descriptor wallets, PSBTs, RPCs, and block explorers.
3. **Better pubkey hygiene & post-quantum runway:** Bare `P2PK` exposes the raw pubkey of your funds before you ever spend them. `P2PKH`/`P2WPKH` commit only to a hash until spend time, while `SignKey` in `vout[1]` holds **`0 BLK`** (see §7).
4. **Fork-free `v2` txid collision fix:** Appending the masked 4-byte timestamp to `vout[1]` gives every 16-second retry a unique txid under existing rules (see §4).

---

## 3. `SignKey` Explained (and Ephemeral Key Option)

### 3.1 What `SignKey` Is (vs. Peercoin `mintkey`)

Blackcoin defines a dedicated `AddressPurpose::SIGNKEY` enum (`src/wallet/types.h:65`). On startup, `PoSMiner()` (`src/node/miner.cpp:740-765`) finds or creates a legacy P2PKH address labeled `"SignKey"` with `AddressPurpose::SIGNKEY` (held inside `CreateCoinStake()` in the local variable `minterPubKey`).

| Feature | Blackcoin (`SignKey`) | Peercoin (`mintkey`) |
|---|---|---|
| Label name | `"SignKey"` (capitalized) | `"mintkey"` (lowercase) |
| `AddressPurpose` enum | `SIGNKEY` (dedicated value) | None (defaults to `RECEIVE`) |
| Lookup filter | Label + purpose enum (`miner.cpp:744`) | Label only (`../peercoin/src/node/miner.cpp:568-577`) |
| Key container in wallet | `OutputType::LEGACY` (P2PKH) | `OutputType::LEGACY` (P2PKH) |
| Reward types supported | P2PKH, P2WPKH, P2TR | Legacy only |

### 3.2 Why `SignKey` Is Used Even for `P2PKH` Inputs
1. **One unified layout:** Taproot (`P2TR`) uses Schnorr keys and cannot sign ECDSA `CheckBlockSignature()`. Using `"SignKey"` for all 4 kernel types eliminated the old `bMinterKey` index-shifting code (`vout[1 + bMinterKey]`) — `vout[1]` is always the carrier and `vout[2]` is always the reward.
2. **Separation of duties:** `"SignKey"` is always a 0-BLK ECDSA key, completely independent of whatever script type holds your coins today or in the future.
3. **Fixes `v2` txid collisions for P2PKH too:** `v2` P2PKH coinstakes also need `vout[1]`'s 4-byte timestamp push.
4. **Simple `SignBlock()`:** `SignBlock()` (`src/node/miner.cpp:666-708`) just reads `vout[1]` and signs with `"SignKey"` for both legacy (`key.Sign`) and descriptor (`SignBlockHash`) wallets.

### 3.3 On-Chain vs. In-Wallet Clarification
- **On-chain, there is ZERO P2PKH script in a `P2WPKH` coinstake:** `P2PK`, `P2PKH`, and `P2WPKH` (`BECH32`) all use the **exact same 33-byte secp256k1 ECDSA keys**; only their locking scripts differ. Neither `P2PKH` nor `BECH32` can sit *directly* in `vout[1]` without `OP_RETURN` (both expose only a 20-byte hash, and wallet-less `CheckBlockSignature()` needs a 33-byte pubkey). With `OP_RETURN`, `CreateCoinStake()` (`src/wallet/staking.cpp:327-345`) simply pulls the 33-byte pubkey out of `wallet.dat` via `provider->GetPubKey(CKeyID(hash160), minterPubKey)`.
- **Current wallet limitation:** Because `PoSMiner()` calls `GetNewDestination(OutputType::LEGACY, "SignKey")` (`miner.cpp:757`) and `CreateCoinStake()` requires `TxoutType::PUBKEYHASH` (`staking.cpp:330`), a pure-SegWit (`wpkh`-only) or pure-Taproot (`tr`-only) descriptor wallet without a `pkh(...)` descriptor cannot stake yet.

### 3.4 Fork-Free `SignKey` Upgrade Options (Privacy & Pure-SegWit Wallets)

Using `vout[1] = OP_RETURN <33B ECDSA pubkey>` is the only fork-free block format — **but where the wallet gets that 33-byte pubkey is purely a local wallet choice** (zero fork to change):

| Option | Cross-Block Privacy | Wallet / Keypool Impact | Works on Pure-SegWit/Taproot Wallets? |
|---|---|---|---|
| **1. Single `"SignKey"` in `wallet.dat`** *(current)* | ❌ Links all blocks from the same wallet | 1 legacy P2PKH address | ❌ Needs `pkh(...)` descriptor |
| **2. Pool of `N` `"SignKey"`s** *(e.g. 100)* | ⚠️ Repeats & clusters once `>N` blocks staked | Bloats DB/keypool with `N` unused addresses | Only if `BECH32` allowed |
| **3. Ephemeral 1-time `CKey` in RAM** *(`PoSMiner`)* | ✅ **100% unlinkable forever** (fresh key per block) | **Zero** — never touches `wallet.dat`, keypool, or backups | ✅ Yes — zero `pkh(...)` needed |

**Why an ephemeral 1-time `CKey` in RAM is safe:**
- Generated via `CKey::MakeNewKey(true)` (`GetStrongRandBytes()` CSPRNG), used once in `SignBlock()` milliseconds later, and immediately wiped by `CKey`'s `secure_allocator`.
- **Cannot be hijacked:** `vin[0]` signs the coinstake with `SIGHASH_ALL`, locking `vout[1]` (`OP_RETURN <ephemeral_pubkey>`). Swapping `vout[1]` fails `stake-verify-signature-failed`; swapping other block txs invalidates `vchBlockSig`.
- **Zero fund/backup risk:** `vout[1]` holds `0 BLK` (unspendable), so wiping it never affects balances, rescans, or seed recovery.
- **External template note:** Keep the saved `"SignKey"` path for `checkkernel(..., createblocktemplate=true)` if an external signer signs the returned template later.

---

## 4. Solving `v2` Coinstake TxID Collisions (No Fork)

### The Problem
`v2+` transactions omit `nTime` from serialization and sighash (`src/primitives/transaction.h:234-237, 279-280`, `src/script/interpreter.cpp:1334-1337, 1611-1614`). With deterministic RFC6979 signatures, retrying the same UTXO after an orphan produced the **exact same txid**. *(See `agent/SegWitTxv2Coinstake.md`.)*

### The Fix (3rd `OP_RETURN` Push)
```text
vout[1]: OP_RETURN <33-byte SignKey pubkey> <4-byte LE timestamp>
                                            ^^^^^^^^^^^^^^^^^^^^^
                                            txNew.nTime (masked to 16s)
                                            changes every window -> unique txid
```
- **Safe & fork-free:** `CheckBlockSignature()` (`validation.cpp:3944-3963`) only reads 2 `GetOp`s and ignores push #3.
- **Exact disk cost:** **49 bytes** per PoS block (`8B value + 1B scriptLen + 1B OP_RETURN + 1B push33 + 33B pubkey + 5B timestamp`), **0 UTXO set entries** (`IsUnspendable()` skipped by `AddCoins()`).

| Alternative | Fixes txid collision? | Fork? | Effort |
|---|---|---|---|
| `setStakeSeen` (Option A) | ❌ Only blocks acceptance | No | ~20 lines |
| `prevoutStake` in header (Option B) | ✅ Also changes block hash | Soft fork | Large |
| **`OP_RETURN` carrier + timestamp (Shipped)** | ✅ Unique txid per 16s window | **No** | ~10 lines |

---

## 5. Input Combining, Split Thresholds & `optimizeutxoset`

### 5.1 Exact Thresholds (`src/wallet/staking.cpp:16-17, 421-436`)

| Rule | `v28.4.2` | `v26.2.x` | How It Works |
|---|---|---|---|
| **Combine threshold** (`GetStakeCombineThreshold`) | **`250 BLK`** | `500 BLK` | Stops adding inputs once `nCredit >= 250 BLK`; skips any UTXO `>= 250 BLK` |
| **Split threshold** (`GetStakeSplitThreshold`) | **`500 BLK`** | `1,000 BLK` | If staked total `>= 500 BLK`, splits reward 50/50 across `vout[2]` and `vout[3]` |
| **Max inputs** | **10** | 10 | 1 kernel + at most 9 extra matching UTXOs (`txNew.vin.size() >= 10`) |
| **Safety guards** | Active | Active | Respects `m_reserve_balance`, `nTimeSmart <= txNew.nTime`, and coin maturity (`500` mainnet / `10` testnet & regtest) |

### 5.2 Combining Logic (`src/wallet/staking.cpp:391-442`)

```cpp
// Bidirectional same-key combining between P2PKH and legacy P2PK
// (uses the kernel's own pubkey, NOT the OP_RETURN SignKey)
CScript scriptPubKeyAlt;
bool combineAlt = false;
if (whichType == TxoutType::PUBKEYHASH) {
    std::vector<valtype> vKernelSolutions;
    if (Solver(scriptPubKeyKernel, vKernelSolutions) == TxoutType::PUBKEYHASH && !vKernelSolutions.empty()) {
        std::unique_ptr<SigningProvider> kernelProvider = wallet.GetSolvingProvider(scriptPubKeyKernel);
        CPubKey kernelPubKey;
        if (kernelProvider && kernelProvider->GetPubKey(CKeyID(uint160(vKernelSolutions[0])), kernelPubKey)) {
            scriptPubKeyAlt = CScript() << ToByteVector(kernelPubKey) << OP_CHECKSIG;
            combineAlt = true;
        }
    }
} else if (whichType == TxoutType::PUBKEY) {
    scriptPubKeyAlt = scriptPubKeyOut; // upgraded P2PKH for the same key
    combineAlt = true;
}

for (const std::pair<const CWalletTx*, unsigned int> &pcoin : setCoins)
{
    if (txNew.vout.size() == 3 && (pcoin.first->tx->vout[pcoin.second].scriptPubKey == scriptPubKeyKernel
        || (combineAlt && pcoin.first->tx->vout[pcoin.second].scriptPubKey == scriptPubKeyAlt))
        && COutPoint(pcoin.first->GetHash(), pcoin.second) != txNew.vin[0].prevout)
    {
        // ... thresholds & reserve check ...
        if (pcoin.first->nTimeSmart > txNew.nTime)
            continue;
    }
}
```

**Key fixes included here:**
- **Bidirectional `P2PK` ↔ `P2PKH` sweep:** A `P2PKH` stake sweeps old `P2PK` dust on the *same* key (and vice versa) into the `P2PKH` reward output. `P2WPKH` and `P2TR` combine same-script only.
- **Full `COutPoint` guard (June 29 fix):** Previously compared only `GetHash() != prevout.hash`, which skipped sibling outputs from the same `optimizeutxoset` transaction (`src/wallet/rpc/spend.cpp:329`). Comparing the full `COutPoint` allows combining sibling UTXOs cleanly.
- **`nTimeSmart` guard:** Uses `nTimeSmart` instead of `tx->nTime` (always `0` for `v2+`; `AddCoins()` at `src/coins.cpp:128` also normalizes `coin.nTime = 0` for `v2+`, so this is a conservative guard mainly relevant for legacy `v1` UTXOs).

### 5.3 Output Index Layout

| Case | Total `vout`s | Reward | Split | Dev Fund |
|---|---|---|---|---|
| No split, no dev | 3 (`marker + carrier + reward`) | `vout[2]` | — | — |
| Split, no dev | 4 (`marker + carrier + reward + split`) | `vout[2]` | `vout[3]` | — |
| Split, dev | 5 (`marker + carrier + reward + split + dev`) | `vout[2]` | `vout[3]` | `vout[4]` |
| No split, dev | 4 (`marker + carrier + reward + dev`) | `vout[2]` | — | `vout[3]` |

---

## 6. Witness Kernel Verification (`CheckProofOfStake`)

### Historical On-Chain Audit (June 2026)
Before tightening witness kernel verification, every coinstake from SegWit activation to tip was scanned to confirm zero existing blocks would break:

| Network | SegWit Activation | Scanned To | Total Coinstakes | Witness Kernels | P2WPKH | P2TR | Malformed |
|---|---|---|---|---|---|---|---|
| **Testnet** | `2,070,000` | `2,852,570` | `782,417` | `61,196` | `61,196` | `0` | `0` |
| **Mainnet** | `5,805,000` | `5,928,105` | `123,106` | `3` | `3` | `0` | `0` |

### Shipped Fix (`src/pos.cpp:158-189`, commit `902a3372f2`)
`CheckProofOfStake()` replaced the old `VerifySignature(..., SCRIPT_VERIFY_NONE)` (`nullptr` witness) with full `VerifyScript()` matching and extending Peercoin (`../peercoin/src/kernel.cpp:695-710`):

```cpp
PrecomputedTransactionData txdata;
txdata.Init(tx, std::move(spent_outputs));
TransactionSignatureChecker checker(&tx, 0, coinPrev.out.nValue, txdata, MissingDataBehavior::ASSERT_FAIL);

uint32_t script_flags{SCRIPT_VERIFY_P2SH};
if (DeploymentActiveAfter(pindexPrev, chainman, Consensus::DEPLOYMENT_SEGWIT)) {
    script_flags |= SCRIPT_VERIFY_WITNESS;
}
if (DeploymentActiveAfter(pindexPrev, chainman, Consensus::DEPLOYMENT_TAPROOT)) {
    script_flags |= SCRIPT_VERIFY_TAPROOT;
}

if (!VerifyScript(txin.scriptSig, coinPrev.out.scriptPubKey, &txin.scriptWitness,
    script_flags, checker)) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "stake-verify-signature-failed", ...);
}
```
- Live-verified on Regtest in [TestOlderCommits.md](TestOlderCommits.md) (Test A4) on both `v28.4.2` and `v26.2.x` — accepts valid P2WPKH and P2TR Schnorr coinstakes and rejects corrupted witnesses with `stake-verify-signature-failed`.

---

## 7. Post-Quantum Security Assessment

**Verdict:** Net positive today, with a clear fork-free path to make staking even stronger.

### 7.1 The Two Signatures in Every PoS Block

| Signature | Where | Pubkey Exposed On-Chain | Holds Your BLK? |
|---|---|---|---|
| **1. Block signature** (`vchBlockSig`) | Block tail + `vout[1]` `OP_RETURN` | `SignKey` (`minterPubKey`) | **No (`0 BLK`)** ✅ |
| **2. Coinstake spend** (`vin[0]`) | `scriptSig` (P2PKH) or `scriptWitness` (P2WPKH) | **Your staked coin's pubkey (`Key A`)** | **Yes** ⚠️ |

### 7.2 Long-Range vs. Short-Range Shor Exposure
Shor's algorithm breaks ECDSA/Schnorr **only if it has the raw public key** — it cannot reverse a hash (`HASH160`).

| Exposure Type | What's On-Chain | Time Attacker Gets | Applies To |
|---|---|---|---|
| **Long-range** ⚠️ | Raw pubkey visible while coins still sit on that address | **Days, months, or years** offline | `P2PK`, `P2TR`, or any **reused** `P2PKH`/`P2WPKH` address |
| **Short-range** ✅ | Only a hash is on-chain until you spend to a fresh address | **~64 seconds** (mempool window on normal spends) | Never-spent `P2PKH` (`B...`) or `P2WPKH` (`blk1q...`) |

### 7.3 What Improves Today vs. What Remains
- **✅ Improves today:** Unspent `P2PKH`/`P2WPKH` coins are no longer forced into `P2PK`; `SignKey` holds `0 BLK`; decoupling `vout[1]` from `vout[2]` creates a clean runway for future PQ output types (e.g., witness `v2` ML-DSA / SLH-DSA).
- **⚠️ Remaining caveats:**
  1. **Address reuse (`vout[2] == scriptPubKeyKernel`):** The first time a `P2PKH`/`P2WPKH` address stakes, `vin[0]` reveals `Key A` on-chain, and `vout[2]` sends the coins right back to Address A (creating long-range exposure until moved).
  2. **Taproot (`P2TR`):** Like `P2PK`, `OP_1 <32B x-only Q>` embeds a public key directly in `scriptPubKey`. For PQ hygiene today: **fresh `P2WPKH`/`P2PKH`** > **`P2TR` / reused addresses / `P2PK`**.

### 7.4 Why Coinstakes Have a Unique PQ Advantage (Future Fork-Free Upgrade)
A coinstake **never enters the mempool** — it goes straight into a mined block:
- If a future wallet update rotates `vout[2]` (and split `vout[3]`) to a **fresh unused `P2WPKH`/`P2PKH` address (`Key B`)**, then by the time anyone first sees `Key A` in `vin[0]`, the winning block moving `Key A → Key B` is already propagating.
- An attacker would have to crack `Key A` in **seconds** *and* win a **1-block PoS reorg race** before the next block buries it.
- Once buried, `Key A` holds `0 BLK` and your coins sit behind `Key B`'s never-revealed hash — eliminating **both** long-range and mempool short-range Shor exposure with **zero fork**. *(Trade-off: combining small UTXOs across stakes would need wallet-level grouping instead of exact `scriptPubKeyKernel` matching.)*

---

## 8. Rejected Hard-Fork Alternatives (Historical Reference)

During the original June 2026 design, putting `P2PKH`, `P2WPKH`, or `P2TR` **directly in `vout[1]` (with no `OP_RETURN` carrier)** was analyzed and rejected:

| Target Directly in `vout[1]` | Mechanism Needed | Why Rejected |
|---|---|---|
| **P2PKH** / **P2WPKH** | 65-byte recoverable ECDSA (`CKey::SignCompact` `key.cpp:249-270`, `CPubKey::RecoverCompact` `pubkey.cpp:296-314`, checking `recovered.GetID() == CKeyID(uint160(hash160))`) | **Hard fork** (old nodes reject non-PUBKEY/non-OP_RETURN `vout[1]` and non-DER 65B sigs); breaks `v2` txid collision fix |
| **P2TR** | 32-byte Schnorr verification (`CKey::SignSchnorr` `key.cpp:272-276`) — Schnorr is **not** pubkey-recoverable | **Hard fork**; still needs carrier/new rules anyway; dead end for non-recoverable PQ schemes |

The `OP_RETURN` carrier avoids every one of these problems with zero fork.

---

## Appendix: Source Code References (`v28.4.2` & `peercoin`)

### Block Signing & Verification
- `src/node/miner.cpp:666-708` — `SignBlock()` (reads `vout[1]`, accepts `PUBKEY` or `NULL_DATA`)
- `src/node/miner.cpp:740-765` — `PoSMiner()` `"SignKey"` lookup/creation (`AddressPurpose::SIGNKEY`, `src/wallet/types.h:65`)
- `src/validation.cpp:3928-3963` — `CheckBlockSignature()` (`PUBKEY` or 2-`GetOp` `OP_RETURN` carrier at `3944-3963`)

### Coinstake Construction & Combining
- `src/wallet/staking.cpp:16-17` — `GetStakeCombineThreshold()` (`250 BLK`) & `GetStakeSplitThreshold()` (`500 BLK`)
- `src/wallet/staking.cpp:243-528` — `CreateCoinStake()`
- `src/wallet/staking.cpp:319-380` — kernel type checks, `SignKey` (`minterPubKey`) carrier, P2PK→P2PKH upgrade
- `src/wallet/staking.cpp:391-442` — input combining (`combineAlt` bidirectional P2PK↔P2PKH same-key sweep, `COutPoint` check, `nTimeSmart`)
- `src/wallet/rpc/spend.cpp:329` — `optimizeutxoset` RPC

### Kernel & Script Verification
- `src/pos.cpp:131-195` — `CheckProofOfStake()` (`VerifyScript` with `PrecomputedTransactionData`, `&txin.scriptWitness`, deployment-gated `P2SH | WITNESS | TAPROOT`)
- `src/policy/policy.h:91-118` — `MANDATORY_SCRIPT_VERIFY_FLAGS` & `STANDARD_SCRIPT_VERIFY_FLAGS` (`SCRIPT_VERIFY_TAPROOT`)
- `src/wallet/scriptpubkeyman.cpp:117, 309` — legacy wallet P2TR rejection

### `v2` Serialization & `coin.nTime`
- `src/primitives/transaction.h:234-237, 279-280` — `nTime` stripped for `v2+` (signed `< 2`)
- `src/script/interpreter.cpp:1334-1337, 1611-1614` — legacy & SegWit sighash strip `nTime` for `v2+`
- `src/coins.cpp:128` — `AddCoins()` normalizes `coin.nTime = 0` for `v2+`
- `agent/SegWitTxv2Coinstake.md` — full `v2` collision analysis

### Peercoin Reference
- `../peercoin/src/kernel.cpp:695-710` — `CheckProofOfStake()` with `PrecomputedTransactionData`, witness, `P2SH | WITNESS`
- `../peercoin/src/validation.cpp:5017-5033` — `CheckBlockSignature()` (`PUBKEY` only)
- `../peercoin/src/node/miner.cpp:568-577` — `"mintkey"` label lookup
