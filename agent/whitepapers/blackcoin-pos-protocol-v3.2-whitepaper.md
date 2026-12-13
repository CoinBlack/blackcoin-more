# Blackcoin's Proof-of-Stake Protocol v3.2

**BlackcoinDev, Lateminer**  
(`dev@blackcoin.dev`, `lateminer@protonmail.com`)  
https://blackcoinmore.org · https://blackcoin.org  
*December 2026*

---

## Abstract

Blackcoin's Proof-of-Stake (PoS) protocol has evolved through three prior major revisions: PoS v2.0 removed coin-age weighting and transitioned block hashing to SHA-256d [2]; PoS v3.0 introduced a fixed block subsidy and `OP_RETURN` block-signing keys [3]; and PoS v3.1 eliminated the legacy transaction timestamp field to achieve Bitcoin-compatible `v2` transaction serialization [4].

This paper specifies **Proof-of-Stake Protocol v3.2**, activated on the Blackcoin mainnet at block `6,131,097` (`2026-11-30 13:00:32 UTC`). Protocol v3.2 strengthens monetary integrity through single-counted transaction fees and an explicit block-level conservation-of-money invariant, formalizes deterministic block-time validation for `v2+` transactions, restricts unactivated witness versions (`v > 1`), and establishes a decoupled **`OP_RETURN` SignKey staking architecture**. Together, these changes enable native SegWit (`P2WPKH`) and Taproot (`P2TR`) staking, retire legacy bare-`P2PK` reward outputs, and guarantee `v2` coinstake transaction-ID uniqueness while maintaining full compatibility with modern Bitcoin Core (`28.4`) script and transaction standards.

---

## 1. Introduction

Since its launch on February 24, 2014 as the first pure Proof-of-Stake cryptocurrency, Blackcoin has treated protocol simplicity, continuous online participation, and alignment with peer-reviewed Bitcoin engineering as core design principles.

Each milestone in Blackcoin's protocol history resolved a concrete structural weakness:

| Protocol | Activation (UTC) | Mainnet Block | Primary Contribution |
| :--- | :--- | ---: | :--- |
| **PoS v1.0** | `2014-02-24 06:00` | `0` *(PoS > `10,000`)* | Initial pure PoS after 10,000-block Scrypt PoW distribution |
| **PoS v2.0** | `2014-08-03 08:13` | `319,002` | Removed coin-age weight; `16s` slots; `+15s` future drift; `64s` spacing; SHA-256d block hashing |
| **PoS v3.0** | `2015-10-05 07:00` | `872,456` | Fixed `1.5 BLK` subsidy; 256-bit per-block stake modifier; `OP_RETURN` signing-key extension |
| **PoS v3.1** | `2024-04-24 06:00` | `4,908,715` / `5,805,000` | Removed `nTime` from `v2+` transactions (Bitcoin wire format); CSV and SegWit v0 (`blk1q...`) |
| **PoS v3.2** | `2026-11-30 13:00` | `6,131,097` | Block-level monetary conservation; deterministic `v2+` rules; witness `v > 1` gating; modern `OP_RETURN` SignKey staking |

*Table 1. Chronological progression of Blackcoin's Proof-of-Stake protocol.*

Protocol v3.2 completes the transition begun in PoS v3.1. Rather than patching individual edge cases in isolation, it establishes clear invariants for block value conservation, transaction-time determinism, script extensibility, and native staking across modern output types.

---

## 2. Background and Motivation

Four architectural limitations in prior implementations motivated the v3.2 specification:

### 2.1 Absence of a Block-Level Conservation Invariant

Prior to v3.2, PoS block reward validation verified only that the coinstake's net reward did not exceed `nFees + subsidy`. It relied on an intermediate fee accumulator rather than directly checking total block outputs against total block inputs. An upstream rebase regression that accumulated transaction fees twice therefore allowed a modified staker to claim `2×` the fee of a self-transaction and create unbacked coins. A sound monetary protocol must enforce value conservation directly at the block level.

### 2.2 Legacy `P2PK` Coupling in Block Signing

Traditional PoS block verification extracted the block-signing public key directly from `coinstake.vout[1]` as a bare Pay-to-Public-Key (`P2PK`) output. This created two drawbacks:

1. Every staking reward exposed a raw public key in the UTXO set, preventing stakers from keeping funds in `P2PKH`, SegWit (`P2WPKH`), or Taproot (`P2TR`) outputs.
2. Retiring legacy `P2PK` outputs was impossible while block validation required `vout[1]` to be a spendable `P2PK` reward.

### 2.3 `v2` Coinstake Transaction-ID Collisions

PoS v3.1 removed the 4-byte `nTime` field from `v2+` transactions [4]. Because modern wallets generate deterministic RFC 6979 signatures and `v2` sighashes omit `nTime`, a coinstake constructed with identical inputs, outputs, and signing keys produces identical serialized bytes — creating a risk of duplicate coinstake transaction identifiers across distinct time slots.

### 2.4 Timestamp Ambiguity and Unguarded Witness Versions

Without explicit v3.2 rules, `v2+` transactions could still interact ambiguously with legacy timestamp checks, and outputs using unactivated witness versions (`OP_2` through `OP_16`) remained anyone-can-spend rather than explicitly reserved for future protocol upgrades.

---

## 3. Proof-of-Stake Protocol v3.2 Specification

### 3.1 Activation Rule

Protocol v3.2 rules apply to every block whose header timestamp $t_{\text{block}}$ satisfies:

$$t_{\text{block}} > T_{\text{v3.2}}, \qquad T_{\text{v3.2}} = 1796043600 \;\; (\text{2026-11-30 13:00:00 UTC}) \tag{1}$$

Because post-v2 headers enforce strictly increasing timestamps ($t_h > t_{h-1}$) and median-time-past equals the block timestamp itself, activation is immediate with zero lag. On mainnet, Protocol v3.2 locked permanently at block **`6,131,097`** (`28612872c6c56b9d0cc5ffa428cd6e698f700c3af8e937bae26a56f281bdea68`, $t = 1796043632$).

### 3.2 Monetary Conservation and Fee Accounting

Under Protocol v3.2, every block must satisfy two independent value-accounting rules:

1. **Single-Counted Transaction Fees:** For every non-coinbase, non-coinstake transaction $tx$ in the block, its fee $f(tx) = \sum \text{in}(tx) - \sum \text{out}(tx)$ is summed exactly once into the block fee total $F = \sum f(tx)$. The coinstake's net reward must satisfy:

$$R_{\text{coinstake}} = \sum \text{out}(tx_1) - \sum \text{in}(tx_1) \;\le\; F + S(h) \tag{2}$$

   where $S(h) = 1.5\text{ BLK}$ is the fixed PoS block subsidy.

2. **Block-Level Conservation of Money (`bad-blk-inflation`):** Independently of `nFees`, total value created across all transactions in the block (evaluated in overflow-free 256-bit unsigned arithmetic) must never exceed total spent input value plus the block subsidy:

$$\sum_{tx \in B} \sum_{o \in \text{out}(tx)} v(o) \;\le\; \sum_{tx \in B} \sum_{i \in \text{in}(tx)} v(i) + S(h) \tag{3}$$

   Any block violating Equation (3) is rejected unconditionally. In addition, all signed value additions are range-checked against `MAX_MONEY` to preclude signed integer overflow.

### 3.3 Deterministic Block-Time Rules for `v2+` Transactions

For transactions with signed version $\text{int32}(tx.\text{version}) \ge 2$:

- **Wire format:** The 4-byte `nTime` field is omitted from serialization and from all sighash algorithms (Legacy, BIP 143 SegWit v0, and BIP 341 Taproot), matching Bitcoin's transaction layout byte-for-byte.
- **UTXO timestamp normalization:** Stored coin timestamps are normalized to `0` for `v2+` transactions.
- **Deterministic evaluation:** Coinbase/coinstake maturity, minimum fee rules, and temporal validation derive solely from the enclosing block's timestamp $t_{\text{block}}$ rather than local node wall-clock time.
- **Historical compatibility:** Legacy `v1` transactions retain their serialized `nTime` field and `tx.nTime <= block.nTime` check exclusively for historical chain replay.

### 3.4 Script Rules, Witness Boundaries, and Coinstake Placement

Protocol v3.2 formalizes Blackcoin's script and block-structure boundaries:

- **Active witness versions:** Native SegWit v0 (`P2WPKH`, `P2WSH`; buried at mainnet block `5,805,000`) and Taproot v1 (`P2TR`, BIPs 340–342; BIP9 signaling active on mainnet via bit 2) are supported.
- **Unknown witness rejection:** Creating or spending outputs with witness version $v > 1$ is rejected under v3.2 (`bad-unknown-witness-version`), reserving higher versions cleanly for future scheduled upgrades.
- **Strict coinstake placement:** A PoS block must contain its coinstake strictly at transaction index `1` (`vtx[1]`). Any coinstake appearing at index $\ge 2$, or inside a PoW block, is invalid.
- **Canonical signatures:** Low-S ECDSA signatures (`SCRIPT_VERIFY_LOW_S`), strict DER encoding (`SCRIPT_VERIFY_DERSIG`), P2SH, CLTV, CSV, and SegWit are enforced as mandatory script rules.

---

## 4. Modern Proof-of-Stake Mechanics (`v28.4`)

### 4.1 Stake Modifier and Kernel Inequality

Blackcoin's PoS lottery is pure SHA-256d and independent of coin age, incentivizing continuous network connectivity.

1. **Per-Block 256-Bit Stake Modifier:** Recomputed at every height $h$ to prevent long-horizon precomputation:

$$M_h = \text{SHA256d}\!\left(K_h \parallel M_{h-1}\right), \qquad M_0 = 0 \tag{4}$$

   where $K_h$ is the winning coinstake kernel input's previous transaction hash (`vin[0].prevout.hash`) for PoS blocks, or the block hash for PoW blocks.

2. **Kernel Proof Condition:** A mature UTXO (depth $\ge 500$ blocks, approximately 8.9 hours) with value $V$ in satoshis is eligible to forge a block at masked timestamp $t$ ($t \bmod 16 = 0$, $t > t_{h-1}$, $t \le t_{\text{now}} + 15\text{s}$) if and only if:

$$\text{SHA256d}\!\left(M_{h-1} \parallel t_{\text{from}} \parallel \text{prevout.hash} \parallel \text{prevout.n} \parallel t\right) \;\le\; \text{target}(h) \times V \tag{5}$$

   where $t_{\text{from}}$ is the timestamp of the block containing the staked UTXO and $\text{target}(h)$ is the per-block retargeted difficulty (`16`-minute retargeting window, `64`-second target spacing).

### 4.2 Decoupled Block-Signing via `OP_RETURN` SignKey Carrier

To allow native staking across `P2PKH`, `P2WPKH`, and `P2TR` without a hard fork, modern Blackcoin decouples the **reward destination** from the **block-signing key** by placing an unspendable `OP_RETURN` carrier in `coinstake.vout[1]` (extending PoS v3.0's `0x6a` rule [3]):

| Output Index | Legacy PoS Coinstake (`v1`) | Modern PoS v3.2 Coinstake (`v2`) |
| :---: | :--- | :--- |
| **`vout[0]`** | Empty marker (`0 BLK`, empty script) | Empty marker (`0 BLK`, empty script) |
| **`vout[1]`** | Spendable bare `P2PK` reward *(exposes raw pubkey in UTXO set)* | **`OP_RETURN <33B compressed SignKey> <4B LE masked timestamp>`** (`0 BLK`, provably unspendable — never enters UTXO set) |
| **`vout[2]`** | Optional split `P2PK` reward | **Primary reward output** — preserves native type (`P2PKH`, `P2WPKH`, or `P2TR`; legacy `P2PK` auto-migrates to `P2PKH`) |
| **`vout[3]`** | Optional dev-fund output | Optional 50/50 split output (when credit $\ge 500\text{ BLK}$) |
| **`vout[4]`** | — | Optional voluntary dev-fund donation (default `20%` of subsidy = `0.30 BLK`, wallet-configurable) |

*Table 2. Comparison of legacy bare-`P2PK` and modern `OP_RETURN` SignKey coinstake layouts.*

This construction yields four direct protocol properties:

1. **Zero-hard-fork native SegWit & Taproot staking:** The kernel input (`vin[0]`) is authenticated by its native spending script (including BIP-141 SegWit witnesses and BIP-340 Schnorr Taproot witnesses), while the reward output (`vout[2]`) retains that native script type.
2. **Automatic bare-`P2PK` retirement:** Staking a legacy bare-`P2PK` UTXO pays its reward to the corresponding `P2PKH` script and supports bidirectional same-key `P2PK` $\leftrightarrow$ `P2PKH` input combining (up to the `250 BLK` combine threshold).
3. **Guaranteed `v2` TxID uniqueness:** Appending the 4-byte little-endian masked block timestamp (`nTime & ~0xf`) inside `vout[1]` alters the serialized coinstake bytes on every 16-second slot, eliminating `v2` coinstake TxID collisions even under deterministic signing.
4. **Zero UTXO set bloat:** Because `vout[1]` begins with `OP_RETURN` and carries `0 BLK`, it is never indexed in the UTXO set.

### 4.3 Block Signature Verification and UTXO Economics

- **Canonical block signature:** Every PoS block carries an ECDSA signature `vchBlockSig` over `block.GetHash()` in canonical low-S strict-DER form, verified against the 33-byte compressed `SignKey` extracted from `coinstake.vout[1]` (or against a legacy bare-`P2PK` `vout[1]` for historical blocks).
- **Subsidy and fee distribution:** Each PoS block mints a constant **`1.5 BLK`** subsidy (~`739,125 BLK`/year) plus `1×` transaction fees. Because the reward is fixed per block rather than proportional to offline coin age, active online stakers receive a higher effective yield whenever fewer coins participate in staking.
- **UTXO management:** Small same-key UTXOs combine up to `250 BLK` to reduce fragmentation; rewards $\ge 500\text{ BLK}$ split evenly across two outputs to maintain smooth staking cadence across the `500`-block maturity window.

---

## 5. Security Analysis

### 5.1 Inflation Resistance

Enforcing both single-counted fee accumulation (Equation 2) and total block-level value conservation (Equation 3) creates defense in depth. Even if an implementation bug were ever introduced in an auxiliary fee counter, Equation (3) independently prevents any block from creating more than `GetBlockSubsidy(h)` net new coins.

### 5.2 Stake-Grinding and Precomputation Resistance

Three mechanisms jointly constrain grinding and precomputation:

1. **Per-block 256-bit stake modifier ($M_h$):** Every new block irreversibly mixes the winning kernel hash into the modifier chain (Equation 4), preventing multi-block lookahead.
2. **16-second timestamp quantization:** Restricting valid timestamps to multiples of `16` seconds with a strict `+15`-second future drift bound limits each UTXO to one kernel evaluation per 16-second window.
3. **Contextual future-drift handling:** Evaluating the `+15`-second wall-clock bound contextually during header checks protects honest peers from spurious bans during minor clock skew while preventing valid historical blocks from being misclassified on local clock adjustments.

### 5.3 Long-Range Fork and Header-DoS Mitigation

Because PoS headers require negligible hashing power compared to PoW, Blackcoin pairs its PoS kernel rules with layered fork defenses:

- **Rolling checkpoints (`500` blocks):** Forks diverging more than `500` blocks (~8.9 hours) behind the active tip are rejected automatically, bounding reorganization depth without relying on a centralized checkpoint server.
- **Hardened release checkpoints:** Historical milestones (including block `6,132,000` on the Protocol v3.2 chain) are verified directly during header acceptance so peers advertising invalidated pre-v3.2 chains are rejected immediately.
- **Header-sync validation:** Initial header pre-synchronization validates PoS `nBits` bounds, post-v2 timestamp masking, and single-block difficulty transition limits to prevent forged low-work header floods.

### 5.4 Script Hygiene and Future Upgrade Safety

Retiring bare-`P2PK` rewards removes exposed public keys from newly created staking UTXOs, while rejecting unactivated witness versions ($v > 1$) prevents anyone-can-spend funds from accumulating prior to future script upgrades (such as SegWit v2 / post-quantum `P2MR` output types). Notably, both Blackcoin's SHA-256d block hashing and its SHA-256d PoS kernel lottery (Equations 4–5) are already hash-based and resistant to Shor's algorithm; future post-quantum migration therefore concerns only transaction and block-signature schemes.

---

## 6. Conclusion

Proof-of-Stake Protocol v3.2 brings Blackcoin's twelve-year pure-PoS architecture into full alignment with modern cryptographic, monetary, and script-validation standards. By pairing an explicit block-level conservation-of-money invariant and deterministic `v2+` transaction rules with a zero-hard-fork `OP_RETURN` SignKey staking design, v3.2 seals fee-accounting inflation vectors, retires legacy bare-`P2PK` staking outputs, resolves `v2` coinstake TxID uniqueness, and unlocks native SegWit and Taproot staking on a Bitcoin-compatible transaction format.

---

## Appendix A: Mainnet Protocol Parameters

| Parameter | Value |
| :--- | :--- |
| **Genesis Block** | `000001faef25dec4fbcf906e6242621df2c183bf232f263d0ba5b101911e4563` (`2014-02-24 06:00:00 UTC`) |
| **Final PoW Block** | Height `10,000` (`0000000000827e4dc601f7310a91c45af8df0dfc1b6fa1dfa5b896cb00c8767c`) |
| **Target Block Spacing / Granularity** | `64 seconds` / `16 seconds` (`nStakeTimestampMask = 0xf`) |
| **Future Drift / Past Limit** | `+15 seconds` / strictly greater than previous block time |
| **Difficulty Retargeting** | Per-block (`nTargetTimespan = 960s` / `16 minutes`) |
| **PoS Block Subsidy** | Fixed `1.5 BLK` |
| **Coinbase / Stake Maturity** | `500 blocks` (~8.9 hours) |
| **Max Reorganization Depth** | `500 blocks` (rolling sync checkpoint) |
| **Address Prefixes (Mainnet)** | P2PKH: `B...` (`25`) · P2SH: `b...` (`85`) · Bech32/Bech32m HRP: `blk` (`blk1q...`, `blk1p...`) |
| **Protocol v3.2 Activation** | `nProtocolV3_2Time = 1796043600` (`2026-11-30 13:00:00 UTC`), Block `6,131,097` |
| **Protocol v3.2 Checkpoint** | Block `6,132,000` (`ee039f515464a3bc12fc539a2591a72dbb48807656fdb4a53a86526bcb3cff70`) |

---

## References

[1] S. Nakamoto, *Bitcoin: A Peer-to-Peer Electronic Cash System*, 2008.  
[2] P. Vasin, *BlackCoin's Proof-of-Stake Protocol v2*, 2014.  
[3] Blackcoin, *Security Analysis of Proof-of-Stake Protocol v3.0*, October 2016.  
[4] Lateminer and BlackcoinDev, *Blackcoin's Proof-of-Stake Protocol v3.1*, October 2023.  
[5] S. King and S. Nadal, *PPCoin: Peer-to-Peer Crypto-Currency with Proof-of-Stake*, 2012.  
[6] Peercoin RFC-0004 & RFC-0014, *Remove Transaction Timestamp*, 2019–2020.  
[7] Bitcoin Improvement Proposals: BIP 65, BIP 66, BIP 68, BIP 112, BIP 141, BIP 143, BIP 340, BIP 341, BIP 342.
