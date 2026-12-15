# Blackcoin More v28.4.x Pre-Launch Security Audit

**Date:** 2026-11-30 (refreshed 2026-12-15)
**Original Baseline:** `blackcoin-more-284` (`v28.x-dev` @ `cd19685662`, v28.4.1 — pre-fix line numbers in historical root-cause blocks below refer to this baseline unless marked current)
**Last Verified Against:** `v28.x-dev` (`28.4.2`) and `26.x_bdev` (`26.2.2`) as of 2026-12-15
**Reference Baselines:**
- `blackcoin-more` (`master` @ `v26.2.1-11-g9d3d65770f`, v26.2.1)
- `bitcoin` (`28.x` @ `v28.4-6-gde32850902`, Bitcoin Core 28.4.0)

**Audit Scope:** Consensus validation, coinbase & coinstake rules, PoW/PoS block & header validation (including PoW on testnet/regtest and mainnet cutoff), mempool & UTXO handling, script/witness rules under Protocol V3.2 (`nProtocolV3_2Time = 1796043600`, 2026-11-30 13:00:00 UTC), and wallet send/receive/staking accounting.

---

## Executive Summary

| ID | Severity | Title | Affects 28.4.1 | Affects 26.2.1 | Status | Consensus / Fork Risk |
| :---: | :---: | :--- | :---: | :---: | :---: | :--- |
| **F-01** | **CRITICAL** | Header `nFlags` vs. Block `IsProofOfStake()` Desync (`nLastPOWBlock` & PoS Difficulty Bypass) | Yes | Yes | **Completed** (`ba608efa72` / `e5382dfbbf`) | Inflation (10,000 BLK PoW on mainnet) & Chain Split |
| **F-02** | **CRITICAL** | 0-Block Coinbase/Coinstake Maturity & Minimum Fee Bypass (`Consensus::Params()` Typo) | Yes | Yes | **Completed** (`c051adec3a` / `1e4114855a`) | Premature Spend (Depth 0/1) & 0-Fee Bypass |
| **F-03** | **CRITICAL** | 28.4.1 vs. 26.2.1 Chain Split at Protocol V3.2 Activation (`IsPayToAnchor` / P2A) | Yes (Diverges) | No (Rejects) | **Completed** (`645cce07db`) | **Guaranteed Split** on First P2A Spend Post-V3.2 |
| **F-04** | **HIGH** | v2 In-Memory `tx.nTime != 0` Corrupts Local `Coin.nTime` & PoS Kernel Hash | Yes | Yes | **Completed** (`55768746c0` / `1c833d3b3b`) | Local Self-Fork / UTXO Divergence |
| **F-05** | **HIGH** | Pre-Activation Mainnet Taproot (`blk1p...`) Remains Anyone-Can-Spend Post-V3.2 | Yes | Yes | **Closed (Resolving at `6,165,000`)** | Theft of Pre-Activation Mainnet `blk1p...` Outputs |
| **F-06** | **HIGH** | PoS Block Assembly DoS via v1 Timestamps (`bad-tx-time` / `bad-cs-time`) & Tight Coinstake Weight Headroom | Yes | Yes | **Completed** (`9a20f60ed9` / `fcff422b42`) | Staker Block-Production DoS |
| **F-07** | **MEDIUM** | Wallet Send Change Reduction Can Produce Negative or Dust Change Output | Yes | Yes | **Completed** (`ab207d3b8c` / `1945b5557a`) | Send Failure / Stuck Tx / Exception |
| **F-08** | **MEDIUM** | `checkkernel` with `createblocktemplate=true` Always Fails on Mainnet | Yes | Yes | **Completed** (`8efa77a43d`, `65e483c0fd` / `b04868c4a9`, `88ca2d4f9f`) | Broken RPC (`TestBlockValidity: reject-pow`) |
| **F-09** | **LOW** | `AvailableCoins()` Missing `if (nDepth < 0) continue;` Guard | Yes | Yes | **Completed** (`ab207d3b8c` / `1945b5557a`) | Conflicted UTXO Exposure (`listunspent -N`) |

---

## Critical Findings

### F-01 [COMPLETED]: Header `nFlags` vs. Block `IsProofOfStake()` Desync — Mainnet PoW Bypass (10,000 BLK) & Testnet/Regtest PoS Difficulty Bypass

**Status:** Completed — merged in `v28.x-dev` (`ba608efa72`) and `26.x` (`e5382dfbbf`, preceded by `OLD_VERSION` cleanup `b29d63d90c`).

**Locations:**
- `src/primitives/block.h:40-44` (`CBlockHeader` serialization excludes `nFlags` under `SER_GETHASH`, includes it under `SER_POSMARKER`)
- `src/net_processing.cpp:3962, 5265, 5299` (`ProcessMessage` enables `SER_POSMARKER`, letting the sender set `nFlags` independently in `HEADERS` vs. `BLOCK`)
- `src/net_processing.cpp:1859-1869` (`ProcessNetBlock` one-way `nFlags` check)
- `src/validation.cpp:3944-3961` (`HasValidProofOfWork` — originally returned `true` unconditionally at `cd19685662:4193-4202`; now validates PoS/PoW headers per **POS-02**)
- `src/validation.cpp:4263-4279` (`ContextualCheckBlockHeader` — baseline `cd19685662` site)
- `src/validation.cpp:4201-4227` (`AcceptBlockHeader` — early-returns `true` once `hash` is in `m_block_index`; `cd19685662:4426`)
- `src/validation.cpp:3914-3915, 4051-4150, 4815-4816` (`CheckBlock`, `CheckBlockSignature`, `IsCanonicalBlockSignature`)
- `src/validation.cpp:4331-4404, 4611-4661` (`ContextualCheckBlock`, `AcceptBlock`)
- `src/validation.cpp:1972-1975, 2515-2523, 2714-2748` (`GetProofOfWorkSubsidy`, `ConnectBlock`)
- `src/pow.cpp:107-124`, `src/kernel/chainparams.cpp:109-111, 132` (`CheckProofOfWork`, `powLimit` vs. `posLimitV2`, `nMinimumChainWork`)
- `src/chain.h:259-271`, `src/node/blockstorage.cpp:223-242, 881-884` (`CBlockIndex::GetBlockHeader`, `AddToBlockIndex`, `ReadBlockFromDisk`)

**Root Cause:**
1. `CBlockHeader::GetHash()` intentionally omits `nFlags` (`!(s.GetType() & SER_GETHASH)`), while P2P deserialization sets `SER_POSMARKER` (`net_processing.cpp:3962`). Thus a header with `nFlags = BLOCK_PROOF_OF_STAKE (1)` and a full block with `nFlags = 0` produce the **exact same block hash**, while the sender controls `nFlags` independently in `HEADERS` vs. `BLOCK`.
2. `ContextualCheckBlockHeader()` (`validation.cpp:4264-4279`) is the **only** validation function in the entire codebase that checks `block.nBits == GetNextTargetRequired(..., fProofOfStake)` or `nHeight > consensusParams.nLastPOWBlock && !fProofOfStake`. It runs **only once** inside `AcceptBlockHeader()`, using the peer-supplied wire `header.nFlags` (`validation.cpp:4414, 4458`).
3. Once a header hash is inserted into `m_block_index` (`blockstorage.cpp:223-242`), every subsequent call to `AcceptBlockHeader()` short-circuits at `miSelf != m_block_index.end()` and returns `true` at line 4426 without re-running `ContextualCheckBlockHeader()`.
4. Neither `CheckBlock()`, `ContextualCheckBlock()`, `AcceptBlock()`, nor `ConnectBlock()` ever checks:
   - `pindex->IsProofOfStake() == block.IsProofOfStake()`
   - `pindex->nHeight > consensusParams.nLastPOWBlock && block.IsProofOfWork()`
   - `block.nBits == GetNextTargetRequired(pindex->pprev, consensusParams, block.IsProofOfStake())`
5. `ProcessNetBlock()` only checks one direction on the wire `pblock->nFlags`:
   ```cpp
   if ((pblock->nFlags & CBlockIndex::BLOCK_PROOF_OF_STAKE) && !pblock->IsProofOfStake())
   ```
   It does not check the reverse direction (`!(pblock->nFlags & BLOCK_PROOF_OF_STAKE) && pblock->IsProofOfStake()`), nor does it check `pblock->IsProofOfStake()` against the already-indexed `pindex->IsProofOfStake()`.

**Verified Line-by-Line Execution Trace & Impact:**
- **Direction A — Mainnet (`nHeight > 10000`) PoW Cutoff & 10,000 BLK Inflation Bypass:**
  Construct a PoW `CBlock B` building on mainnet tip `H > 10000` with `B.nBits = GetNextTargetRequired(tip, consensus, /*fProofOfStake=*/true)` (mainnet's PoS target), `B.nTime & 0xf == 0` (`> MTP`, `<= FutureDrift`), `B.vtx = [coinbaseTx]` paying **10,000 BLK** (`B.IsProofOfStake() == false`, `B.IsProofOfWork() == true`), empty `B.vchBlockSig`, and a Scrypt PoW `B.nNonce` meeting `B.nBits`.
  1. **Message 1 — `HEADERS` with `header.nFlags = 1` (`BLOCK_PROOF_OF_STAKE`):**
     - `ProcessMessage()` (`net_processing.cpp:3962, 5265`) deserializes `header.nFlags = 1`.
     - `CheckHeadersPoW()` calls `HasValidProofOfWork()` (`validation.cpp:4193-4202`), which returns `true` unconditionally.
     - `AcceptBlockHeader()` (`validation.cpp:4414-4458`) sets `fProofOfStake = true`, skips PoW in `CheckBlockHeader(..., false)`, and calls `ContextualCheckBlockHeader(..., /*fProofOfStake=*/true)`: `nBits` matches mainnet's PoS target (line 4264), `nHeight > 10000 && !true` is `false` (line 4274), and `CheckStakeBlockTimestamp` passes (line 4278).
     - `AddToBlockIndex()` (`blockstorage.cpp:223-242`) inserts `hash` into `m_block_index` with `pindex->nFlags = BLOCK_PROOF_OF_STAKE`. `HeadersDirectFetchBlocks()` (`net_processing.cpp:3438`) immediately requests the full block from the peer.
  2. **Message 2 — `BLOCK` with full block `B` and `B.nFlags = 0`:**
     - `ProcessNetBlock()` line 1859 (`(0 & 1) && !false`) evaluates to `false` and does not trigger.
     - `ProcessNetBlockHeaders()` → `AcceptBlockHeader(*pblock)` hashes `B` without `nFlags` (exact same `hash`), finds `hash` in `m_block_index`, and **early-returns `true` at line 4426** without calling `ContextualCheckBlockHeader()`.
     - `CheckCanonicalBlockSignature()` (`validation.cpp:4815-4816`) and `CheckBlockSignature()` (`validation.cpp:3914-3915`) both return `block.vchBlockSig.empty()` (`true`) when `block.IsProofOfWork()`.
     - `CheckBlock()` (`validation.cpp:4060`) calls `CheckProofOfWork(block.GetPoWHash(), block.nBits, consensusParams)` (`pow.cpp:116-123`): passes because `PoS_target <= posLimitV2 (0x000000000000ffff...) < powLimit (0x00000fff...)` and `B.GetPoWHash() <= bnTarget`. Because `block.IsProofOfStake()` is `false`, line 4098 skips the empty-coinbase requirement.
     - `AcceptBlock()` (`validation.cpp:4611, 4654`): `AcceptBlockHeader()` again early-returns `true` at line 4426; `ContextualCheckBlock()` (`4331-4404`) never checks `nLastPOWBlock` or `IsProofOfStake()`.
     - `ConnectBlock()` (`validation.cpp:2520, 2714, 2742`): skips `CheckProofOfStake()` because `block.IsProofOfStake()` is `false`; line 2715 evaluates `GetBlockSubsidy(..., false)` = **`10,000 * COIN`** (`validation.cpp:1974`); even Protocol V3.2's `bad-blk-inflation` check at line 2743 passes `block.IsProofOfStake()` (`false`) and permits **`10,000 * COIN`** instead of **1.5 BLK**. The block connects as the new active tip.
  3. **Automatic Network-Wide Relay & Reindex Split:**
     - Once a single honest node connects `B`, its BIP 130 `HEADERS` announcements use `pindex->GetBlockHeader()` (`chain.h:269`), which copies `pindex->nFlags = 1` (`BLOCK_PROOF_OF_STAKE`).
     - When peers fetch the full `BLOCK`, `ReadBlockFromDisk()` (`blockstorage.cpp:882-883`) leaves `block.nFlags = 0` for PoW blocks. Thus **honest nodes automatically reproduce the exact `HEADERS (nFlags=1)` → `BLOCK (nFlags=0)` sequence** across the network.
     - Conversely, any node that runs `-reindex` (or receives `BLOCK` before `HEADERS`) reads `nFlags = 0` without a cached PoS `pindex` and rejects the block with `reject-pow`, causing a permanent fork.
  4. **Mainnet Computational Feasibility (Scrypt PoW at Mainnet PoS `nBits`):**
     - Mainnet `nMinimumChainWork` at block `6,132,000` is `0x542112c5c54c4dfb718` (`chainparams.cpp:132`; at the `cd19685662` audit baseline it was `0x53e76941638097bf6ab` at block `6,119,546`, averaging $\sim 4.05 \times 10^{15}$ hashes per PoS block, $\approx 2^{51.85}$; `posLimitV2` floor is $2^{48}$).
     - *(Illustrative estimate)* Against rentable Scrypt ASIC hashpower (e.g. 100 TH/s), $4.05 \times 10^{15}$ Scrypt hashes takes ~40 seconds (or ~6.7 minutes even at $10\times$ higher difficulty) — paying **10,000 BLK per block** (6,667× the 1.5 BLK PoS reward).
- **Direction B — Testnet / Regtest PoS Difficulty Bypass & Chain Split (No ASIC Required):**
  1. On testnet (`nLastPOWBlock = 0x7fffffff`, `powLimit = 0x0000ffff...` = $2^{16}$ hashes vs. `posLimitV2 = 0x000000000000ffff...` = $2^{48}$ hashes, a $2^{32}\times$ gap), an attacker builds a PoS block using the trivial PoW `nBits`, grinds a free `nNonce` (< 1 second on CPU; PoS ignores `nNonce`), signs `GetHash()`, and sends `HEADERS` with `nFlags = 0`. `AcceptBlockHeader()` passes `CheckProofOfWork()` and stores `pindex` as PoW (`nFlags = 0`).
  2. The peer then sends the full `BLOCK` with `pblock->nFlags = 0` and `block.IsProofOfStake() == true`.
  3. `ProcessNetBlock()` line 1859 does not fire (`nFlags == 0`), `AcceptBlockHeader()` short-circuits at line 4426, `CheckBlock()` skips PoW (`IsProofOfWork() == false`) and verifies `CheckBlockSignature()`, and `ConnectBlock()` calls `CheckProofOfStake(..., block.nBits)` against the trivial PoW `nBits` instead of PoS `nBits`, while `pindex->nFlags` remains marked PoW—corrupting `GetLastBlockIndex()` difficulty lookbacks and forking peers that receive the block with `nFlags = BLOCK_PROOF_OF_STAKE` first.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Has Unhashed `header.nFlags`? | Re-checks `nBits` & `nLastPOWBlock` Against `block.IsProofOfStake()` in `AcceptBlock()`? | Vulnerable to Mainnet PoW Bypass / Testnet PoS Diff Bypass? |
| :--- | :---: | :---: | :---: |
| **Bitcoin Core 28.4.0** | No (pure PoW; all header fields hashed in `GetHash()`) | N/A | **No** |
| **Blackcoin More 26.2.1** | Yes (`SER_POSMARKER`) | **No** | **Yes (CRITICAL)** |
| **Blackcoin More 28.4.1** | Yes (`SER_POSMARKER`) | **No** | **Yes (CRITICAL)** |

**Recommended Fix:**
1. In `ChainstateManager::AcceptBlock()` — **after `CheckMerkleRoot()` succeeds** (i.e., after `CheckBlock()`, or at the start of `ContextualCheckBlock()`, and in `CheckBlock()` move `CheckMerkleRoot()` before `CheckBlockHeader(..., fCheckPOW && block.IsProofOfWork())` so a bogus body with an invalid merkle root can never mark a legitimate PoS header `BLOCK_FAILED_VALID`) — re-validate all PoS/PoW-dependent header rules against the **actual block body** (`block.IsProofOfStake()`):
   ```cpp
   if (pindex->pprev) {
       const bool fProofOfStakeBody = block.IsProofOfStake();
       const int nHeight = pindex->pprev->nHeight + 1;
       if (block.nBits != GetNextTargetRequired(pindex->pprev, params.GetConsensus(), fProofOfStakeBody)) {
           state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-diffbits",
                         strprintf("%s: incorrect %s", __func__, !fProofOfStakeBody ? "proof-of-work" : "proof-of-stake"));
       } else if (nHeight > params.GetConsensus().nLastPOWBlock && !fProofOfStakeBody) {
           state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "reject-pow",
                         strprintf("%s: reject proof-of-work at height %d", __func__, nHeight));
       } else if (nHeight > params.GetConsensus().nLastPOWBlock && !CheckStakeBlockTimestamp(block.GetBlockTime())) {
           state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-pos-time",
                         "incorrect pos block timestamp");
       }
   }
   ```
   And if `state.IsValid()` and `pindex->IsProofOfStake() != block.IsProofOfStake()`, reconcile `pindex->nFlags` (and mark `pindex` dirty) so a malicious peer sending a wrong-`nFlags` header first cannot corrupt `pindex->nFlags` on testnet/regtest where targets may coincide.
2. In `Chainstate::ConnectBlock()` (defense-in-depth, including `-reindex-chainstate`):
   ```cpp
   if (pindex->nHeight > params.GetConsensus().nLastPOWBlock && block.IsProofOfWork()) {
       return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "reject-pow",
                            strprintf("%s: reject proof-of-work at height %d", __func__, pindex->nHeight));
   }
   if (pindex->IsProofOfStake() != block.IsProofOfStake()) {
       return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-block-type-mismatch",
                            "block PoS/PoW type does not match block index header flags");
   }
   ```
3. In `PeerManagerImpl::ProcessNetBlock()` (`src/net_processing.cpp:1859`), check both directions:
   ```cpp
   const bool header_claims_pos = (pblock->nFlags & CBlockIndex::BLOCK_PROOF_OF_STAKE) != 0;
   if (header_claims_pos != pblock->IsProofOfStake()) {
       if (peer) Misbehaving(*peer, "Block nFlags mismatch with PoS/PoW transaction structure");
       LogError("%s: block nFlags PoS marker mismatch\n", __func__);
       return false;
   }
   ```
4. Apply the same fix to **26.2.1** (`blackcoin-more`).

---

### F-02 [COMPLETED]: 0-Block Coinbase & Coinstake Maturity Bypass + Minimum Fee Bypass (`Consensus::Params()` Typo)

**Status:** Completed — merged in `v28.x-dev` (`c051adec3a`) and `26.x` (`1e4114855a`).

**Locations:**
- `src/consensus/tx_verify.cpp:165-227` (`Consensus::CheckTxInputs` — lines 177-179, 188, 195, 220)
- `src/consensus/params.h:72-154` (`struct Consensus::Params` — `IsProtocolV3_1` at line 127, `int nCoinbaseMaturity;` with no default initializer at line 131)
- `src/primitives/transaction.h:232-237` (`UnserializeTransaction` — reads `tx.nTime` for `version < 2`, zeroes `tx.nTime = 0` for `version >= 2`)
- `src/consensus/tx_check.cpp:11-62` (`CheckTransaction`), `src/policy/policy.cpp:100` (`IsStandardTx` allows `tx.version == 1`), `src/consensus/tx_verify.cpp:52` (`CalculateSequenceLocks` skips BIP68 for `tx.version < 2`)
- `src/validation.cpp:802-804, 836-841, 912-921, 966` (`MemPoolAccept::PreChecks`), `src/validation.cpp:2617-2705, 4136` (`ConnectBlock`, `CheckBlock`), `src/node/miner.cpp:349` (`TestPackageTransactions`)
- Also present in `blackcoin-more` (26.2.1) at `src/consensus/tx_verify.cpp:191, 222`

**Root Cause:**
Inside `Consensus::CheckTxInputs()` (`src/consensus/tx_verify.cpp:165-225`):
```cpp
int64_t nTimeTx = tx.nTime;
if (!nTimeTx && static_cast<int32_t>(tx.version) >= 2)
    nTimeTx = nBlockTime ? nBlockTime : GetAdjustedTimeSeconds();

for (unsigned int i = 0; i < tx.vin.size(); ++i) {
    ...
    // If prev is coinbase or coinstake, check that it's matured
    if ((coin.IsCoinBase() || coin.IsCoinStake()) &&
        nSpendHeight - coin.nHeight < (::Params().GetConsensus().IsProtocolV3_1(nTimeTx)
            ? ::Params().GetConsensus().nCoinbaseMaturity
            : Params().nCoinbaseMaturity)) {
        return state.Invalid(TxValidationResult::TX_PREMATURE_SPEND, ...);
    }
    if (coin.nTime > nTimeTx)
        return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-txns-time-earlier-than-input");
    ...
}
...
if (::Params().GetConsensus().IsProtocolV3_1(nTimeTx) && txfee_aux < GetMinFee(tx, nTimeTx))
    return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-txns-fee-not-enough");
```
1. **Why `Params().nCoinbaseMaturity` compiles and evaluates to `0`:**
   - The first two calls in the ternary explicitly qualify `::Params().GetConsensus()...` (calling the global `const CChainParams& Params()`). The third omits both `::` and `.GetConsensus()`, writing `Params().nCoinbaseMaturity`.
   - Because `CheckTxInputs` is defined inside `namespace Consensus`, C++ unqualified name lookup resolves `Params` to `struct Consensus::Params` (`src/consensus/params.h:72`) — not global `::Params()`.
   - `Params()` therefore value-initializes a temporary `Consensus::Params{}` object. Because `struct Params` has no user-declared constructor and `int nCoinbaseMaturity;` (`params.h:131`) has no default member initializer, C++ value-initialization (`[dcl.init]/8`) **zero-initializes `nCoinbaseMaturity` to `0`**.
2. **Why anyone can enter the `: Params().nCoinbaseMaturity` branch today:**
   - Both the maturity ternary (line 188) and the Protocol V3.1 minimum fee check (line 220, plus `validation.cpp:920`) branch on `IsProtocolV3_1(nTimeTx)` (`nTime > 1713938400 && nTime != 1713938400`, `params.h:127`).
   - For `tx.version == 1` (`< 2`), `tx.nTime` is serialized on the wire (`transaction.h:234-235`) and used verbatim as `nTimeTx` without falling back to `nBlockTime` or wall-clock time.
   - Meanwhile, every v2 coinbase and v2 coinstake is deserialized by peers with `tx.nTime = 0` (`transaction.h:236-237`), so `AddCoins()` stores **`coin.nTime == 0`** in the UTXO set on every peer.

**Verified Line-by-Line Execution Trace & Impact:**
Craft a raw transaction `tx` spending a brand-new v2 coinbase or v2 coinstake with `tx.version = 1`, `tx.nTime = 0` (or `1`), and `tx.nLockTime = 0`:
- **Path A — Depth-1 Maturity Bypass via Normal `sendrawtransaction` (No Staking or Mining Required):**
  Broadcast `tx` paying the standard relay fee (`DEFAULT_MIN_RELAY_TX_FEE = 100000` sat/kB) immediately after block `H` creates a v2 coinstake:
  1. `PreChecks()` (`validation.cpp:802-804`): `nTimeTx = 0` (the `version >= 2` fallback does not run).
  2. `CheckTransaction()` (`tx_check.cpp:11-62`), `IsStandardTx()` (`policy.cpp:100`, allows `version` 1–2), `CheckFinalTxAtTip()` (`validation.cpp:836`, `nLockTime == 0`), `nTimeTx (0) > FutureDrift(...)` (`validation.cpp:841`, `false`), and `CalculateSequenceLocks()` (`tx_verify.cpp:52`, skips BIP68 for `version < 2`) all **pass**.
  3. `Consensus::CheckTxInputs()` (`tx_verify.cpp:188, 195, 220`): `IsProtocolV3_1(0)` is `false` → maturity threshold evaluates to `Params().nCoinbaseMaturity == 0` → `(H + 1) - H < 0` (`1 < 0`) is **`false`** (500-block mainnet / 10-block testnet & regtest maturity **bypassed**); `coin.nTime (0) > 0` is `false`; `bad-txns-fee-not-enough` is skipped (and skipped again at `validation.cpp:920`).
  4. `tx` enters the mempool and relays across the network. Any honest staker's `TestPackageTransactions()` (`miner.cpp:349`, `tx.nTime (0) > ...` is `false`) includes it in **block `H + 1`**, `CheckBlock()` (`validation.cpp:4136`, `tx->nTime` is falsy) passes, and `ConnectBlock()` (`validation.cpp:2629`) confirms it at **depth 1**. *(Note: before F-04 is fixed, the creator's own staking node locally stores `coin.nTime = B.nTime` and rejects `nTime = 0`, while every other peer stores `coin.nTime = 0` and accepts it.)*
- **Path B — Depth-0 (Exact Same Block!) Maturity Bypass + 0-Fee Consensus Bypass:**
  If a staker (or PoW miner via F-01) places `tx` (`version = 1, nTime = 0, fee = 0`) at `vtx[2]` inside **block `H` itself** (or `vtx[1]` in a PoW block):
  1. Inside `ConnectBlock()` (`validation.cpp:2617-2705`), loop iteration `i = 1` runs `UpdateCoins(vtx[1], view, ..., H)`, inserting the new coinstake into `view` with `coin.nHeight = H` and (on every peer receiving block `H`) `coin.nTime = 0`.
  2. Loop iteration `i = 2` calls `Consensus::CheckTxInputs(vtx[2], ..., view, /*nSpendHeight=*/H, ...)`: `H - H < 0` (`0 < 0`) is **`false`**, `0 > 0` is `false`, and `IsProtocolV3_1(0)` is `false` (bypassing `bad-txns-fee-not-enough`, and blocks do not run mempool `min_relay_feerate`).
  3. The brand-new v2 coinbase or coinstake is **spent in the exact same block (`depth == 0`) with 0 fee** across every `28.4.1` and `26.2.1` node.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Maturity Check Implementation | Pre-V3.1 Maturity Value | Evaluates V3.1 Cutoff Using | Stored `coin.nTime` for v2 Outputs | Vulnerable to v1 (`nTime=0`) Maturity & Min-Fee Bypass Today? |
| :--- | :--- | :---: | :--- | :---: | :--- |
| **Bitcoin Core 28.4.0** | `nSpendHeight - coin.nHeight < COINBASE_MATURITY` (`100`) (`tx_verify.cpp:179`) | `100` (unconditional) | N/A (no `tx.nTime`) | N/A | **No** |
| **Blackcoin More 26.2.1** | `IsProtocolV3_1(nTimeTx) ? ::Params().GetConsensus().nCoinbaseMaturity : Params().nCoinbaseMaturity` (`tx_verify.cpp:191, 222`) | **`0`** (accidental `Consensus::Params{}` temp from `f536a8126ea`) | Attacker-controlled `tx.nTime` (for v1) | `0` (on peers) | **Yes (CRITICAL)** — any v2 coinbase/coinstake spendable at depth 0/1 & 0 fee via `v1 (nTime=0)` |
| **Blackcoin More 28.4.1** | Same as 26.2.1 (`src/consensus/tx_verify.cpp:188, 220`) | **`0`** (accidental `Consensus::Params{}` temp from `f536a8126ea`) | Attacker-controlled `tx.nTime` (for v1) | `0` (on peers) | **Yes (CRITICAL)** — any v2 coinbase/coinstake spendable at depth 0/1 & 0 fee via `v1 (nTime=0)` |

**Historical Origin (`git log`) & IBD Constraint:**
- **2017-12-17 (`f536a8126ea`, `lateminer`):** Moved `COINBASE_MATURITY` into `Consensus::Params::nCoinbaseMaturity`, accidentally writing `Params().nCoinbaseMaturity` inside `namespace Consensus` (`src/main.cpp:1918`). Because unqualified `Params()` resolved to a value-initialized `Consensus::Params{}` (`nCoinbaseMaturity == 0`), pre-V3.1 nodes enforced 0-block maturity in `CheckTxInputs()` and accepted historical blocks containing immature spends.
- **2022-04-29 (`049c6f556e1`, `lateminer`):** Wrapped the check in `params.IsProtocolV3_1(nTimeTx) ? params.nCoinbaseMaturity : Params().nCoinbaseMaturity` to keep pre-V3.1 IBD working while enforcing `500` post-V3.1, and introduced v2 transactions (`nTime = 0`) plus the `IsProtocolV3_1(nTimeTx)` minimum-fee rule — leaving the bypass open to any v1 transaction supplying a pre-V3.1 `tx.nTime` (`1`, and `0` after `6d12c933c3` on 2024-04-28 restricted the `!nTimeTx` fallback to `version >= 2`).
- **2022-10-29 (`e843e0c1ea`, *Update to Core 22.x*):** Ported that ternary verbatim from `src/main.cpp` into `src/consensus/tx_verify.cpp`, where it remained untouched through subsequent Core upgrades (`23.x` → `25.x` → `26.2` → `27.x` → `28.x`).
- **IBD Constraint:** Pre-Protocol-V3.1 historical chain replay relies on the legacy pre-V3.1 branch evaluating to `0`. Therefore, **do not** retroactively raise the pre-V3.1 historical maturity to `500` during IBD — instead, gate the fix on **Protocol V3.2** (`nBlockTime`), using `nBlockTime` (never attacker-controlled `tx.nTime`) to decide whether V3.1 maturity and minimum fee rules apply.

**Recommended Fix:**
1. Replace the accidental `Params().nCoinbaseMaturity` with an explicit named constant `static constexpr int HISTORICAL_PRE_V3_1_COINBASE_MATURITY = 0;` for pre-V3.2 historical replay only.
2. In `Consensus::CheckTxInputs()` (`src/consensus/tx_verify.cpp:188,220`), once Protocol V3.2 is active (`nBlockTime && consensus.IsProtocolV3_2(nBlockTime)`), enforce `consensus.nCoinbaseMaturity` and `GetMinFee(tx, nBlockTime)` **unconditionally using `nBlockTime`** regardless of `tx.version` or `tx.nTime`:
   ```cpp
   const Consensus::Params& consensus = ::Params().GetConsensus();
   const bool is_v3_2 = nBlockTime && consensus.IsProtocolV3_2(nBlockTime);
   const int64_t nRuleTime = is_v3_2 ? nBlockTime : nTimeTx;

   const int required_maturity = (is_v3_2 || consensus.IsProtocolV3_1(nTimeTx))
       ? consensus.nCoinbaseMaturity
       : Consensus::HISTORICAL_PRE_V3_1_COINBASE_MATURITY;
   if ((coin.IsCoinBase() || coin.IsCoinStake()) && nSpendHeight - coin.nHeight < required_maturity) {
       return state.Invalid(TxValidationResult::TX_PREMATURE_SPEND, "bad-txns-premature-spend-of-coinbase",
           strprintf("tried to spend coinbase at depth %d", nSpendHeight - coin.nHeight));
   }
   ...
   if (consensus.IsProtocolV3_1(nRuleTime) && txfee_aux < GetMinFee(tx, nRuleTime))
       return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-txns-fee-not-enough");
   ```
3. In `MemPoolAccept::PreChecks()` (`src/validation.cpp:920`), evaluate `IsProtocolV3_1` / `GetMinFee` using `nMempoolBlockTime` whenever `consensus.IsProtocolV3_2(nMempoolBlockTime)` so mempool matches V3.2 block consensus.
4. Apply identically to **26.2.1** and **28.4.1**.

---

### F-03 [COMPLETED]: Guaranteed 28.4.1 vs. 26.2.1 Chain Split at Protocol V3.2 Activation (`IsPayToAnchor` / P2A)

**Status:** Completed — merged in `v28.x-dev` (`645cce07db`); `26.2.1` was not affected.

**Locations:**
- `bitcoin/src/script/interpreter.cpp:1946-1954`, `bitcoin/src/script/script.cpp:207-221` (Bitcoin Core 28.4.0)
- `blackcoin-more-284/src/script/script.cpp:207-222`, `src/script/solver.cpp:169-171`, `src/policy/policy.cpp:55-96, 192-199, 225`, `src/script/interpreter.cpp:1963-1971`, `src/validation.cpp:2456-2458, 4390-4401` (28.4.1)
- `blackcoin-more/src/script/solver.cpp:155-174`, `src/policy/policy.cpp:71-97`, `src/script/interpreter.cpp:1961-2018`, `src/validation.cpp:2158-2160, 4051-4062` (26.2.1)

**What Pay-to-Anchor (P2A) Is & Why Bitcoin Core 28.4.0 Has It:**
- Bitcoin Core 28.0 introduced Pay-to-Anchor (`P2A`): a 4-byte keyless, **anyone-can-spend** witness v1 scriptPubKey `OP_1 0x02 0x4e73` (`51024e73`), intended for Lightning / TRUC CPFP fee-bumping.
- Under BIP 141, any witness program whose `(version, length)` has no defined consensus rule (like `v1`, 2-byte `0x4e73`, since Taproot only defines `v1` with 32 bytes) is **already consensus-valid (anyone-can-spend)**.
- In **Bitcoin Core 28.4.0**, `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` is **strictly a mempool policy flag** (`STANDARD_SCRIPT_VERIFY_FLAGS`) — it is **never** set in `GetBlockScriptFlags()`. Bitcoin Core 28.0 added:
  ```cpp
  } else if (!is_p2sh && CScript::IsPayToAnchor(witversion, program)) {
      return true;
  } else {
      if (flags & SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM) {
          return set_error(serror, SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);
      }
      return true;
  }
  ```
  solely as a **mempool relay exception** so nodes would relay P2A spends even though `STANDARD_SCRIPT_VERIFY_FLAGS` sets `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`. In Bitcoin Core, this line never affects block consensus.

**Verified Line-by-Line Split Trace (`28.4.1` vs. `26.2.1` — No Staking Required):**
Blackcoin More **Protocol V3.2** promoted `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` into a **block consensus flag** in `GetBlockScriptFlags()` on both `26.2.1` (`validation.cpp:2158-2160`) and `28.4.1` (`validation.cpp:2456-2458`), turning Core 28.0's mempool-only P2A exception into a consensus divergence. Two ordinary `sendrawtransaction` calls to any `28.4.1` node split the network:
1. **Step 1 — Broadcast `tx1` creating a P2A output (`0.01 BLK` to `scriptPubKey = 51024e73`):**
   - On **`28.4.1` mempool**: `Solver(51024e73)` (`solver.cpp:169-171`) returns `TxoutType::ANCHOR`; `IsStandard()` (`policy.cpp:71-96`) accepts `TxoutType::ANCHOR`; `IsDust()` passes (`0.01 BLK >= ~8,000 sat`). `tx1` enters `28.4.1` mempools and an honest `28.4.1` staker mines it into **Block `H`**.
   - On **both `28.4.1` and `26.2.1` block validation**: `ContextualCheckBlock()` (`28.4.1` `validation.cpp:4395`, `26.2.1` `validation.cpp:4056`) only rejects `witness_version > 1`. Because `51024e73` has `witness_version == 1`, **both `28.4.1` and `26.2.1` accept Block `H`**.
2. **Step 2 — Broadcast `tx2` spending `tx1:0` (`scriptSig = {}`, empty `scriptWitness = {}`, paying `0.009 BLK` + `0.001 BLK` fee):**
   - On **`28.4.1` mempool**: `AreInputsStandard()` (`policy.cpp:192-199`) sees `TxoutType::ANCHOR` (not `NONSTANDARD` / `WITNESS_UNKNOWN`) → passes; `IsWitnessStandard()` (`policy.cpp:225`) skips empty witness → passes; `VerifyWitnessProgram()` (`interpreter.cpp:1963-1964`) hits `IsPayToAnchor` → passes. The next **honest `28.4.1` staker** automatically includes `tx2` in **Block `H + 1`** (post-V3.2, `block.GetBlockTime() > 1796043600`).
   - On **Block `H + 1` in `ConnectBlock()`**: both `28.4.1` and `26.2.1` set `SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` in `GetBlockScriptFlags()` and run `VerifyScript()` → `VerifyWitnessProgram(emptyWitness, /*witversion=*/1, /*program=*/{0x4e, 0x73}, flags, ..., /*is_p2sh=*/false)`:
     - `witversion == 0` → `false` (`1 != 0`).
     - `witversion == 1 && program.size() == 32 && !is_p2sh` → `false` (`2 != 32`, regardless of Taproot activation).
     - **`28.4.1`** (`interpreter.cpp:1963-1964`) hits `else if (!is_p2sh && CScript::IsPayToAnchor(witversion, program))` → **returns `true` (ACCEPTS Block `H + 1`)**.
     - **`26.2.1`** (`interpreter.cpp:1961-1967`) has no `IsPayToAnchor` branch → falls into `else` → sees `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` → **returns `false` (`SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`, REJECTS Block `H + 1`) → permanent chain split**.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | `IsPayToAnchor` in `interpreter.cpp` | `DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` in `GetBlockScriptFlags()` | Creating `P2A` (`OP_1 0x02 0x4e73`) in Block | Spending `P2A` in Block (Post-V3.2) |
| :--- | :---: | :---: | :---: | :---: |
| **Bitcoin Core 28.4.0** | Yes (mempool exception) | **No** (policy only) | Valid (standard) | **Valid** (BIP141 anyone-can-spend) |
| **Blackcoin More 26.2.1** | **No** | **Yes** (Protocol V3.2+) | Valid (non-standard) | **REJECTED** (`SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`) |
| **Blackcoin More 28.4.1** | **Yes** (inherited from 28.4) | **Yes** (Protocol V3.2+) | Valid (**standard**) | **ACCEPTED** (**SPLITS FROM 26.2.1!**) |

**Recommended Fix:**
1. Remove the `else if (!is_p2sh && CScript::IsPayToAnchor(witversion, program)) { return true; }` branch from `blackcoin-more-284/src/script/interpreter.cpp:1963-1964` so 28.4.1's `VerifyWitnessProgram()` matches 26.2.1 identically.
2. Also reject `TxoutType::ANCHOR` in `IsStandard()` and `AreInputsStandard()` (`src/policy/policy.cpp:92, 193`) — or remove the `IsPayToAnchor()` branch in `Solver()` (`src/script/solver.cpp:169-171`) so `51024e73` classifies as `TxoutType::WITNESS_UNKNOWN` matching `26.2.1` — so `28.4.1` does not relay P2A outputs or spends that are consensus-unspendable under V3.2. *(Note: because Blackcoin disables RBF — `m_allow_replacement = false` at `validation.cpp:507`, `txn-mempool-conflict` at `validation.cpp:860` — and caps `TX_MAX_STANDARD_VERSION = 2` at `policy.h:137` so TRUC `v3` is already non-standard, P2A has no use case in Blackcoin and removing it has zero downside.)*

---

## High Severity Findings

### F-04 [COMPLETED]: v2 In-Memory `tx.nTime != 0` Corrupts Local `Coin.nTime` & PoS Kernel Consensus

**Status:** Completed — merged in `v28.x-dev` (`55768746c0`) and `26.x` (`1c833d3b3b`).

**Locations:**
- `src/primitives/transaction.cpp:68` (`CMutableTransaction::CMutableTransaction`)
- `src/coins.cpp:122-132` (`AddCoins`)
- `src/txmempool.cpp:1006, 1019` (`CCoinsViewMemPool`)
- `src/pos.cpp:191, 229, 262` (`CheckProofOfStake`, `CheckKernel`, `CacheKernel`)
- `src/validation.cpp:4136` (`CheckBlock` `bad-tx-time`)
- `src/node/miner.cpp:202-296` (PoW coinbase creation + `UpdateTime`)
- `src/wallet/staking.cpp:481-508` (`CreateCoinStake` preserves `txNew.nTime` for legacy wallets and explicitly restores `txNew.nTime = nTime` after `SignTransaction()` for descriptor wallets)
- `src/index/coinstatsindex.cpp:164, 490` (passes raw `tx->nTime` into `Coin`; currently harmless because `TxOutSer` in `src/kernel/coinstats.cpp:51-60` omits `coin.nTime`, but worth normalizing for consistency)

**Root Cause:**
`CMutableTransaction()` defaults to `version = 2` and `nTime = GetAdjustedTimeSeconds()`. On the wire and on disk, v2+ transactions (`static_cast<int32_t>(tx.version) >= 2`) do **not** serialize `nTime`, so every peer deserializes them with `tx.nTime == 0`. However, `AddCoins()` writes `tx.nTime` verbatim into `Coin.nTime`, and `CheckBlock()` line 4136 checks `tx->nTime` without checking `static_cast<int32_t>(tx->version) < 2`.

This affects **both** locally mined PoW coinbases (`miner.cpp:202` + `UpdateTime()`) and **every locally staked PoS block's coinstake (`vtx[1]`) and coinbase (`vtx[0]`)** (because `CreateCoinStake()` at `src/wallet/staking.cpp:500,507` explicitly saves and restores `txNew.nTime = nTime` *after* `wallet.SignTransaction()`, and legacy `SignSignature()` never clears it), as well as any locally built unsigned/raw v2 transaction. Every such UTXO enters the local node's UTXO set with `coin.nTime != 0`, while every peer on the network deserializes the v2 transaction with `tx.nTime == 0` and stores `coin.nTime == 0`.

**Impact:**
- For locally mined PoW coinbases (where `coinbaseTx.nTime != block.nTime` after `UpdateTime()`) or locally built v2 txs, `CheckProofOfStake()` computes the kernel hash using `(coinPrev.nTime ? coinPrev.nTime : blockFrom->nTime)`. The local node hashes `coinPrev.nTime` while every peer hashes `blockFrom->nTime`, producing different kernel hashes and a **local self-fork**.
- Even for locally staked PoS coinstakes (where `coin.nTime == block.nTime` happens to yield the same kernel hash as `blockFrom->nTime`), local `coin.nTime != 0` still diverges from peers' `coin.nTime == 0` in `CheckTxInputs()` (`coin.nTime > nTimeTx`): if anyone spends that locally staked coinstake with a `v1` tx whose `tx.nTime < B1.nTime` (including the F-02 `nTime = 0` case), the local staker rejects the block with `bad-txns-time-earlier-than-input` while every peer accepts it.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | `Coin` Stores `nTime`? | `AddCoins()` for v2+ Tx | `CCoinsViewMemPool` for v2+ Tx | `CheckBlock()` `bad-tx-time` Guard | Local vs. Network Divergence? |
| :--- | :---: | :--- | :--- | :--- | :--- |
| **Bitcoin Core 28.4.0** | No | N/A | N/A | N/A | **No** (no `tx.nTime` exists) |
| **Blackcoin More 26.2.1** | Yes | Persists raw `tx.nTime` (`src/coins.cpp:127`) | Persists raw `tx.nTime` (`src/txmempool.cpp:1030,1043`) | Checks `tx->nTime` without `tx->nVersion < 2` | **Yes (HIGH)** |
| **Blackcoin More 28.4.1** | Yes | Persists raw `tx.nTime` (`src/coins.cpp:130`) | Persists raw `tx.nTime` (`src/txmempool.cpp:1006,1019`) | Checks `tx->nTime` without `static_cast<int32_t>(tx->version) < 2` (`src/validation.cpp:4136`) | **Yes (HIGH)** |

**Why `28.4.1` Should Store `0` (Not `nBlockTime`) in `AddCoins()`:**
- Every existing `26.2.1` and `28.4.1` node on the network receives v2 transactions over P2P with `tx.nTime == 0` and stores `coin.nTime = 0` in its UTXO set.
- `CheckProofOfStake()` / `CheckKernel()` (`src/pos.cpp:191,229`) already computes `(coinPrev.nTime ? coinPrev.nTime : blockFrom->nTime)`, so `coin.nTime = 0` yields the **exact same PoS kernel hash** as `blockFrom->nTime`.
- Storing `0` (rather than `nBlockTime`) keeps `28.4.1` 100% consensus-compatible with `26.2.1` and existing `chainstate` databases — even if a `v1` transaction spends a v2 output with `tx.nTime < block.nTime` (note that block timestamps themselves are strictly increasing post-V2 because `GetMedianTimePast()` returns `GetBlockTime()` at `src/chain.h:315-316`).

**Recommended Fix:**
1. In `AddCoins()` (`src/coins.cpp:130`):
   ```cpp
   const uint32_t coin_time = (static_cast<int32_t>(tx.version) >= 2) ? 0 : tx.nTime;
   cache.AddCoin(COutPoint(txid, i), Coin(tx.vout[i], nHeight, fCoinbase, fCoinstake, coin_time), overwrite);
   ```
2. Apply the same normalization in `CCoinsViewMemPool::GetCoin()` and `PackageAddTransaction()` (`src/txmempool.cpp:1006, 1019`).
3. In `CheckBlock()` (`src/validation.cpp:3887-3888`), guard with `static_cast<int32_t>(tx->version) < 2`.

**UTXO Migration & `tx_verify.cpp:203` Note:**
- **Existing pre-fix `chainstate/` UTXOs:** Only a pre-fix node that *locally created* a v2 tx/coinstake stored a non-zero `coin.nTime` in its own UTXO DB (all other peers received `tx.nTime == 0` on the wire). No migration is needed for normal nodes; if a pre-fix staking node ever hits a local `stake-check-kernel-failed` on an old self-created v2 UTXO, a one-time **`-reindex-chainstate`** rebuilds `chainstate/` with `coin.nTime = 0`.
- **`tx_verify.cpp:203` (`if (coin.nTime > nTimeTx)`):** Retained for historical v1 block replay (`bad-txns-time-earlier-than-input`); for v2+ UTXOs post-F-04, `coin.nTime == 0`, so `0 > nTimeTx` cannot fire.
4. Also apply in `blackcoin-more` (26.2.1).

---

### F-05 [CLOSED — Resolving at Taproot Activation `6,165,000`]: Pre-Activation Mainnet Taproot (`blk1p...`) Remains Anyone-Can-Spend Even After Protocol V3.2

**Status:** Closed — **live mainnet `getdeploymentinfo` observation** at height `6,150,220` (`2026-12-15`) confirms Taproot is **`locked_in` (`since: 6,150,000`, `221 / 221` = 100% signalling)** and activates permanently at height **`6,165,000`** (~11 days remaining; `chainparams.cpp:128-130` sets `nStartTime = 1783832400`, `NO_TIMEOUT`, `min_activation_height = 0`). No change to `interpreter.cpp` is warranted for the remaining pre-activation window. *(Policy note: `26.2.2` intentionally keeps `bech32m` blocked in both `getnewaddress` and `getrawchangeaddress` at `src/wallet/rpc/addresses.cpp:58, 107` — users wanting Taproot should upgrade to `v28.4.x`.)*

**Locations:**
- `src/script/interpreter.cpp:1920-1922` (`VerifyWitnessProgram` — same in 26.2.x, 28.4.x, and Bitcoin 28.4.0)
- `src/validation.cpp:2133-2193` (`GetBlockScriptFlags` — `cd19685662:2446-2458`)
- `src/policy/policy.cpp:90` (`IsStandard`)
- `src/wallet/rpc/addresses.cpp:55-62, 105-108` (`getnewaddress` / `getrawchangeaddress`)

**Root Cause:**
The comment in `GetBlockScriptFlags()` (`validation.cpp:2450-2454` in 28.4.1 and `validation.cpp:2152-2156` in 26.2.1) claims:
> *"Protocol V3.2: reject spending outputs with upgradable/unknown witness versions (v > 1, and v1 before Taproot activates)."*

However, `VerifyWitnessProgram()` (`src/script/interpreter.cpp:1920-1922`) checks 32-byte native Taproot **before** reaching `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`:
```cpp
} else if (witversion == 1 && program.size() == WITNESS_V1_TAPROOT_SIZE && !is_p2sh) {
    // BIP341 Taproot: 32-byte non-P2SH witness v1 program
    if (!(flags & SCRIPT_VERIFY_TAPROOT)) return set_success(serror);
```
While `SCRIPT_VERIFY_TAPROOT` is **not yet active on mainnet** (currently `locked_in` since `6,150,000`, activating at `6,165,000`), line 1922 immediately returns **`true` (anyone-can-spend)** and never reaches `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` at line 1966!

Meanwhile, `IsStandard()` (`src/policy/policy.cpp:90`) allows `TxoutType::WITNESS_V1_TAPROOT` outputs whenever SegWit (`witnessEnabled`) is active (which IS active on mainnet), and `getnewaddress "" "bech32m"` allows descriptor wallets on mainnet to generate `blk1p...` addresses.

**Impact:**
1. Any user who creates a `blk1p...` Taproot address on mainnet and receives funds before BIP-9 Taproot activates has **unprotected anyone-can-spend funds**, even after Protocol V3.2 activates — any staker can sweep those outputs directly in a block with an empty/dummy witness without the private key.
2. Only **non-32-byte `v1`** outputs (excluding P2A on 28.4.1 per F-03), **P2SH-wrapped `v1`**, and **`v > 1`** outputs actually reach line 1966 and get blocked by `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Mainnet Taproot Status | `VerifyWitnessProgram()` for 32-byte `v1` When `SCRIPT_VERIFY_TAPROOT` Is OFF | `IsStandard()` Allows `WITNESS_V1_TAPROOT` Before Taproot Activates? | `getnewaddress "" "bech32m"` Blocked Before Taproot? | Mainnet `blk1p...` Outputs Anyone-Can-Spend Today? |
| :--- | :--- | :--- | :---: | :---: | :---: |
| **Bitcoin Core 28.4.0** | Active since block 709,632 (Nov 2021) | Returns `true` (`interpreter.cpp:1905`) | N/A (already active) | N/A (already active) | **No** (Taproot is active) |
| **Blackcoin More 26.2.2** | `locked_in` (`since: 6,150,000`, activates `6,165,000` — live `getdeploymentinfo`) | Returns `true` BEFORE line 1962 (`interpreter.cpp:1922`) | **Yes** (`policy.cpp:90`, checks only SegWit) | **Yes** (`addresses.cpp:58, 107` blocks `bech32m` for all wallets) | **Until `6,165,000`** |
| **Blackcoin More 28.4.2** | `locked_in` (`since: 6,150,000`, activates `6,165,000` — live `getdeploymentinfo`) | Returns `true` BEFORE line 1966 (`interpreter.cpp:1922`) | **Yes** (`policy.cpp:90`, checks only SegWit) | **No** (allowed for descriptor wallets) | **Until `6,165,000`** |

**Recommended Fix:**
1. Gate `TxoutType::WITNESS_V1_TAPROOT` standardness in `IsStandard()` (`src/policy/policy.cpp:90`) — and `bech32m` address generation (`src/wallet/rpc/addresses.cpp`) / `CreateCoinStake()` Taproot handling — on `DEPLOYMENT_TAPROOT` being active, so users cannot accidentally create or fund unprotected `blk1p...` addresses on mainnet before Taproot activates.
2. **Do not** change `interpreter.cpp:1922` unilaterally in 28.4.1 alone (that would split from 26.2.1 if anyone spends a pre-activation `blk1p...` output in a block). If Protocol V3.2 is intended to actually enforce what its comment at `validation.cpp:2450-2454` says (rejecting `v1` spends before Taproot activates), then both 26.2.1 and 28.4.1 would need to check `if (flags & SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM) return set_error(serror, SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);` inside the `!(flags & SCRIPT_VERIFY_TAPROOT)` branch of line 1922; otherwise, update the misleading comment in `validation.cpp` and block `bech32m` creation/relay until Taproot activates.

---

### F-06 [COMPLETED]: PoS Block Assembly DoS Under Protocol V3.2 via v1 Timestamps (`bad-tx-time`) & Tight Coinstake Weight Headroom

**Status:** Completed — merged in `v28.x-dev` (`9a20f60ed9`) and `26.x` (`fcff422b42`).

**Locations:**
- `src/node/miner.cpp:143-154` (`resetBlock`), `src/node/miner.cpp:186-278` (`BlockAssembler::CreateNewBlock`), `src/node/miner.cpp:327-354` (`TestPackage`, `TestPackageTransactions`)
- `src/node/types.h:40-45` (`coinbase_max_additional_weight = 4000`, `coinbase_output_max_additional_sigops = 400`)
- `src/policy/policy.h:23` (`DEFAULT_BLOCK_MAX_WEIGHT = MAX_BLOCK_WEIGHT - 4000`)
- `src/validation.cpp:4136` (`CheckBlock` V3.2 `bad-tx-time` check)

**Root Cause:**
1. **Unmasked vs. masked PoS timestamp mismatch (Primary Issue — affects both 26.2.1 and 28.4.1 under V3.2):**
   - `CreateNewBlock()` sets `pblock->nTime = GetAdjustedTimeSeconds()` (unmasked, e.g., `1796050010`) at line 186 and calls `addPackageTxs(*m_mempool, ..., pblock->nTime)` at line 193.
   - `TestPackageTransactions()` (line 349) accepts any mempool transaction with `tx.nTime <= 1796050010`.
   - For PoS (`if (pwallet)`), line 221 then masks `txCoinStake.nTime &= ~0xf` (rounding **down** by up to 15 seconds, e.g., to `1796050000`) and line 255 overwrites `pblock->nTime = txCoinStake.nTime = 1796050000`.
   - Under **Protocol V3.2** (`src/validation.cpp:4136`), `CheckBlock()` rejects any block where `tx->nTime > block.GetBlockTime()` with `bad-tx-time`. Thus every v1 transaction with `tx.nTime` in `(now & ~0xf, now]` (15 of every 16 seconds) poisons the staker's block template!
2. **Tight coinstake weight headroom (Secondary Issue):**
   - `resetBlock()` reserves `coinbase_max_additional_weight = 4,000` weight and `400` sigops (which is designed for Bitcoin Core's single coinbase tx, not coinbase + a multi-input coinstake). Combined with `DEFAULT_BLOCK_MAX_WEIGHT = MAX_BLOCK_WEIGHT - 4000`, total default weight headroom for header + coinbase + coinstake is **8,000 weight** (and only **4,000** if `-blockmaxweight=4000000` is configured). A 10-input legacy coinstake (~6,800 weight) + coinbase + header (~850 weight) approaches ~7,650 weight and can overflow `MAX_BLOCK_WEIGHT` with larger inputs/scripts or custom `-blockmaxweight`, while `CreateNewBlock()` skips `TestBlockValidity()` for PoS blocks (`miner.cpp:301`). *(Note: the 400 reserved sigops in `resetBlock()` are sufficient for standard 10-input coinstakes, which use <= ~56 sigops.)*

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Aligns PoS `pblock->nTime` *Before* `addPackageTxs()`? | Refuses Coinstake Time Drift After Selection? | Weight / SigOp Headroom Reserved in `resetBlock()` + Cap | Vulnerable to V3.2 `bad-tx-time` Staker DoS? |
| :--- | :---: | :---: | :--- | :---: |
| **Bitcoin Core 28.4.0** | N/A (pure PoW, no `tx.nTime`) | N/A | 4,000 + 4,000 weight / 400 sigops (coinbase only) | **No** |
| **Blackcoin More 26.2.1** | **No** (`src/node/miner.cpp:171,189,220`; line 256 also overwrites `pblock->nTime` via `GetMaxTransactionTime`!) | **No** | 4,000 + 4,000 weight / 400 sigops | **Yes (HIGH — fails `bad-cs-time` / `bad-pos-time` even pre-V3.2!)** |
| **Blackcoin More 28.4.1** | **No** (`src/node/miner.cpp:186,193,221`) | **No** | 4,000 + 4,000 weight / 400 sigops | **Yes (HIGH — activates with V3.2!)** |

**Impact:**
Once Protocol V3.2 activates, an attacker broadcasting a single cheap v1 transaction per second with `tx.nTime = now` causes any 28.4.1 or 26.2.1 staker waking mid-slot (e.g., on a new block arrival) to include that tx and then fail its own `CheckBlock()` (`bad-tx-time`), wasting valid stake kernels and degrading block production.

**Recommended Fix:**
1. In `BlockAssembler::CreateNewBlock()` (both 28.4.1 and 26.2.1), when `pwallet != nullptr`:
   - Compute and mask `pblock->nTime &= ~chainparams.GetConsensus().nStakeTimestampMask;` **before** calling `addPackageTxs()` (and pass that same timestamp into `txCoinStake.nTime`).
   - Reserve extra weight headroom for the coinstake transaction (e.g., `nBlockWeight += 12000;` when `pwallet != nullptr`) so a 10-input coinstake can never push a full block over `MAX_BLOCK_WEIGHT`.
   - If `txCoinStake.nTime` ever moves earlier than `pblock->nTime` during `CreateCoinStake()` (currently `nSearchInterval == 1`, so `n == 0`), refuse or prune any selected tx with `tx->nTime > txCoinStake.nTime`.

---

## Medium & Low Findings

### F-07 [COMPLETED — Medium]: Wallet Send Change Reduction Can Produce Negative or Dust Change Output

**Status:** Completed — merged in `v28.x-dev` (`ab207d3b8c`) and `26.x` (`1945b5557a`).

**Locations:**
- `blackcoin-more-284/src/wallet/spend.cpp:1235-1243` (28.4.1)
- `blackcoin-more/src/wallet/spend.cpp:1146-1154` (26.2.1 — also missing `!coin_selection_params.m_subtract_fee_outputs`)

**Details:**
In Bitcoin Core 28.4.0 (`bitcoin/src/wallet/spend.cpp:1261-1270`), `fee_needed` is strictly linear in `nBytes`, so coin selection always selects enough fee when change is present and Bitcoin Core only ever *increases* change (`fee_needed < current_fee`). Because Blackcoin's `GetMinFee(nBytes, current_time)` enforces a floor/step (`MIN_TX_FEE` / `TX_FEE_PER_KB`), `fee_needed` can exceed `current_fee` after exact tx size estimation, so Blackcoin added a change-reduction branch:
```cpp
// Blackcoin: and if we don't pay enough fees, reduce the change
else if (!coin_selection_params.m_subtract_fee_outputs && change_pos && fee_needed > current_fee) {
    auto& change = txNew.vout.at(*change_pos);
    change.nValue -= fee_needed - current_fee;
    current_fee = result.GetSelectedValue() - CalculateOutputValue(txNew);
    if (fee_needed != current_fee) {
        return util::Error{Untranslated(STR_INTERNAL_BUG("Change adjustment: Fee needed != fee paid"))};
    }
}
```
If `fee_needed - current_fee` reduces `change.nValue` below dust (`IsDust(change, relayDustFee())` — e.g., `54,600` satoshis for P2PKH at `DUST_RELAY_TX_FEE = 100000`), the wallet creates and commits a **dust transaction** rejected by mempool (leaving a stuck tx in the wallet—and because RBF is disabled in Blackcoin, the user cannot fee-bump/replace it and must recover manually via `abandontransaction`). If `fee_needed - current_fee >= change.nValue`, `change.nValue` becomes **zero or negative** (`bad-txns-vout-empty`, `bad-txns-vout-negative`, or uncaught `std::runtime_error` in `GetValueOut()`).

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Has Change-Reduction Branch? | Guards `!m_subtract_fee_outputs`? | Guards Negative / Zero / Dust Change? | Status |
| :--- | :---: | :---: | :---: | :--- |
| **Bitcoin Core 28.4.0** | No (linear fee; only increases change) | N/A | N/A | **Not affected** |
| **Blackcoin More 26.2.1** | Yes (`spend.cpp:1147-1154`) | **No** | **No** | **Vulnerable (MEDIUM)** |
| **Blackcoin More 28.4.1** | Yes (`spend.cpp:1236-1243`) | Yes | **No** | **Vulnerable (MEDIUM)** |

**Recommended Fix:**
Add negative, zero, and dust change guards in `28.4.1` (using `change_pos` / `std::nullopt`) and `26.2.1`:
- If `fee_needed - current_fee >= change.nValue`, erase the change output and set `change_pos = std::nullopt`.
- Otherwise subtract `fee_needed - current_fee`, check `MoneyRange(change.nValue)`, and if `change.nValue < coin_selection_params.min_viable_change || IsDust(change, wallet.chain().relayDustFee())`, erase the change output and set `change_pos = std::nullopt`.
- Recalculate `current_fee` and return an error if `fee_needed > current_fee` (note: the existing `current_fee > wallet.m_default_max_tx_fee` check at line 1309 already caps any dust-to-fee conversion).

---

### F-08 [COMPLETED — Medium]: `checkkernel` with `createblocktemplate=true` Always Fails on Mainnet

**Status:** Completed — merged in `v28.x-dev` (`8efa77a43d`, `65e483c0fd`) and `26.x` (`b04868c4a9`, `88ca2d4f9f`): sets `options.test_block_validity = false` and passes `options.pos_block_time = nTime` into `CreateNewBlock()`.

**Locations:**
- `blackcoin-more-284/src/wallet/rpc/staking.cpp:344-353`, `src/node/miner.cpp:208-212, 301-304` (28.4.1)
- `blackcoin-more/src/wallet/rpc/staking.cpp:319`, `src/node/miner.cpp:263-266` (26.2.1 — same bug)

**Details:**
`checkkernel` calls `BlockAssembler{active_chainstate, &mempool, options}.CreateNewBlock(CScript(), nullptr, &fPoSCancel, &nFees)` with default `options.test_block_validity = true`. Because `pwallet == nullptr`:
1. `CreateNewBlock()` enters the **Proof-of-Work** branch (`miner.cpp:208-212`): sets `pblock->nBits` to the PoW target and `coinbaseTx.vout[0].nValue = nFees + 10000 * COIN`, with no coinstake (`pblock->IsProofOfStake() == false`).
2. At `miner.cpp:301`, because `!pblock->IsProofOfStake() && m_options.test_block_validity`, it invokes `TestBlockValidity()`.
3. `TestBlockValidity()` calls `ContextualCheckBlockHeader(..., /*fProofOfStake=*/false)` (`validation.cpp:4274`), which immediately fails with **`reject-pow`** on mainnet (`nHeight > 10000`) and throws `std::runtime_error("CreateNewBlock: TestBlockValidity failed: reject-pow")`.

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | Has `checkkernel` RPC? | `CreateNewBlock()` Call in `checkkernel` | `test_block_validity` Result on Mainnet (`nHeight > 10000`) | Status |
| :--- | :---: | :--- | :--- | :--- |
| **Bitcoin Core 28.4.0** | No (PoW-only) | N/A | N/A | **Not applicable** |
| **Blackcoin More 26.2.1** | Yes (`staking.cpp:319`) | `pwallet = nullptr`, `test_block_validity = true` | Throws `TestBlockValidity failed: reject-pow` | **Broken on mainnet** |
| **Blackcoin More 28.4.1** | Yes (`staking.cpp:345`) | `pwallet = nullptr`, `test_block_validity = true` | Throws `TestBlockValidity failed: reject-pow` | **Broken on mainnet** |

**Recommended Fix:**
- Set `options.test_block_validity = false;` (and pass the masked PoS timestamp `options.pos_block_time = nTime;`) in `checkkernel` so `CreateNewBlock()` returns the raw template without failing `reject-pow` past `nLastPOWBlock`.

---

### F-09 [COMPLETED — Low]: `AvailableCoins()` Missing `if (nDepth < 0) continue;` Guard

**Status:** Completed — merged in `v28.x-dev` (`ab207d3b8c`) and `26.x` (`1945b5557a`).

**Locations:**
- `blackcoin-more-284/src/wallet/spend.cpp:337-340`, `src/wallet/rpc/coins.cpp:570-573, 642-646` (28.4.1)
- `blackcoin-more/src/wallet/spend.cpp:331-334` (26.2.1)
- `bitcoin/src/wallet/spend.cpp:335-337` (Bitcoin Core 28.4.0 reference)

**Details:**
`GetTxDepthInMainChain(wtx)` returns a **negative** depth (`< 0`) when a wallet transaction is **conflicted** (`TxStateBlockConflicted`). Even though Blackcoin disables RBF (so wallets do not accumulate RBF-replaced conflicts), PoS wallets routinely generate `nDepth < 0` entries from **orphaned coinstakes** whenever a losing stake's kernel UTXO is later staked or spent in the main chain (as well as from reorged double-spends).
- Bitcoin Core 28.4.0 explicitly skips all `nDepth < 0` entries in `AvailableCoins()` (`if (nDepth < 0) continue;`), and Blackcoin's own `AvailableCoinsForStaking()` (`src/wallet/staking.cpp:124`) keeps this guard.
- In `26.2.1` and `28.4.1`'s `AvailableCoins()`, `if (nDepth < 0) continue;` was accidentally dropped during an earlier rebase.
- Because `listunspent` (`src/wallet/rpc/coins.cpp:570-573`) does not validate `nMinDepth >= 0` and defaults `include_unsafe = true`, calling e.g. `listunspent -10` passes `cctl.m_min_depth = -10` and `only_safe = false` into `AvailableCoins()` — causing **conflicted/orphaned transactions to be returned as unspent outputs**!

**3-Way Comparison (`bitcoin` vs. `26.2.1` vs. `28.4.1`):**

| Codebase | `if (nDepth < 0) continue;` in `AvailableCoins()`? | `listunspent -10` Returns Conflicted Txs? |
| :--- | :---: | :---: |
| **Bitcoin Core 28.4.0** | **Yes** (`spend.cpp:336-337`) | **No** |
| **Blackcoin More 26.2.1** | **No** (`spend.cpp:331-334`) | **Yes** |
| **Blackcoin More 28.4.1** | **No** (`spend.cpp:337-340`) | **Yes** |

**Recommended Fix:**
Restore `if (nDepth < 0) continue;` immediately after `int nDepth = wallet.GetTxDepthInMainChain(wtx);` in `src/wallet/spend.cpp:338` (matching Bitcoin Core 28.4.0 and `AvailableCoinsForStaking()`).

---

## Residual Follow-Ups Caught in Re-Verification (2026-12-05)

### R-01 [COMPLETED — Test Suite]: Stale P2A Assertions After F-03 (`28.4` only)
- **Locations:** `src/test/script_standard_tests.cpp:131-138`, `src/test/transaction_tests.cpp:1030-1034`, `src/test/script_tests.cpp:1280-1291`, `test/functional/mempool_accept.py:403-410`, `test/functional/rpc_decodescript.py:190-194`, `test/functional/rpc_signrawtransactionwithkey.py`
- **Resolution:** Updated unit tests to assert `Solver(OP_1 <0x4e73>) == TxoutType::WITNESS_UNKNOWN`, `CheckIsNotStandard(..., "scriptpubkey")`, and `!SignSignature(...)` for P2A; updated functional tests (`mempool_accept.py`, `rpc_decodescript.py`, `rpc_signrawtransactionwithkey.py`) accordingly. Note: `test/functional/feature_anchors.py` tests P2P `anchors.dat` (not P2A) and was left untouched.

### R-02 [COMPLETED — RPC]: `checkkernel` Template Misses F-06 Masked-Time & Weight Guard (`28.4` & `26.x`)
- **Status:** Completed — merged in `v28.x-dev` (`65e483c0fd`) and `26.x` (`88ca2d4f9f`).
- **Resolution:** Added optional `uint32_t pos_block_time{0}` to `BlockAssembler::Options` and set `options.pos_block_time = nTime` in `checkkernel`, so `CreateNewBlock()` applies the PoS timestamp mask and `+12,000` coinstake weight reserve before `addPackageTxs()` even when `pwallet == nullptr`.

---

## Cross-Item Interactions & Fix Dependencies

Cross-checking findings against each other reveals several compounding exploit paths and mandatory fix-ordering constraints:

| Pair | Interaction / Dependency | Practical Consequence |
| :--- | :--- | :--- |
| **F-01 × F-02** | **Compounding critical exploit** | Alone, F-01 mints 10,000 BLK in a PoW block past `nLastPOWBlock = 10000`, normally locked for 500 blocks. Combined with F-02, the attacker places a `v1` tx (`tx.nTime = 0`, non-coinstake so `block.IsProofOfWork()` stays `true`) at `vtx[1]` in the **same block** (`depth == 0`, 0 fee) — minting and spending 10,000 BLK atomically before a 1-block reorg can intervene. |
| **F-02 × F-04** | **Mandatory joint fix** | Fixing F-04 (`coin_time = 0` for v2 txs in `AddCoins()`) makes local stakers store `coin.nTime == 0` for their own coinstakes just like peers, which is the exact precondition F-02's `v1 (nTime = 0)` bypass uses (`0 > 0` is false). **Ship F-02 and F-04 together.** |
| **F-03 × F-05** | **Shared code path (`interpreter.cpp:1920-1971`, `policy.cpp:71-96`)** | Both stem from Protocol V3.2 promoting `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` to consensus. Removing P2A (`interpreter.cpp:1963`, F-03) is required in `28.4.1` to *prevent* a split from `26.2.1`. For F-05, gating `IsStandard()` / `getnewaddress` / `CreateCoinStake()` on `DEPLOYMENT_TAPROOT` is safe in `28.4.1` alone, whereas any change to `interpreter.cpp:1922` **must** be coordinated identically on both `26.2.1` and `28.4.1` or it will introduce a new split like F-03. |
| **F-04 × F-06** | **Shared `bad-tx-time` trigger under V3.2 (Resolved)** | Originally `CheckBlock()` checked `tx->nTime` without `version < 2` (F-04), while PoS `CreateNewBlock()` masked `pblock->nTime` down after `addPackageTxs()` (F-06). Both are now fixed (`validation.cpp:3887-3888` and `miner.cpp:190-196`). |
| **F-01 × F-08** | **Explains `TestBlockValidity` vs. `AcceptBlock` asymmetry** | `TestBlockValidity()` (`validation.cpp:4793`) checks `ContextualCheckBlockHeader(..., block.IsProofOfStake())`, which is why `checkkernel` (F-08) fails with `reject-pow` on mainnet while `AcceptBlock()` (using header `nFlags`) missed F-01. Now that F-08 disables `test_block_validity` for the `checkkernel` template, F-01 ensures the raw PoW-shaped template can never be accepted on mainnet. |
| **F-07 × F-09** | **Wallet send pipeline (`src/wallet/spend.cpp`)** | F-09 (`AvailableCoins()` missing `nDepth < 0`) is upstream of coin selection and change reduction (F-07); fixing both secures the entire wallet spend path. |

---

## Verified Clean Areas

The following attack vectors were specifically audited and confirmed properly mitigated in `28.4.2`:
- **Fee double-counting & block-level inflation invariant:** Fixed under Protocol V3.2 (`src/validation.cpp:2456, 2469-2489`), with overflow-safe `CAmount` arithmetic (`MAX_MONEY == INT64_MAX`) across `tx_check.cpp`, `tx_verify.cpp`, `transaction.cpp`, and `validation.cpp` (with **F-01** fixed so PoW subsidy cannot be claimed past `nLastPOWBlock`).
- **Duplicate inputs (CVE-2018-17144):** Checked in `CheckTransaction()` prior to `ConnectBlock()`.
- **PoS coinbase output emptiness:** `CheckBlock()` (`src/validation.cpp:3849-3858`) enforces `vout[0].IsEmpty()` and either 1 output (no witness commitment) or 2 outputs with `vout[1].nValue == 0` (witness commitment `OP_RETURN`).
- **Multiple coinbases / coinstakes:** `CheckBlock()` (`src/validation.cpp:3834-3836`, `3865-3868`) rejects coinbase at index `>= 1` and coinstake at index `>= 2` in both PoS and PoW blocks; `PreChecks()` (`src/validation.cpp:778-811`) rejects loose coinbases and coinstakes from mempool.
- **`block.fChecked` caching:** Requires `fCheckPOW && fCheckMerkleRoot && fCheckSig` (`src/validation.cpp:3899`).
- **Undo/reorg coinbase & coinstake handling:** `undo.h` serializes both `fCoinBase` and `fCoinStake`; `DisconnectBlock()` verifies both flags; `UpdateForReorg()` skips re-adding coinbase/coinstake to mempool and evicts immature coinbase/coinstake spends on reorg.
- **Staking-only wallet unlock (`m_wallet_unlock_staking_only`):** Centrally enforced in `EnsureWalletIsUnlocked()` (`src/wallet/rpc/util.cpp:102`), guarding `send`, `sendall`, `sendtoaddress`, `signrawtransactionwithwallet`, `burn`, `burnwallet`, `optimizeutxoset`, and key export RPCs.
- **Wallet `burn` / `burnwallet` `OP_RETURN` preservation:** `ExtractDestination()` stores `CNoDestination(scriptPubKey)` which preserves the `OP_RETURN` script via `CScriptVisitor::operator()(const CNoDestination&)` (`src/addresstype.cpp:113, 130-133`).
- **`GetBalance` immature coinbase vs. stake credit:** Mutually exclusive (`IsTxImmatureCoinBase` vs. `IsTxImmatureCoinStake`); no double-counting.

---

## Pre-Launch Action Plan

1. **Completed Audit Items (`F-01`–`F-09`, `R-02`):**
   - [x] **F-01** (`nFlags` / `IsProofOfStake()` / `nLastPOWBlock` enforcement — including `ConnectBlock()` parity covering `-reindex-chainstate`, bidirectional `ProcessNetBlock()`, `AcceptBlock()` `pindex->nFlags` reconciliation, and merkle-root-before-header reorder) — `v28.x-dev` (`ba608efa72`), `26.x` (`e5382dfbbf`, after `OLD_VERSION` cleanup `b29d63d90c`).
   - [x] **F-02** (`tx_verify.cpp` maturity & min-fee enforcement using `nBlockTime` under V3.2) — `v28.x-dev` (`c051adec3a`), `26.x` (`1e4114855a`).
   - [x] **F-03** (`IsPayToAnchor` removal in `interpreter.cpp` and `solver.cpp`) — `v28.x-dev` (`645cce07db`); `26.x` unaffected.
   - [x] **F-04** (`AddCoins` / `CCoinsViewMemPool` v2 `coin.nTime = 0` + `CheckBlock` `version < 2` guard) — `v28.x-dev` (`55768746c0`), `26.x` (`1c833d3b3b`).
   - [x] **F-05** closed — mainnet Taproot is **`locked_in`** (`since: 6,150,000`, live `getdeploymentinfo` at `6,150,220` = `221/221` signalling) and activates at height **`6,165,000`**.
   - [x] **F-06** (`miner.cpp` PoS timestamp mask before `addPackageTxs()`, `txCoinStake.nTime` reuse, `+12,000` weight headroom, and `26.x` `!IsProofOfStake()` guard) — `v28.x-dev` (`9a20f60ed9`), `26.x` (`fcff422b42`).
   - [x] **F-07 & F-09** (`spend.cpp` change dust/negative guard + `AvailableCoins()` `nDepth < 0` guard) — `v28.x-dev` (`ab207d3b8c`), `26.x` (`1945b5557a`).
   - [x] **F-08 & R-02** (`checkkernel` `options.test_block_validity = false` + `options.pos_block_time = nTime`) — `v28.x-dev` (`8efa77a43d`, `65e483c0fd`), `26.x` (`b04868c4a9`, `88ca2d4f9f`).
   - [x] Post-V3.2 checkpoints, `defaultAssumeValid`, `nMinimumChainWork`, and `chainTxData` updated — `v28.x-dev` (`ba5eab933e`), `26.x` (`7099db129f`).
2. **Remaining Pre-Release & Post-Activation Follow-Ups:**
   - [x] **R-01 (`28.4` only):** updated stale P2A assertions in `src/test/script_standard_tests.cpp`, `src/test/transaction_tests.cpp`, `src/test/script_tests.cpp`, `test/functional/mempool_accept.py`, `test/functional/rpc_decodescript.py`, and `test/functional/rpc_signrawtransactionwithkey.py` (`feature_anchors.py` is P2P `anchors.dat`, untouched).
   - [ ] **Branch sync before release:** cherry-pick/merge `F-04`, `F-06`, `F-07`, `F-08`, `F-09`, and `R-02` into release branch `28.x` (keeping `g_relax_network_mask = false`) and merge `26.x` into `master`.
   - [x] **Taproot policy (`26.x`):** `bech32m` remains intentionally blocked in `26.2.2` (`addresses.cpp:58, 107`) — users wanting Taproot should upgrade to `v28.4.x`.
3. **Follow-Up Regression Tests:**
   - Header `nFlags` mismatch in both PoW→PoS and PoS→PoW directions, plus bogus-body header-poisoning resilience (`CheckMerkleRoot` before `BLOCK_FAILED_VALID`).
   - v1 (`nTime = 0` / `1`) spend of immature v2 coinbase & coinstake at depth 0 and depth 1 (and combined with PoW cutoff enforcement).
   - `P2A` (`OP_1 0x02 0x4e73`) output creation & spend under Protocol V3.2 (verifying `28.4` matches `26.x`).
   - Locally mined PoW coinbase and locally staked PoS coinstake UTXO `coin.nTime == 0` parity with peers.
   - Mid-slot v1 tx inclusion during PoS `CreateNewBlock()` & `checkkernel [...] true`, plus 10-input coinstake weight headroom.
   - Wallet change reduction below dust/zero (`F-07`) and `listunspent -N` skipping conflicted transactions (`F-09`).
