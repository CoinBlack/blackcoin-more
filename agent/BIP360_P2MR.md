# BIP-360 (Pay-to-Merkle-Root / P2MR) & Impact on Blackcoin

**Last Updated:** 2026-12-16
**Upstream Specs:**
- [BIP-360 — Pay-to-Merkle-Root (P2MR)](https://github.com/bitcoin/bips/blob/master/bip-0360.mediawiki) (`v0.13.0`, Draft, assigned 2024-12-18)
- [BIP-363 — SHRINCS: A Hash-Based Semi-Stateful Signature Scheme](https://github.com/SHRINCS/shrincs-bip/blob/main/SHRINCS.md) (`v0.2.0`, Draft, assigned 2026-12-15)
**Target Codebase:** `blackcoin-more` (`v28.4.x` / `v26.2.x` in testing)

---

## TL;DR (30-Second Read)

1. **What BIP-360 is:** A new native SegWit **v2** output type (**P2MR** — addresses start with `blk1z…` on Blackcoin mainnet / `tblk1z…` on testnet). It is **Taproot (P2TR) with the key-path spend completely removed** — the output commits directly to a 32-byte script-tree Merkle root instead of an elliptic-curve public key.
2. **What it protects against (and doesn't):**
   - **Protects:** **Long-exposure quantum attacks** (an attacker running Shor's algorithm on public keys sitting exposed on-chain for months/years, such as P2PK, P2TR outputs, or reused addresses).
   - **Does NOT protect alone:** **Short-exposure quantum attacks** (stealing a key during the brief mempool confirmation window when spending). That requires a **Phase 2** soft fork adding post-quantum (PQ) signature opcodes or tapleaf versions (such as **BIP-363 SHRINCS**).
3. **Why Blackcoin should care:**
   - **Wait for upstream:** BIP-360 is still **Draft** on Bitcoin (not yet merged/activated in Bitcoin Core). Do **not** implement early; wait for upstream stabilization and pull it cleanly on top of Taproot (locked in on Blackcoin mainnet at `6,150,000`, activating at **`6,165,000`**; already active on testnet).
   - **Cold storage vs. active PoS staking:** P2MR protects **cold storage** (while preserving Tapscript + future PQ upgrades). **Active PoS staking** in `blackcoin-more` currently reveals the staking UTXO's public key on its first stake and pays rewards back to the same script (`src/wallet/staking.cpp:356`), so full quantum-safe staking requires **BIP-360 + PQ signatures (e.g., SHRINCS `BXMSS`) + a PQ block-signature (`vchBlockSig`) path**.
   - **Bonus Blackcoin advantage:** Blackcoin's **64-second target block time** (~10× faster than Bitcoin's 600s) naturally shrinks the mempool short-exposure window by ~10×.

---

## 1. What Is BIP-360 (Pay-to-Merkle-Root / P2MR)?

**Authors:** Hunter Beast, Ethan Heilman, Isabel Foxen Duke
**Status:** Draft (`v0.13.0`, updated 2026-12-04)
**Requires:** BIP-340 (Schnorr), BIP-341 (Taproot), BIP-342 (Tapscript)
**Naming history:** Originally proposed as **P2QRH** (Pay-to-Quantum-Resistant-Hash, Sep 2024) → renamed **P2TSH** (Pay-to-Tapscript-Hash, Sep 2025) → renamed **P2MR** (Pay-to-Merkle-Root, Feb 2026).

### Threat Model: Long Exposure vs. Short Exposure

| Attack Type | How It Works | Vulnerable Outputs Today | Mitigated by BIP-360 Alone? |
| :--- | :--- | :--- | :--- |
| **Long Exposure** | A future CRQC runs Shor's algorithm over days/months/years against a public key already visible on-chain. | P2PK, **P2TR (`blk1p…`)**, and **any reused address** (including actively staking P2PKH/P2WPKH UTXOs). | **YES** (as long as the address is not reused). No ECC key exists in the `scriptPubKey`. |
| **Short Exposure** | A very fast CRQC recovers a private key during the mempool confirmation window after a spend broadcasts the pubkey. | All ECC-signed spends (P2PKH, P2WPKH, P2WSH, P2TR, and P2MR with Schnorr leaves). | **NO** — requires a Phase 2 PQ signature leaf/opcode (e.g., BIP-363 SHRINCS). |

### Why P2MR Instead of Just Using P2WSH or P2WPKH?

| Output Type | Blackcoin Mainnet Prefix | Hides Pubkey Until Spend? | Tapscript / MAST Tree? | Clean PQ Upgrade Hook (`OP_SUCCESSx` / Leaf Version)? |
| :--- | :--- | :---: | :---: | :---: |
| **P2PK** (legacy PoS) | *(raw pubkey)* | No | No | No |
| **P2PKH** | `B…` | Yes (160-bit hash) | No | No |
| **P2WPKH** (SegWit v0) | `blk1q…` (43 chars) | Yes (160-bit hash) | No | No |
| **P2WSH** (SegWit v0) | `blk1q…` (63 chars) | Yes (256-bit hash) | No | No |
| **P2TR** (SegWit v1) | `blk1p…` (63 chars) | **No** (exposes tweaked x-only pubkey) | Yes | Yes, **but key-path stays quantum-vulnerable** |
| **P2MR** (SegWit v2) | **`blk1z…`** (63 chars) | **Yes (256-bit Merkle root)** | **Yes** | **Yes — zero ECC key-path** |

> **Key takeaway:** P2WPKH and P2WSH already hide public keys (with 160-bit and 256-bit hashes respectively), **but** neither supports Tapscript, MAST script trees, or Tapleaf version / `OP_SUCCESSx` soft-fork upgrades. P2MR gives you Tapscript's full upgradeability with **zero elliptic-curve key-path exposure**.

---

## 2. Technical Specification Summary (`v0.13.0`)

### Output Script & Addresses

- **SegWit Version:** `2` (`OP_2`)
- **`scriptPubKey` (34 bytes — identical size to P2TR):**
  ```text
  OP_2 OP_PUSHBYTES_32 <32-byte Merkle root>
  ```
- **Bech32m Encoding (BIP-350):** Witness version `2` maps to character **`z`** after the `1` separator:
  - **Bitcoin mainnet:** `bc1z…` (62 chars)
  - **Blackcoin mainnet (`hrp = "blk"`):** **`blk1z…`** (63 chars)
  - **Blackcoin testnet (`hrp = "tblk"`):** **`tblk1z…`** (64 chars)
- **Backwards compatibility (BIP-141 / BIP-350):** On **Bitcoin**, unupgraded nodes treat SegWit v2 outputs as anyone-can-spend during block validation and do not relay them (`SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`), allowing BIP-360 to deploy as a soft fork. **On Blackcoin, Protocol V3.2 explicitly rejects `witness_version > 1` in blocks** (`src/validation.cpp:4169-4180`), so enabling v2 later requires a coordinated protocol upgrade (e.g., Protocol V3.3) rather than a pure soft fork — see Section 4.1 below.

### Witness Stack & Control Block

A P2MR spend is identical to a BIP-341 Taproot **script-path spend**, except the 32-byte internal public key is gone:

```text
Witness stack:
  [initial stack elements...]
  <leaf script s>
  <control block c>            # 1 + 32 * m bytes  (m in 0..128)
  [optional annex a]           # if >= 3 elements and last byte starts with 0x50
```

**Validation rules:**
1. Let `q` be the 32-byte witness program (the expected Merkle root).
2. Fail if the witness stack has `< 2` elements, or `== 2` elements where the last element starts with `0x50`.
3. If `>= 3` elements and the last element starts with `0x50`, pop it as the **annex `a`** (covered by sighash, otherwise ignored).
4. Pop control block `c` (last) and leaf script `s` (second-to-last).
5. Control block `c` **must** have length `1 + 32 * m` for integer `m ∈ [0, 128]` (**32 bytes smaller** than P2TR's `33 + 32 * m`).
6. Control byte `c[0]`:
   - `leaf_version = v = c[0] & 0xfe` (`0xC0` for BIP-342 Tapscript; unknown leaf versions succeed as a soft-fork upgrade hook).
   - **LSB parity bit (`c[0] & 0x01`) MUST be `1`** (intentional safety check to immediately catch buggy parsers that read `c[0]` instead of `c[0] & 0xfe`).
7. Compute Merkle root:
   - `k_0 = hash_TapLeaf(v || compact_size(len(s)) || s)`
   - For `j = 0 .. m-1`: let `e_j = c[1 + 32*j : 33 + 32*j]`; `k_{j+1} = hash_TapBranch(min(k_j, e_j) || max(k_j, e_j))` (lexicographical sort).
   - Require `k_m == q`.
8. Execute `s` under **BIP-342** rules using the remaining witness stack elements.
   - **v0.13.0 note:** In v0.12.0 depth-0 trees (`m = 0`) were briefly anyone-can-spend; **v0.13.0 reverted this** so depth-0 leaf scripts execute normally (leaving incentives to relay policy).

### Sighash Construction

- Uses the **BIP-342 Common Signature Message** verbatim (same `TaggedHash("TapSighash")`, `ext_flag = 1`, `tapleaf_hash`, `key_version`, `codeseparator_pos`).
- **Verified on `blackcoin-more-284`:** `SignatureHashSchnorr()` in `src/script/interpreter.cpp:1490-1577` is already **100% identical to upstream Bitcoin** (unlike SegWit v0 `SignatureHash()` at `src/script/interpreter.cpp:1611-1614`, which hashes Blackcoin's legacy `txTo.nTime` for `version < 2`, `SignatureHashSchnorr()` does not include `nTime`). P2MR sighashing will match Bitcoin bit-for-bit.

### Witness Size & Fee Comparison

| Spend Scenario | Witness Size | Delta vs. P2TR |
| :--- | :---: | :--- |
| P2TR **key-path** (64B Schnorr sig) | `66 B` | Baseline |
| P2MR depth-0 (`m = 0`) single-key `OP_CHECKSIG` | `103 B` (`1 + 65 + 35 + 2`) | **+37 B** vs. P2TR key-path |
| P2MR depth-`m` (`m <= 7`) `OP_CHECKSIG` | `103 + 32*m B` | `+(37 + 32*m) B` vs. P2TR key-path |
| P2MR depth-`m` (`m >= 8`) `OP_CHECKSIG` | `105 + 32*m B` | +2 B from 3-byte CompactSize length |
| P2MR vs. P2TR **script-path** (same leaf & depth) | — | **-32 B smaller** (**-34 B** at `m = 7`) because no 32B internal pubkey |

---

## 3. How BIP-360 Pairs with BIP-363 (SHRINCS)

BIP-360 is intentionally **Phase 1** of a two-step post-quantum architecture:

```text
Phase 1: BIP-360 (P2MR, SegWit v2)
   └─ Removes ECC key-path spend; commits to 32-byte Merkle root
   └─ Stops long-exposure quantum theft immediately
   └─ Preserves Tapleaf version & OP_SUCCESSx upgrade hooks
          │
          ▼
Phase 2: PQ Signature Soft Fork (e.g., BIP-363 SHRINCS)
   └─ Adds PQ verification via new tapleaf version or OP_SUCCESSx opcode
   └─ Stops short-exposure (mempool) quantum theft
   └─ Requires NO new output type — works directly inside P2MR leaves!
```

### BIP-363 (SHRINCS) at a Glance (`v0.2.0` Draft)

- **Primitive:** Pure **SHA-256** (zero lattice/code assumptions; NIST Category 1 — 128-bit classical / 64-bit quantum security).
- **Public key:** **48 bytes** (`pk_seed[16] || sl_root[16] || sf_root[16]`).
- **Hybrid semi-stateful design:**
  - **Fast stateful path (`FXMSS`):** `548 B – 4,615 B` signatures (`255 – 509` SHA-256 compressions to verify).
    - **`UXMSS`** (unbalanced): Optimized for normal wallets that sign a key once or a few times (`~548 B` first sig).
    - **`BXMSS`** (balanced): Optimized for keys signed many times (relevant to repeated PoS staking!).
  - **Stateless fallback (`SLH-DSA`):** `5,777 B` signature (`2^40` signing budget, `467 – 2,792` SHA-256 compressions) — lets a user safely recover funds from a seed backup without needing the stateful counter!
- **Key trade-off:** Stateful keys must **never** reuse a state index (e.g., from an old VM snapshot or restored wallet backup) — otherwise the stateful path weakens and you must fall back to the larger stateless signature.

---

## 4. Impact on Blackcoin More (`v28.4.x` / `v26.2.x`)

### 4.1 Prerequisites & Current Status

- **Taproot (BIPs 340–342) is required first:**
  - **Testnet:** Already active (activated at height `2,865,000`).
  - **Mainnet:** Configured on BIP9 bit `2` (`src/kernel/chainparams.cpp:127`), **locked in at `6,150,000`**, activating at **`6,165,000`** (`nMinerConfirmationWindow = 15000`, `nRuleChangeActivationThreshold = 12000` = 80%).
- **BIP-360 is NOT ready for activation yet:** It is still a Draft BIP with active policy/descriptor discussions upstream. Wait until Bitcoin Core finalizes validation rules, descriptor syntax, and test vectors.
- **CRITICAL Blackcoin Protocol V3.2 Constraint (`src/validation.cpp:4169-4180`):**
  - Protocol V3.2 (active on mainnet since `2026-11-30`) **rejects any block creating an output with `witness_version > 1`** (`bad-unknown-witness-version`).
  - **Keep `witness_version > 1` untouched in `v26.2.2` and `v28.4.2`!** Raising the limit before BIP-360 rules exist would (1) cause a chain split against `v26.2.1` / `v28.4.1` nodes already on mainnet, and (2) make `v2`/`v3` outputs **anyone-can-spend** in blocks until real validation rules exist.
  - Because V3.2 already enforces `witness_version <= 1`, **activating BIP-360 on Blackcoin later will be a coordinated protocol upgrade (hard fork, e.g. Protocol V3.3)** that relaxes the ceiling to `witness_version > 2` *at the exact same activation point* that it enables `SCRIPT_VERIFY_P2MR` — which actually has a nice safety benefit: `v2` outputs are **never** anyone-can-spend for even a single block.

### 4.2 Exact Codebase Touchpoints in `blackcoin-more-284`

When BIP-360 stabilizes upstream, these are the exact integration points in `blackcoin-more`:

| File | Current Hook / Lines | What BIP-360 Changes |
| :--- | :--- | :--- |
| `src/script/interpreter.h` / `.cpp` | `PrecomputedTransactionData::Init()` (`interpreter.cpp:1425-1431`) | Currently sets `uses_bip341_taproot` only for `OP_1` + 32B. **Must also match `OP_2` + 32B** so `m_spent_amounts_single_hash` and `m_spent_scripts_single_hash` are precomputed for P2MR! |
| `src/script/interpreter.cpp` | `VerifyWitnessProgram()` (`interpreter.cpp:1890-1922`) | Add `witversion == 2 && program.size() == 32 && !is_p2sh` branch gated by new `SCRIPT_VERIFY_P2MR` flag; skip key-path check and run P2MR Merkle-root + Tapscript validation. |
| `src/policy/policy.h` | `STANDARD_SCRIPT_VERIFY_FLAGS` (`policy.h:105-118`) | **CRITICAL:** Add `SCRIPT_VERIFY_P2MR` here! Remember the Taproot signing bug documented in [P2TRSigningFix.md](P2TRSigningFix.md) — omitting the flag from `STANDARD_SCRIPT_VERIFY_FLAGS` causes wallet descriptor signing to produce empty witnesses! |
| `src/script/solver.h` / `.cpp` | `TxoutType` (`solver.cpp:30, 165-167`) | Add `TxoutType::WITNESS_V2_P2MR` matching `OP_2 <32B>`. |
| `src/kernel/chainparams.cpp` | `vDeployments` (`chainparams.cpp:121-131`) | Add `DEPLOYMENT_P2MR` on a fresh BIP9 bit (e.g., bit `3`, since Taproot uses bit `2`) with 15,000-block window / 80% threshold. |
| `src/script/descriptor.cpp`, `src/wallet/`, `src/psbt.cpp` | Output descriptors & wallet signing | Add upstream P2MR descriptor syntax (e.g., `mr(...)` once finalized), keypool/address generation (`blk1z…`), and PSBT script-path signing fields. |
| `src/validation.cpp` | `ContextualCheckBlock()` (`validation.cpp:4169-4180`) & `GetBlockScriptFlags()` | Lift the V3.2 `witness_version > 1` check to `witness_version > 2` **only** once Protocol V3.3 / P2MR activates, and enable `SCRIPT_VERIFY_P2MR` at the exact same activation point so v2 is never anyone-can-spend. |

### 4.3 Proof-of-Stake (PoS) Staking Impact (Blackcoin-Specific!)

This is where Blackcoin differs dramatically from Bitcoin:

1. **`CreateCoinStake()` does NOT support P2MR out of the box (`src/wallet/staking.cpp:324`):**
   - Currently `CreateCoinStake()` explicitly whitelists only 4 single-key output types:
     `PUBKEY`, `PUBKEYHASH`, `WITNESS_V0_KEYHASH`, and `WITNESS_V1_TAPROOT`.
   - Because P2MR has **no key path**, staking a P2MR UTXO requires extending `CreateCoinStake()` to construct and sign a script-path witness (e.g., a known single-leaf `OP_CHECKSIG` or future PQ-signature leaf).

2. **Active Staking Breaks Long-Exposure Hiding Today (`src/wallet/staking.cpp:356`):**
   - In `CreateCoinStake()`, rewards are sent back to the **exact same `scriptPubKey`** as the staking kernel (`scriptPubKeyOut = scriptPubKeyKernel;`).
   - Even if a UTXO starts in a hashed address (P2PKH `B…`, P2WPKH `blk1q…`, or future P2MR `blk1z…` with a Schnorr leaf), the **very first stake** publishes the public key in the coinstake witness/scriptSig — and every subsequent stake reuses that exposed key!
   - **What v28.4 already improved:** As documented in [P2PKMigration.md](P2PKMigration.md), `v28.4` automatically upgrades legacy **P2PK** stake rewards into **P2PKH** (`src/wallet/staking.cpp:352-355`), eliminating raw-pubkey outputs for non-reused or resting coins.
   - **To protect active stakers against quantum threats**, you need either:
     - **Fresh-address reward rotation** (mitigates long exposure after a stake completes, though still vulnerable during active staking if a key is reused), **or**
     - **Phase 2 PQ signatures inside P2MR** (e.g., SHRINCS `BXMSS` balanced tree — removes ECC exposure altogether, provided stakers never roll back VM snapshots / duplicate wallet state!).

3. **PoS Block Signatures (`vchBlockSig`) Are a Second ECC Surface (`src/validation.cpp:3663-3701`):**
   - Every PoS block carries **two** signatures:
     1. The **coinstake input signature** (proving ownership of the staked UTXO).
     2. The **block signature** `block.vchBlockSig`, verified by `CheckBlockSignature()` (`src/validation.cpp:3663-3701`) against the 33-byte compressed secp256k1 `minterPubKey` embedded in `vout[1]` (`OP_RETURN <minterPubKey> <nTime>`).
   - **Nuance:** `minterPubKey` is a wallet `SignKey` that does **not** hold the staked coins — recovering it via Shor's algorithm cannot steal funds directly, **but** it could allow a quantum attacker to re-sign/equivocate an alternate block for the same winning kernel (hijacking block contents or fees).
   - **Full PQ PoS** therefore also needs a future soft-fork extension to `CheckBlockSignature()` supporting a PQ minter pubkey/signature format in `vout[1]` + `vchBlockSig` (or rotating fresh ephemeral minter keys per block, which already shrinks exposure to short-exposure only).

4. **Coinstake Block-Weight Headroom (`src/node/miner.cpp:195`):**
   - `miner.cpp:195` currently reserves **`12,000` weight units** (`3,000` vbytes) for the coinstake transaction.
   - **BIP-360 alone:** Easily fits! A P2MR Schnorr script-path witness is only `+37 B` (`+37` WU, ~9 vbytes) larger than P2TR key-path.
   - **Phase 2 (SHRINCS / PQ signatures):** A single SHRINCS `SLH-DSA` fallback signature is `5,777 B` (`5,777` WU in witness), and combining multiple inputs in a coinstake could push past `12,000` WU — `miner.cpp:195` headroom should be reviewed/bumped when PQ coinstake signing is ever added.

5. **Short-Exposure Advantage (64s vs. 600s Blocks):**
   - Blackcoin targets **64-second blocks** (`nTargetSpacing = 64`, 16-second `nStakeTimestampMask` slots in `src/kernel/chainparams.cpp:114, 141`) — roughly **~9.4× faster** than Bitcoin's 600-second block interval.
   - That shrinks the average unconfirmed mempool window by nearly an order of magnitude, giving a CRQC far less time to attempt a short-exposure attack against a broadcast spend.

---

## 5. Blackcoin Ecosystem Impact

| Component | Impact of BIP-360 (P2MR) | Work Required |
| :--- | :--- | :--- |
| **`electrumx-blk`** | **Zero protocol changes.** ElectrumX indexes arbitrary `scriptPubKey` outputs by `SHA256(scriptPubKey)` scripthash. | None (works out of the box once `blackmored` supports it). |
| **`electrum-blk` (desktop/mobile)** | Needs Bech32m witness v2 (`blk1z…` / `tblk1z…`) address parsing to **send**, plus P2MR script-tree/descriptor signing to **receive & spend**. | Small patch for send-only; medium update for receive/spend (align with upstream Electrum). |
| **3rd-Party Wallets (Coinomi, etc.)** | BIP-350-compliant wallets can send to `blk1z…` once v2 is whitelisted; receiving requires P2MR support. | Coordinate after Bitcoin Core / Electrum adoption. |
| **Hardware Wallets (KeepKey, Trezor, Ledger)** | Need firmware support for SegWit v2 (`blk1z…`) display and P2MR script-path signing (and later PQ signing, where RAM/flash size matters). | Wait for upstream Bitcoin firmware support. |
| **Cold Storage & Exchanges** | Immediate long-exposure quantum hardening for vault/cold UTXOs without sacrificing Tapscript multisig/timelocks. | Optional opt-in migration once active. |

---

## 6. Recommended Blackcoin Roadmap

### Now (2026–2027) — No Action Needed on BIP-360
- [x] Ship and stabilize **`v28.4.2`** / **`v26.2.2`** (currently in testing).
- [x] Complete **Taproot activation on Blackcoin mainnet at block `6,165,000`** (this satisfies BIP-360's BIP-340/341/342 prerequisite).
- [x] Encourage good quantum hygiene today:
  - Keep **cold storage** in **unreused P2WPKH (`blk1q…`)** or **P2PKH (`B…`)** addresses (public key stays hidden behind a hash until spent).
  - Avoid reusing addresses after spending; let `v28.4`'s automatic P2PK → P2PKH upgrade sweep legacy P2PK outputs.
- [ ] Track upstream `bitcoin/bips` PRs for **BIP-360** (descriptor syntax, policy rules, Bitcoin Core implementation PRs) and **BIP-363 (SHRINCS)** / competing PQ signature BIPs.

### Phase 1 — Adopt BIP-360 (After Bitcoin Core Stabilization)
- [ ] Port Bitcoin Core's finalized P2MR validation, `SCRIPT_VERIFY_P2MR` (including `STANDARD_SCRIPT_VERIFY_FLAGS`!), `PrecomputedTransactionData` `OP_2` check, solver, and descriptor support to `blackcoin-more`.
- [ ] Gate both relaxing `witness_version > 1` → `witness_version > 2` (`src/validation.cpp:4174`) and enabling `SCRIPT_VERIFY_P2MR` on the **same coordinated protocol upgrade (e.g., Protocol V3.3)** — never relax the witness-version cap ahead of the validation rules.
- [ ] Decide whether P2MR should be **cold-storage-only** initially or also supported in `CreateCoinStake()` (`src/wallet/staking.cpp:324`).
- [ ] Test thoroughly on Blackcoin testnet (`tblk1z…`) before scheduling mainnet activation.

### Phase 2 — Post-Quantum Signatures & Full PQ PoS (Long-Term)
- [ ] Adopt the winning upstream Bitcoin PQ signature soft fork (e.g., **BIP-363 SHRINCS** or alternative NIST/hash-based scheme) inside P2MR tapleaves.
- [ ] Design Blackcoin's **PQ PoS upgrade**:
  - Support PQ script-path coinstake spending in `CreateCoinStake()` (with `BXMSS`-style multi-use safety or automatic key rotation + strong wallet-state warnings against VM snapshot restores).
  - Extend `CheckBlockSignature()` (`src/validation.cpp:3663`) to accept PQ `vchBlockSig` / `vout[1]` minter keys.
  - Re-evaluate `miner.cpp:195` (`12,000` WU) coinstake weight reservation for larger PQ witnesses.
