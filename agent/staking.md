# Staking Flow Analysis

**Last updated:** 2026-12-17
**Scope:** Current `v28.x-dev` / `28.4.2` staking code.

## Files Involved

- `src/node/miner.cpp` — `PoSMiner`, `SignBlock`, `CreateNewBlock`
- `src/wallet/staking.cpp` — `CreateCoinStake`, `SelectCoinsForStaking`
- `src/validation.cpp` — `CheckBlockSignature`
- `src/pos.cpp` — `CheckProofOfStake`
- `src/wallet/rpc/spend.cpp` — `optimizeutxoset`

## Staking Flow

### 1. Destination Resolution (`PoSMiner`)

1. Look up the address book entry with label `"SignKey"` and `AddressPurpose::SIGNKEY` via `ForEachAddrBookEntry`.
2. If a stored destination is neither `CNoDestination` nor `PKHash`, convert that address book entry back to a normal receiving address with `SetAddressBook(dest, "", AddressPurpose::RECEIVE)` and clear the local `dest`. The entry is not deleted.
3. If no valid `SignKey` destination exists, call `GetNewDestination(OutputType::LEGACY, label)` to create a legacy P2PKH address and mark it `AddressPurpose::SIGNKEY`. If keypool generation fails, staking is disabled and `PoSMiner` returns.
4. `dest` is passed to `CreateNewBlock()` and `CreateCoinStake()`. It is used both for template construction and to resolve the block-signing pubkey placed in the OP_RETURN carrier. The reward script itself is derived from the kernel output type, not from `dest`.

### 2. Block Assembly (`CreateNewBlock`)

- With `pwallet != nullptr`, the PoS path masks `pblock->nTime` before transaction selection and reserves additional block weight for the coinstake transaction.
- PoS difficulty is selected with `GetNextTargetRequired(..., true)`.
- Calls `wallet::CreateCoinStake(*pwallet, pblock->nBits, 1, txCoinStake, nFees, destination)`.
- If a coinstake is found, inserts it as `vtx[1]`, empties the coinbase output, sets `BLOCK_PROOF_OF_STAKE`, and uses the coinstake timestamp for the block.
- If no kernel is found, `CreateNewBlock()` returns `nullptr` and signals `fPoSCancel`.

### 3. Coin Selection and Kernel Finding (`CreateCoinStake`)

1. `SelectCoinsForStaking()` obtains candidates from `AvailableCoinsForStaking()`, which iterates the wallet's `mapWallet` and applies depth, maturity, trust, reserve, lock, spent, and amount filters.
2. `CreateCoinStake()` may populate/use `wallet.stakeCache` when `-stakecache` is enabled.
3. For each selected UTXO, `CheckKernel()` searches backward from `txNew.nTime` to find a kernel meeting the stake target.
4. With the normal `PoSMiner` call using `nSearchInterval = 1`, the search checks the current masked window timestamp.

### 4. Kernel Type Handling (`CreateCoinStake`)

`CreateCoinStake()` supports four kernel script types:

| Type | Script | Can stake? | Reward output |
|---|---|---|---|
| `PUBKEY` | `<pubkey> OP_CHECKSIG` | Yes | **P2PKH**, auto-upgraded from legacy P2PK |
| `PUBKEYHASH` | `OP_DUP OP_HASH160 <hash> OP_EQUALVERIFY OP_CHECKSIG` | Yes | P2PKH |
| `WITNESS_V0_KEYHASH` | `OP_0 <20-byte-hash>` | Yes | P2WPKH |
| `WITNESS_V1_TAPROOT` | `OP_1 <32-byte-key>` | Yes | P2TR |
| `SCRIPTHASH` (P2SH) | `OP_HASH160 <hash> OP_EQUAL` | No | — |
| `WITNESS_V0_SCRIPTHASH` | `OP_0 <32-byte-hash>` | No | — |
| `MULTISIG / NULL_DATA / NONSTANDARD` | — | No | — |

Any unsupported kernel type exits the current kernel search.

#### Carrier and reward construction

All supported kernel types follow the same structure:

1. Resolve the block-signing pubkey from the `destination` (`"SignKey"`) parameter.
2. Build the OP_RETURN carrier directly from that pubkey:
   ```text
   OP_RETURN <SignKey pubkey> <4-byte little-endian timestamp>
   ```
3. Determine the reward script from the kernel type:
   - `PUBKEY`: automatically upgraded to P2PKH for the pubkey in the kernel script:
     `GetScriptForDestination(PKHash(CPubKey(vSolutions[0])))`.
   - `PUBKEYHASH`: keeps the P2PKH script from the kernel.
   - `WITNESS_V0_KEYHASH`: keeps P2WPKH.
   - `WITNESS_V1_TAPROOT`: keeps P2TR.

The old `bMinterKey` flag and P2PK intermediate reward output are gone. The SignKey pubkey is used only in the unspendable carrier; it does not control the reward script.

#### Input combining

After finding the kernel, `CreateCoinStake()` scans the selected coins again to combine additional inputs:

- Same-script inputs matching `scriptPubKeyKernel` are eligible for every supported kernel type.
- For `PUBKEYHASH` kernels, the wallet also looks up the kernel pubkey through `GetSolvingProvider(scriptPubKeyKernel)` and builds the counterpart P2PK script.
- For `PUBKEY` kernels, the counterpart script is the upgraded P2PKH `scriptPubKeyOut`.
- This provides bidirectional P2PK/P2PKH combining for outputs belonging to the same key. The old `scriptPubKeyP2PK` / `combineP2PK` naming no longer describes the code; current variables are `scriptPubKeyAlt` / `combineAlt`.
- Combining guards include:
  - exact `COutPoint` comparison against the kernel outpoint
  - maximum 10 inputs
  - `GetStakeCombineThreshold()` of 250 BLK
  - reserve-balance limit
  - skipping individual UTXOs at or above the combine threshold
  - `pcoin.first->nTimeSmart <= txNew.nTime`

### 5. Output Layout

The output count depends on stake splitting and dev-fund donation:

| Output | Meaning |
|---|---|
| `vout[0]` | Empty marker |
| `vout[1]` | `OP_RETURN <SignKey pubkey> <4-byte timestamp>` — non-spendable carrier |
| `vout[2]` | Reward output: P2PKH/P2WPKH/P2TR (legacy P2PK kernels are upgraded to P2PKH) |
| `vout[3]` | If reward >= 500 BLK: second split reward output. Otherwise if dev-fund is enabled: dev-fund output. Omitted if neither applies. |
| `vout[4]` | Dev-fund output when reward is split and dev-fund is enabled |

`GetStakeSplitThreshold()` is `2 * GetStakeCombineThreshold()` = 500 BLK. A split reward divides `nCredit` between `vout[2]` and `vout[3]` with `vout[2]` rounded down to a cent.

### 6. Coinstake Signing

- **Legacy wallet**: signs each input with `SignSignature(*GetLegacyScriptPubKeyMan(), ...)`.
- **Descriptor wallet**: calls `wallet.SignTransaction()` after fetching input coins. `CreateCoinStake()` saves `txNew.nTime` before signing and restores it afterward because `SignTransaction()` zeroes `nTime` for v2 transactions. See `agent/Txv2Coinstake.md`.

### 7. Block Signing (`SignBlock`)

`SignBlock()` reads `vout[1]` for PoS blocks (or `vout[0]` for PoW) and extracts the block-signing pubkey:

- `TxoutType::PUBKEY`: legacy fallback/PoW path; pubkey comes directly from the script.
- `TxoutType::NULL_DATA`: OP_RETURN carrier path; parses the OP_RETURN and first pubkey push, then validates the pubkey encoding. The timestamp push is ignored.

Signing paths:

- **Legacy wallet**: fetches the key by `CKeyID(Hash160(pubkey))`, checks the returned key matches the script pubkey, and signs with `key.Sign()`.
- **Descriptor wallet**: builds `PKHash(pubkey)` and calls `keystore.SignBlockHash()`.

### 8. Block Signature Validation (`CheckBlockSignature`)

Current `CheckBlockSignature()` behavior:

- Proof-of-work blocks require an empty `vchBlockSig`.
- Proof-of-stake blocks require a non-empty signature and inspect `block.vtx[1]->vout[1]`.
- If `Solver()` reports `TxoutType::PUBKEY`, the signature is verified directly against the script pubkey.
- Otherwise, the script is parsed as an OP_RETURN carrier:
  - first opcode must be `OP_RETURN`
  - next pushed value must be a compressed or uncompressed pubkey
  - `vchBlockSig` is verified against that pubkey
  - trailing pushes, including the timestamp, are ignored

The current carrier format is therefore consensus-compatible without a new block-signature rule.

### 9. Proof-of-Stake Verification (`CheckProofOfStake`)

`CheckProofOfStake()` validates:

1. Previous output exists and is mature.
2. The block containing the previous output is present in the chain index.
3. The coinstake signature is valid.
4. The kernel hash meets the target.

Signature verification uses current `VerifyScript()` directly:

```cpp
uint32_t script_flags{SCRIPT_VERIFY_P2SH};
if (DeploymentActiveAfter(pindexPrev, chainman, Consensus::DEPLOYMENT_SEGWIT)) {
    script_flags |= SCRIPT_VERIFY_WITNESS;
}
if (DeploymentActiveAfter(pindexPrev, chainman, Consensus::DEPLOYMENT_TAPROOT)) {
    script_flags |= SCRIPT_VERIFY_TAPROOT;
}

VerifyScript(txin.scriptSig, coinPrev.out.scriptPubKey,
             &txin.scriptWitness, script_flags, checker);
```

Consequences:

- P2PK/P2PKH kernels are verified by their normal CHECKSIG path.
- P2WPKH witness signatures are verified once SegWit is active after `pindexPrev`.
- P2TR witness signatures are verified once Taproot is active after `pindexPrev`.
- `SCRIPT_VERIFY_P2SH` is always enabled; SegWit/Taproot flags are deployment-gated to avoid mixed-version consensus splits before activation.

The earlier claim that `CheckProofOfStake()` used `VerifySignature(..., SCRIPT_VERIFY_NONE)` and never verified P2WPKH/P2TR witnesses is obsolete.

### 10. Why No TxIndex Is Needed for Staking

The staking hot path does not use txindex. Kernel hashing needs:

| Kernel hash input | Source |
|---|---|
| `nStakeModifier` | `CBlockIndex::nStakeModifier` from the chain tip |
| `txPrev.nTime` | `Coin::nTime`, or `blockFrom->nTime` fallback |
| `prevout.hash` + `prevout.n` | The UTXO being checked |
| `nWeight` | `Coin::out.nValue` |
| `nTimeTx` | The candidate block timestamp |

Three data sources make this work:

#### Wallet database (`mapWallet`)

Wallet loading restores owned transactions into `CWalletTx::mapWallet`. `AvailableCoinsForStaking()` iterates `mapWallet` directly, so `CWalletTx` supplies the output values and scripts used during staking without txindex lookups.

#### UTXO set (`Coin`)

`Coin` contains the output, height, coinbase/coinstake flags, and `nTime`. Staking and validation read it through `CCoinsViewCache::GetCoin()` and fall back to the block time when v2+ `Coin.nTime` is zero.

#### In-memory block index

`CBlockIndex::GetAncestor()` walks in-memory `pprev`/`pskip` pointers and never reads block files or txindex. This supplies `blockFrom->nTime` for the PoS kernel fallback.

#### What txindex is used for

TxIndex is used for RPC/REST lookups such as `getrawtransaction` on older or spent transactions, not for staking.

## Key Observations

1. **All kernel types use the same SignKey pubkey for the carrier** — the carrier pubkey comes from the `destination` parameter (`"SignKey"`), while the reward script comes from the kernel type.
2. **`vout[1]` is always the OP_RETURN carrier** (new staking rewards no longer place P2PK there). `CheckBlockSignature()` reads only OP_RETURN plus the pubkey push and ignores the trailing timestamp push. The timestamp is a defensive txid-uniqueness measure for retrying from the same UTXO, not required by block-signature consensus.
3. **`"SignKey"` address book entry**: `AddressPurpose::SIGNKEY` identifies the block-signing key carrier source. This is Blackcoin-specific; do not confuse it with the legacy address-book label used by other clients.
4. **Input combining is current bidirectional P2PK/P2PKH logic**: all supported kernel types combine same-script outputs; P2PK/P2PKH kernels also combine the counterpart script for the same key via `scriptPubKeyAlt` / `combineAlt`. The old `combineP2PK` flag is gone.
5. **Witness kernels are currently signature-verified**: `CheckProofOfStake()` passes the witness stack to `VerifyScript()` and enables SegWit/Taproot verification under their deployments. There is no pending Peercoin-style soft fork to add witness signature checking.
6. **`SCRIPT_VERIFY_NONE` is not used** in current `CheckProofOfStake()`.
7. **`COutPoint` combining check** compares the full outpoint, not just the parent transaction hash, so multiple outputs from the same transaction can be combined correctly.
8. **`nTimeSmart` is used for the combining timestamp guard** because v2 transactions do not serialize `nTime`. For v2+ consensus coins, `Coin.nTime` is normalized to `0`; do not assume `Coin.nTime == block.nTime == wtx.nTimeSmart`.
9. **`updatedBlockTip()` is a wake signal** — when not in IBD and staking is enabled, it sets `m_new_block_arrived` and notifies `cv_new_block`; sleep/window timing calculations live in `miner.cpp`.
10. **Difficulty adjusts every block** using the exponential moving average in `CalculateNextTargetRequired()`; `nTargetTimespan` is a smoothing interval, not a delayed retarget schedule.
11. **BIP94 (`enforce_BIP94`) is disabled on all configured networks** in current chain parameters; no current network enables it.
12. **`optimizeutxoset` creates uniform staking outputs** (`src/wallet/rpc/spend.cpp`). It calculates the output count against `MAX_STANDARD_TX_WEIGHT` and rejects oversized plans (`nBytes >= max_vsize` or too many outputs) as well as no-output/fee cases before calling `CreateTransaction()`. The older claim that it lacks a standard-weight guard is no longer accurate.
13. **BIP152 PoS compact-block prefill**: `CBlockHeaderAndShortTxIDs` prefills `vtx[1]` for PoS blocks so coinstakes do not require a `blocktxn` round-trip. `BlockConnected()` populates recent compact-block caches for validated PoS blocks. See `agent/CompactBlockFix.md`.
14. **Duplicate staking with the same wallet on multiple nodes** remains a SignKey-specific consideration. Distinct non-HD wallet instances can generate different SignKey addresses and produce competing coinstakes from the same kernel UTXO. Use the same HD seed/wallet state carefully and avoid running the same non-HD wallet simultaneously on multiple nodes.

## 11. Staker Timing (`PoSMiner` Loop)

### 11.1 Wake and window calculation

- `CWallet::updatedBlockTip()` sets `m_new_block_arrived` under `cv_block_mutex` and notifies `cv_new_block` when staking is enabled and the node is out of IBD.
- `MsUntilNextWindow()` calculates milliseconds to the next 16-second boundary, advancing past the chain's Median Time Past (MTP), and returns at least 50 ms.
- `SleepStaker()` checks `IsStakeClosing()` and `m_new_block_arrived` before waiting so a configured stop exits promptly.

### 11.2 `CreateNewBlock()` timer guard

Inside the PoS branch of `CreateNewBlock()`:

- `txCoinStake.nTime` reuses the masked `pblock->nTime` that was used for transaction selection.
- If `nSearchTime <= pindexPrev->GetMedianTimePast()`, the function updates the search interval/tip state, sets `*pfPoSCancel = true`, and returns `nullptr`.
- Otherwise it attempts `CreateCoinStake()` only when:
  - `nSearchTime > m_last_coin_stake_search_time`, or
  - `nSearchTime == m_last_coin_stake_search_time` and the tip hash changed.
- After the attempt, it records the search time, tip hash, and interval.

This prevents repeated staking attempts inside the same 16-second boundary for the same tip.

### 11.3 Sleep paths

`PoSMiner()` uses period polling while not ready, and window-aligned sleeps during active staking:

| Path | Sleep |
|---|---|
| Locked / staking disabled / importing / scanning | 5000 ms polling |
| No peers or initial block download | 10000 ms polling |
| Low verification progress | 10000 ms polling |
| No coinstake found (`fPoSCancel`) | `MsUntilNextWindow(..., pindexPrev->GetMedianTimePast())` |
| After successful block | `MsUntilNextWindow(..., tipMtp)` |
| Non-PoS fallback path | `pos_timio` |

`pos_timio` is computed as:

```cpp
pos_timio = gArgs.GetIntArg("-staketimio", DEFAULT_STAKETIMIO) + 30 * sqrt(vCoins.size());
```

## The `ExtractDestination` Hack (`addresstype.cpp`)

Current `ExtractDestination()` maps valid P2PK scripts to `PKHash` for address display and wallet compatibility:

```cpp
// Blackcoin: Reinterpret P2PK scripts as PKHash
if (!pubKey.IsValid())
    return false;
addressRet = PKHash(pubKey);
return true;
```

Current usage:

- New staking rewards use `vout[1] = OP_RETURN <SignKey pubkey> <timestamp>`.
- `vout[2]` uses the kernel's reward type; a legacy P2PK kernel is automatically upgraded to P2PKH.
- The `ExtractDestination` compatibility behavior remains useful for legacy P2PK UTXOs/rewards that still exist in the historical UTXO set and wallet history.

### Consensus verification note

`CheckBlockSignature()` currently accepts both:

1. `TxoutType::PUBKEY`: verifies the block signature directly against the pubkey in the script.
2. OP_RETURN carrier: parses the first two pushes (`OP_RETURN`, pubkey), verifies the block signature against that pubkey, and ignores additional pushes.

The previous documentation claim that current `CheckBlockSignature()` only accepted `PUBKEY` and that P2PKH carrier support was still hypothetical was outdated. The OP_RETURN carrier path is implemented and is what current `CreateCoinStake()` emits.

## Peercoin Comparison

| Component | Blackmore current | Peercoin |
|---|---|---|
| `ExtractDestination` | P2PK → PKHash for display/compatibility | P2PK → PKHash (same behavior) |
| `SignBlock` location | `node/miner.cpp` | `validation.cpp` |
| `CheckBlockSignature` | Accepts `PUBKEY` + OP_RETURN carrier | Accepts `PUBKEY` only |
| Staking implementation | `wallet/staking.cpp` | `wallet/wallet.cpp` |
| Staking label | `"SignKey"` with `AddressPurpose::SIGNKEY` | `"mintkey"` |
| Carrier/witness handling | SignKey OP_RETURN carrier; native reward types; P2PK kernels auto-upgraded to P2PKH | Older `bMinterKey`/conversion behavior |

### CreateCoinStake differences

- **Blackmore current**: all supported kernel types use the SignKey OP_RETURN carrier; P2PK kernels produce P2PKH rewards; P2PKH/P2WPKH/P2TR rewards keep their native reward types.
- **Peercoin**: retains older `bMinterKey`/P2PK conversion behavior in the reference comparison.
- Output splitting: Blackmore uses a fixed 500 BLK split threshold (`2 * 250 BLK`), not the RFC28 security-level calculation used in Peercoin.
- Fee handling: Blackmore coinstakes are free in the staking construction path compared with Peercoin's minimum-fee handling in the reference implementation.

### `ExtractDestination`

Both implementations map valid P2PK pubkeys to `PKHash` for display; Blackcoin's comment records the reason (compatibility with P2PK outputs used by the proof-of-stake history).
