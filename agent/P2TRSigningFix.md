# P2TR Signing Fix — Missing `SCRIPT_VERIFY_TAPROOT`

**Branch:** `28.x-blackdoindev` (`v28.4.2`, originally fixed on `v28-SEGWIT`) & `26.x_bdev` (`v26.2.x`, backported `4da383d3f2`)
**Date:** 2026-06-26 *(reviewed & cross-verified against `v28.4.2`, `v26.2.x`, and Bitcoin Core `28.4` on 2026-12-09)*
**Status:** ✅ **Shipped & live-verified** on both `v28.4.2` and `v26.2.x`

---

## TL;DR (30-Second Overview)

- **Symptom:** Taproot (`P2TR`) sends and coinstakes were created with **empty witnesses**, triggering:
  ```text
  BUG! PLEASE REPORT THIS! CheckInputScripts failed against latest-block but not STANDARD flags
  ... non-mandatory-script-verify-flag (Witness program was passed an empty witness)
  ```
- **Root cause:** `SCRIPT_VERIFY_TAPROOT` was missing from `STANDARD_SCRIPT_VERIFY_FLAGS` in `src/policy/policy.h`. Without it, `VerifyScript()` treated P2TR as a no-op (`return true`), so the wallet's very first (non-Taproot) `ScriptPubKeyMan` falsely claimed signing succeeded and exited before ever reaching the real Taproot descriptor!
- **Fix:** Added `SCRIPT_VERIFY_TAPROOT` to `STANDARD_SCRIPT_VERIFY_FLAGS` (standard-only so pre-activation mainnet peers aren't banned) in `v28.4.2` (`policy.h:112`) and backported it to `v26.2.x` (`4da383d3f2`, `policy.h:110`). Also moved `CHECKSEQUENCEVERIFY` and `WITNESS` into `MANDATORY_SCRIPT_VERIFY_FLAGS` in `v28.4.2` (`policy.h:96-97`).

---

## 1. Why Empty Witnesses Happened (Step-by-Step)

When signing an input, `src/script/sign.cpp:572` tests whether the script is already satisfied using `STANDARD_SCRIPT_VERIFY_FLAGS`:

```cpp
sigdata.complete = solved && VerifyScript(sigdata.scriptSig, fromPubKey, &sigdata.scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS, creator.Checker());
```

Inside `VerifyWitnessProgram()` (`src/script/interpreter.cpp:1920-1923`):

```cpp
} else if (witversion == 1 && program.size() == WITNESS_V1_TAPROOT_SIZE && !is_p2sh) {
    if (!(flags & SCRIPT_VERIFY_TAPROOT)) return set_success(serror);
    if (stack.size() == 0) return set_error(serror, SCRIPT_ERR_WITNESS_PROGRAM_WITNESS_EMPTY);
```

### The Bug Chain (Before Fix)
```text
1. Descriptor wallet loops through its 8 ScriptPubKeyMans (Taproot is #8)
2. ScriptPubKeyMan #1 has NO P2TR key -> leaves witness EMPTY
3. sign.cpp:572 runs VerifyScript(..., STANDARD_SCRIPT_VERIFY_FLAGS)
4. SCRIPT_VERIFY_TAPROOT is missing -> interpreter.cpp:1922 returns TRUE (no-op!)
5. ScriptPubKeyMan #1 falsely reports "signing complete!" -> loop exits early
6. Real Taproot ScriptPubKeyMan #8 is NEVER called -> tx submitted with empty witness
7. Mempool PolicyScriptChecks passes (no TAPROOT flag) -> block script check FAILS -> "BUG! PLEASE REPORT THIS!"
```

**Why `P2WPKH` worked the whole time:** `SCRIPT_VERIFY_WITNESS` was already in `STANDARD_SCRIPT_VERIFY_FLAGS`, so `P2WPKH` empty witnesses were caught immediately at step 3. Only `P2TR` was affected.

---

## 2. The Fix & Why `TAPROOT` Is Standard-Only (Not Mandatory)

In `src/policy/policy.h`:
- **Added to `MANDATORY_SCRIPT_VERIFY_FLAGS` (`v28.4.2`, `policy.h:96-97`):** `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` (BIP112) and `SCRIPT_VERIFY_WITNESS` (BIP141) — both already active across all networks.
- **Added to `STANDARD_SCRIPT_VERIFY_FLAGS` only (`v28.4.2:112`, `v26.2.x:110`):** `SCRIPT_VERIFY_TAPROOT` (BIP341/342).

### Why Not `MANDATORY` Yet?
On **Mainnet**, Taproot began BIP9 signaling in `v28.4.0` and activates around block `~6,165,000` *(Testnet has been active since `2,865,000`; Regtest is `ALWAYS_ACTIVE`)*.

Before Mainnet activates, `CheckInputScripts()` (`src/validation.cpp:2240-2253`) uses a two-tier check:

```cpp
if (flags & STANDARD_NOT_MANDATORY_VERIFY_FLAGS) {
    // Re-check without non-mandatory flags
    CScriptCheck check2(..., flags & ~STANDARD_NOT_MANDATORY_VERIFY_FLAGS, ...);
    if (check2())
        return state.Invalid(TxValidationResult::TX_NOT_STANDARD, ...);
}
// Only mandatory failures reach TX_CONSENSUS (bannable)
```

| Layer | Effect with `TAPROOT` in `STANDARD` only |
|---|---|
| **Wallet signing** | ✅ `sign.cpp:572` enforces Taproot — real Schnorr witnesses are always created |
| **Mempool policy** | ✅ Rejects empty-witness / invalid-Schnorr P2TR txs (`TX_NOT_STANDARD`) |
| **P2P DoS / Banning** | ✅ Peers sending pre-activation invalid P2TR are **NOT banned** |
| **Post-activation upgrade** | After Mainnet block `~6,165,000`, `SCRIPT_VERIFY_TAPROOT` can be promoted to `MANDATORY` |

---

## 3. Flag Parity: `v28.4.2` vs. `v26.2.x` vs. Bitcoin Core `28.4`

Cross-verified directly against `src/policy/policy.h` in all three repos (updated `2026-12-09`):

| Script Flag | `v28.4.2` (`policy.h:91-118`) | `v26.2.x` (`policy.h:89-116`) | Bitcoin Core `28.4` (`policy.h:89-116`) | Notes |
|---|---|---|---|---|
| `SCRIPT_VERIFY_DERKEY` | ❌ Removed (`f9cbaf030e`) | ❌ Removed (`f3984f08dc`) | ❌ Does not exist | Dead flag cleaned up Dec 2026 |
| `SCRIPT_VERIFY_LOW_S` | **MANDATORY** | **MANDATORY** | STANDARD | Blackcoin bans high-S txs |
| `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` | **MANDATORY** | STANDARD | **MANDATORY** | Active on all networks |
| `SCRIPT_VERIFY_WITNESS` | **MANDATORY** | STANDARD | **MANDATORY** | Active on all networks |
| `SCRIPT_VERIFY_TAPROOT` | **STANDARD** | **STANDARD** (`4da383d3f2`) | **MANDATORY** | Standard-only until Mainnet activates |

---

## 4. Verification Results (Regtest)

### Initial Fix Verification (June 25, 2026 — `v28.4.0`)
- **P2TR regular send (`efc91de8da...`, `H=1087`):** 64-byte Schnorr key-path witness accepted in mempool with zero `"BUG!"` error.
- **P2WPKH staking (`f102b54d...`, `H=1088`):** 2-item `[DER sig + 01, compressed pubkey]` coinstake witness connected cleanly (`state=Valid`).
- **P2TR staking (`aaffff37...`, `H=1186`, 12 confirmations):** 65-byte Schnorr (`SIGHASH_ALL`) coinstake witness, `OP_RETURN` SignKey carrier + timestamp in `vout[1]`, split `5000.75 BLK` P2TR outputs in `vout[2]` & `vout[3]`, ECDSA block signature `vchBlockSig`.

### Post-Audit Live Parity Re-Verification (December 9, 2026 — `v28.4.2` & `v26.2.1`)
- **Empty-witness & invalid 64B Schnorr P2TR spends (`TestBlockValidity.md` Test 2B):** Both `v28.4.2` (`192.168.0.207`) and `v26.2.1` (`192.168.0.208`) rejected identically in `testmempoolaccept` (`non-mandatory-script-verify-flag`) with zero `"BUG! PLEASE REPORT THIS!"` error.
- **Real P2TR PoS block with BIP-340 Schnorr witness (`TestOlderCommits.md` Test A4):** Accepted on `v28.4.2`, synced cleanly to `v26.2.1`, and `CheckProofOfStake()` (`src/pos.cpp:158-189`, commit `902a3372f2`) rejected corrupted P2TR witnesses on both versions (`stake-verify-signature-failed`).

*(Related later staking fixes: bidirectional same-key `P2PK`↔`P2PKH` combining via `combineAlt` in `f8b2f45064`, `nTimeSmart` guard at `staking.cpp:435`, and `v2+` `coin.nTime = 0` normalization in `55768746c0` — see [P2PKMigration.md](P2PKMigration.md).)*

---

## 5. `libsecp256k1` Build Configuration Reference

Configured at `configure.ac:1714`:
```sh
--disable-shared --with-pic --enable-benchmark=no --enable-module-recovery --disable-module-ecdh
```

| Module | Enabled | Used By Blackcoin |
|---|---|---|
| `recovery` | ✅ Yes | `CKey::SignCompact()` / `CPubKey::RecoverCompact()` (`signmessagewithprivkey` / `verifymessage`; historical P2PKH block-signing option in [P2PKMigration.md](P2PKMigration.md) §8) |
| `extrakeys` | ✅ Yes | X-only pubkeys (required by `schnorrsig`) |
| `schnorrsig` | ✅ Yes | BIP340 Schnorr signing & verification (`CKey::SignSchnorr`, P2TR sends & staking) |
| `ellswift` | ✅ Yes | BIP324 P2P v2 encrypted transport (`ComputeBIP324ECDHSecret()` at `src/key.cpp:327` calls `secp256k1_ellswift_xdh()`, self-contained) |
| `ecdh` | ❌ No | Disabled intentionally (`configure.ac:1714` overrides `src/secp256k1/configure.ac:173`) — `secp256k1_ecdh()` is unused; disabling shrinks binary & attack surface |

---

## Appendix: Source Code References

- `src/policy/policy.h:91-118` (`262:89-116`) — `MANDATORY_SCRIPT_VERIFY_FLAGS` & `STANDARD_SCRIPT_VERIFY_FLAGS`
- `src/script/sign.cpp:572` — wallet signing completeness check (`VerifyScript` with `STANDARD_SCRIPT_VERIFY_FLAGS`)
- `src/script/interpreter.cpp:1920-1923` — `VerifyWitnessProgram()` Taproot `SCRIPT_VERIFY_TAPROOT` gate
- `src/validation.cpp:2240-2253` — `CheckInputScripts()` two-tier `STANDARD_NOT_MANDATORY_VERIFY_FLAGS` re-check
- `src/pos.cpp:158-189` — `CheckProofOfStake()` deployment-gated `P2SH | WITNESS | TAPROOT` verification
- `configure.ac:1714`, `src/secp256k1/configure.ac:173`, `src/key.cpp:327`, `src/bip324.cpp` — `libsecp256k1` module configuration
