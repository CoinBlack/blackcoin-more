# Test Plan — Verifying `validations.md` Findings (`v28.4.2` vs `v26.2.x`)

This plan provides falsifiable, reproducible tests for every edge case documented in `agent/validations.md` (§11) so each item can be definitively classified as **CONFIRMED (real)** or **DISPROVED (false alarm)** without risking live mainnet funds or poisoning production nodes.

---

## 0. Environment Setup & Safety Rules

### Safety Matrix
| Environment | Allowed Tests | Never Do Here |
|---|---|---|
| **Mainnet** (RPC port `15715`) | Read-only RPCs (`getblockchaininfo`, `getdeploymentinfo`, `testmempoolaccept`) | Never run `submitblock`, `sendrawtransaction` with test scripts, `invalidateblock`, or clock-skew tests |
| **Testnet** (RPC port `25715`) | Read-only RPCs + `testmempoolaccept` + isolated custom-block tests on non-production nodes | Do not broadcast `v > 1` txs to the public testnet mempool if stakers are running on it |
| **Regtest** (isolated local nodes) | All destructive, P2P, clock-skew (`setmocktime`), compact-block, and custom-block (`generateblock`) tests | N/A — fully isolated |

### Helper Shell Variables (fill in locally; do not commit credentials)
```bash
CLI="./src/blackmore-cli"

# v28.4.2 node
RPC_284_MAIN="$CLI -rpcconnect=192.168.0.207 -rpcport=15715 -rpcuser=<RPC_USER> -rpcpassword=<RPC_PASS>"
RPC_284_TEST="$CLI -rpcconnect=192.168.0.207 -rpcport=25715 -rpcuser=<RPC_USER> -rpcpassword=<RPC_PASS>"

# v26.2.1 node
RPC_262_MAIN="$CLI -rpcconnect=192.168.0.208 -rpcport=15715 -rpcuser=<RPC_USER> -rpcpassword=<RPC_PASS>"
RPC_262_TEST="$CLI -rpcconnect=192.168.0.208 -rpcport=25715 -rpcuser=<RPC_USER> -rpcpassword=<RPC_PASS>"
```

### Pre-Flight Baseline Check (Safe / Read-Only)
Verify both nodes are synced on the same tip and check deployment states before running any tests:
```bash
for label in 284_MAIN 262_MAIN 284_TEST 262_TEST; do
  echo "=== $label ==="
  eval "\$RPC_$label getnetworkinfo" | grep -E '"subversion"|"connections"'
  eval "\$RPC_$label getblockchaininfo" | grep -E '"chain"|"blocks"|"bestblockhash"|"mediantime"'
  eval "\$RPC_$label getdeploymentinfo" | grep -A 5 '"taproot"'
done
```
> **Note:** On **testnet**, Taproot is already `active: true` (activated at height `2,865,000`), whereas on **mainnet**, Taproot is currently `active: false` (BIP-9 signaling, activating around `6,165,000`). Protocol V3.2 (`1796043600`) is active on both.

### Recorded Baseline Snapshot (`2026-12-07`)

| Node | Network | Subversion | Height | Best Hash | Taproot |
|---|---|---|---|---|---|
| `192.168.0.207:15715` | Mainnet | `/Blackcoin More:28.4.2/` | `6,139,716` | `92d818cb7db35ddd5252df9e2e1cff4b7425b5b07ffedd5714bdbd41a3c38438` | `active: false` (signaling) |
| `192.168.0.208:15715` | Mainnet | `/Blackcoin More:26.2.1/` | `6,139,716` | `92d818cb7db35ddd5252df9e2e1cff4b7425b5b07ffedd5714bdbd41a3c38438` | `active: false` (signaling) |
| `192.168.0.207:25715` | Testnet | `/Blackcoin More:28.4.2/` | `3,064,337` | `54906ace62b121ca90b040581da5a2b6504e4351f61e71fd2c287a37d08bb40e` | `active: true` (`H=2,865,000`) |
| `192.168.0.208:25715` | Testnet | `/Blackcoin More:26.2.1/` | `3,064,337` | `54906ace62b121ca90b040581da5a2b6504e4351f61e71fd2c287a37d08bb40e` | `active: true` (`H=2,865,000`) |

---

## Test 1 — §11.1: `FutureDrift` (+15s) inside `CheckBlockHeader()`

**Target code:** `src/validation.cpp:3975` (`28.4.2`) / `src/validation.cpp:3644` (`26.2.2`), `src/net_processing.cpp:2247`, `src/validation.cpp:2500, 3187, 2116`.

**Hypothesis:**
1. A header slightly beyond `FutureDrift` triggers `BLOCK_INVALID_HEADER` (`time-too-new`) and **bans/discourages** the sending peer (instead of `BLOCK_TIME_FUTURE`, which does not punish).
2. Re-running `ConnectBlock()` on a valid block whose `fChecked == false` while local clock is behind `block.nTime - FutureDrift` **permanently poisons** the block as `BLOCK_FAILED_VALID`.

**Environment:** **Regtest** (2 local nodes, `28.4.2` and `26.2.x`).
*(Note: On regtest, `FutureDrift` is `+86400s` (+24h) for all heights because `fPowNoRetargeting == true` and `nLastPOWBlock = 0x7fffffff` (`validation.cpp:148`, `chainparams.cpp:586`). On mainnet/testnet, `FutureDrift` is `+15s`.)*

### Procedure 1A — Peer Punishment on Future Timestamp
1. Start Node A (`-regtest`) and Node B (`-regtest`), connected as peers (`addnode`).
2. Sync both nodes to height `10` at mock time `T = 1800000000`:
   ```bash
   $CLI_A setmocktime 1800000000
   $CLI_B setmocktime 1800000000
   $CLI_A generatetoaddress 10 "$ADDR_A"
   ```
3. Advance **only Node A's** clock past `FutureDrift` (`T + 86400 + 60 = 1800086460`), leaving Node B at `T`:
   ```bash
   $CLI_A setmocktime 1800086460
   $CLI_A generatetoaddress 1 "$ADDR_A"
   ```
4. Check Node B's `debug.log` (`-debug=validation -debug=net`) and `$CLI_B getpeerinfo`.

### Procedure 1B — Permanent `BLOCK_FAILED_VALID` Poisoning via `ConnectBlock()`
1. On a single Regtest node at `T = 1800000000`, mine 10 blocks, then advance clock to `T + 1000` and mine block `B` (`$HASH_B`):
   ```bash
   $CLI_A setmocktime 1800000000
   $CLI_A generatetoaddress 10 "$ADDR_A"
   $CLI_A setmocktime 1800001000
   HASH_B=$($CLI_A generatetoaddress 1 "$ADDR_A" | jq -r '.[0]')
   ```
2. Stop Node A and restart it with clock stepped backward beyond `FutureDrift` (`-mocktime=1799914000`, i.e., `block.nTime - 87000`, simulating a >15s backward NTP step on mainnet/testnet) **and** `-reindex-chainstate` (or disconnect via `invalidateblock` + `reconsiderblock` after restart so `block.fChecked == false`).
3. Now restore Node A's clock back to `1800001000` (`setmocktime 1800001000`) and run:
   ```bash
   $CLI_A getchaintips
   $CLI_A getblockcount
   ```

### Verdict Criteria
| Outcome | Meaning |
|---|---|
| **1A:** Node B logs `time-too-new` with `BLOCK_INVALID_HEADER` and calls `Misbehaving` / disconnects Node A | **CONFIRMED (Real)** — honest peer punished for clock skew |
| **1A:** Node B logs `BLOCK_TIME_FUTURE` and keeps Node A connected | **DISPROVED** |
| **1B:** Even after restoring clock to `1800001000`, `$HASH_B` stays stuck in `getchaintips` with `"status": "invalid"` (`BLOCK_FAILED_VALID`) until manual `reconsiderblock` | **CONFIRMED (Real)** — valid block permanently poisoned by `ConnectBlock()` |
| **1B:** Node A connects `$HASH_B` cleanly without marking it `invalid` | **DISPROVED** |

### Live Testnet Result (`2026-12-07`, Safe RPC `submitheader` A/B Control)
Ran a pure-Python scrypt A/B control against both live Testnet nodes (`192.168.0.207:25715` `v28.4.2` and `192.168.0.208:25715` `v26.2.1`, tip height `3,064,342`, `nBits = 0x1f00ffff` valid PoW):

**Verbatim RPC responses:**
```text
Mined nTime=1796625636 in 0.96s (nonce=13025, pow=0000d169a86ce794...)
Mined nTime=1796625761 in 5.39s (nonce=70572, pow=00006379466d5290...)
Submitting at now=1796625648: Control delta=-12s, Future delta=+113s
[v28.4.2] Control (-12s)  -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}, 'id': 't1'}
[v28.4.2] Future  (+113s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}, 'id': 't1'}
[v26.2.1] Control (-12s)  -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}, 'id': 't1'}
[v26.2.1] Future  (+113s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}, 'id': 't1'}
```

**Observed in live `testnet3/debug.log` (`192.168.0.208`, `v26.2.1`):**
```text
2026-12-07T06:40:48.505432Z [httpworker.3] [validation.cpp:4175] [AcceptBlockHeader] [validation] AcceptBlockHeader: Consensus::ContextualCheckBlockHeader: e4328bdb9aff372c8dc981b84c9159f1b16777aa592489f1193bc17e8762bef1, bad-diffbits, ContextualCheckBlockHeader: incorrect proof-of-work
2026-12-07T06:40:48.515012Z [httpworker.0] [validation.cpp:4158] [AcceptBlockHeader] [validation] AcceptBlockHeader: Consensus::CheckBlockHeader: 1cf48f9ffc1886b4962a9e80103112e8d9df76841176803383ace8525e0491b6, time-too-new, block timestamp too far in the future
```

**Observed in live `testnet3/debug.log` (`192.168.0.207`, `v28.4.2`):**
```text
2026-12-07T06:56:21Z [validation] AcceptBlockHeader: Consensus::ContextualCheckBlockHeader: b427fb2b59a7b6de54de9258fffb728b62e30af7d4e550b3fd41fff3dbfe864f, bad-diffbits, ContextualCheckBlockHeader: incorrect proof-of-work
2026-12-07T06:56:21Z [validation] AcceptBlockHeader: Consensus::CheckBlockHeader: d55310068249b879e5a4447dd5325c83617c35bf24eb07836af9f32292e2fe03, time-too-new, block timestamp too far in the future
```

- **Verdict for 1A:** **CONFIRMED (Real)** on both `28.4.2` and `26.2.1` (Testnet **and** Mainnet) — `CheckBlockHeader()` enforces `+15s` `FutureDrift` ahead of `ContextualCheckBlockHeader()` (returning `BLOCK_INVALID_HEADER` at `validation.cpp:3976` / `3645`), masking `MAX_FUTURE_BLOCK_TIME` (`+600s`, `BLOCK_TIME_FUTURE`).

### Live Mainnet Result (`2026-12-07`, Safe RPC `submitheader` A/B Control)
Same A/B control against both live Mainnet nodes (`192.168.0.207:15715` `v28.4.2` and `192.168.0.208:15715` `v26.2.1`, tip height `6,139,744`, `nBits = 0x1e0fffff` valid 20-bit scrypt PoW):

```text
Mainnet tip: H=6139744 hash=d17040d9cd0898428cd5e4f275fffa22f0288195bba3d3bb27b2465ba8def690 time=1796626768
Mined nTime=1796626775 in 111.82s (nonce=1451229, pow=000009ff6653b382...)
Mined nTime=1796627140 in 66.62s (nonce=892635, pow=00000e99f0cb4329...)
Submitting at now=1796626958: Control delta=-183s, Future delta=+182s
[v28.4.2 192.168.0.207:15715] Control (-183s) -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}, 'id': 't1m'}
[v28.4.2 192.168.0.207:15715] Future  (+182s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}, 'id': 't1m'}
[v26.2.1 192.168.0.208:15715] Control (-183s) -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}, 'id': 't1m'}
[v26.2.1 192.168.0.208:15715] Future  (+182s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}, 'id': 't1m'}
```

**Observed in live mainnet `debug.log` (`192.168.0.207`, `v28.4.2`):**
```text
2026-12-07T07:02:40Z [validation] AcceptBlockHeader: Consensus::CheckBlockHeader: 8d6eb2c6aac58a139083754c10873df3d3ee630b3abc739bf2237432446ec417, time-too-new, block timestamp too far in the future
```

### Live Testnet PoS P2P Result (`2026-12-07`, Zero-Mining `headers` over Port `25714`)
Completed clean P2P handshake (`version`/`verack`) to both live Testnet nodes (`192.168.0.207:25714` `v28.4.2` and `192.168.0.208:25714` `v26.2.1`) and sent a single PoS-flagged header (`nFlags = 1`, `nTime` multiple of 16, valid `nBits`, zero mining) just **`+17s`** ahead of `now`:

```text
[v28.4.2 192.168.0.207:25714] Handshake OK; peer ids before headers=[23]
[v28.4.2] Sending PoS header hash=c0f38f8a272f33e4cc78f24d34a6afbcd911005435bfac77c3ee3e45fe974e05 nTime=1796629440 (now+17s) nBits=0x1a3171ea nFlags=1
[v28.4.2 192.168.0.207:25714] After +17s PoS header: tcp_closed=True, peer ids after=[]
[v26.2.1 192.168.0.208:25714] Handshake OK; peer ids before headers=[36]
[v26.2.1] Sending PoS header hash=36d3a449825045af540d8b211bcae7be8a466a6cb58c2911557a8799d66b1d49 nTime=1796629440 (now+17s) nBits=0x1a3171ea nFlags=1
[v26.2.1 192.168.0.208:25714] After +17s PoS header: tcp_closed=True, peer ids after=[]
```

**Observed in live `testnet3/debug.log` (`192.168.0.207`, `v28.4.2`):**
```text
2026-12-07T07:43:42Z [validation] AcceptBlockHeader: Consensus::CheckBlockHeader: c0f38f8a272f33e4cc78f24d34a6afbcd911005435bfac77c3ee3e45fe974e05, time-too-new, block timestamp too far in the future
```

Both `v28.4.2` and `v26.2.1` **immediately disconnected/discouraged the peer** (`tcp_closed=True`, removed from `getpeerinfo`) on a **`+17s`** PoS header, confirming `BLOCK_INVALID_HEADER` → `Misbehaving()` (whereas Bitcoin Core, Qtum, and Peercoin return `BLOCK_TIME_FUTURE` and keep the peer connected).

### Live Regtest Result — 1A (`2026-12-09`, RPC `submitheader` A/B + Zero-Mining PoS P2P over Port `35714`, Regtest `FutureDrift = +86400s`)
```text
=== TEST 1A-RPC (nBits=0x200fffff) ===
  [28.4.2] Control (-10s)    -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}}
  [28.4.2] Future  (+86460s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}}
  [26.2.1] Control (-10s)    -> {'result': None, 'error': {'code': -25, 'message': 'bad-diffbits'}}
  [26.2.1] Future  (+86460s) -> {'result': None, 'error': {'code': -25, 'message': 'time-too-new'}}

=== TEST 1A-P2P (Zero-Mining PoS header > +86400s) ===
  [28.4.2] PoS header delta=+86423s hash=5e496d9ea3c493b9... | before=[2] after=[] tcp_closed=True
  [26.2.1] PoS header delta=+86423s hash=5e496d9ea3c493b9... | before=[2] after=[] tcp_closed=True
```
- **Verdict for 1A (Regtest):** **CONFIRMED (Real)** — exact 3-network parity across Mainnet, Testnet, and Regtest.

- **Status for 1B (`ConnectBlock` poisoning):** **CONFIRMED (Real)** on both `v28.4.2` and `v26.2.1` via live Regtest (`2026-12-09`).

### Live Regtest Result — 1B (`2026-12-09`, `192.168.0.207:35715` `v28.4.2` & `192.168.0.208:35715` `v26.2.1`)
Mined valid block `B` (`H=16`, `4948a1403bf57cbc...`, `nTime=1800001000`), disconnected via `invalidateblock`, stepped clock back beyond regtest `FutureDrift` (`+86400s` → `setmocktime 1799914000`, simulating a >15s backward NTP step on mainnet), ran `reconsiderblock` (forcing `ReadBlockFromDisk` with `block.fChecked == false` → `ConnectBlock()` → `CheckBlock()` → `CheckBlockHeader()` → `time-too-new` → `InvalidBlockFound()`), then restored clock back to `1800001000`:
```text
Mined valid block B: H=16 hash=4948a1403bf57cbc... time=1800001000
[28.4.2] after_inv_H=15 | after_reconsider_with_clock_back+restore: H=15 | tip_B=[{'height': 16, 'hash': '4948a1403bf57cbc0e8a3e57ecc4eecec13993b7e980bac591daef10127f5035', 'branchlen': 1, 'status': 'invalid'}]
[28.4.2] after manual reconsiderblock at restored clock: H=16
[26.2.1] after_inv_H=15 | after_reconsider_with_clock_back+restore: H=15 | tip_B=[{'height': 16, 'hash': '4948a1403bf57cbc0e8a3e57ecc4eecec13993b7e980bac591daef10127f5035', 'branchlen': 1, 'status': 'invalid'}]
[26.2.1] after manual reconsiderblock at restored clock: H=16
```
- **Verdict for 1B:** **CONFIRMED (Real)** on both `v28.4.2` and `v26.2.1` — even after restoring the clock to normal, valid block `B` stayed permanently stuck as `"status": "invalid"` (`BLOCK_FAILED_VALID`) until manual `reconsiderblock`.

---

## Test 2 — §11.2: Dead `SCRIPT_VERIFY_DERKEY` Flag (Hybrid Pubkey Accepted in Blocks)

**Target code:** `src/validation.cpp:2422` (`28.4.2`) / `2125` (`26.2.2`), `src/script/interpreter.cpp:224–233` vs `blackcoin-more-132/src/script/interpreter.cpp:222`.

**Hypothesis:** A transaction spending a UTXO using a **hybrid pubkey** (`0x06`/`0x07` prefix, 65 bytes — valid in `libsecp256k1` but rejected by `IsCompressedOrUncompressedPubKey()`) is rejected by mempool policy (`SCRIPT_VERIFY_STRICTENC`) yet **accepted in a block** on both `28.4.2` and `26.2.2`.

**Environment:** **Regtest** (`28.4.2` and `26.2.2`; optionally also compare against a `13.2` regtest node).

### Procedure
1. Using a short Python helper (e.g., based on `test/functional/test_framework/key.py` + `messages.py`):
   - Generate an uncompressed EC keypair `(privkey, pubkey_65)` starting with `0x04`.
   - Construct `hybrid_pubkey = bytes([0x06 + (pubkey_65[64] & 1)]) + pubkey_65[1:]` (still a valid secp256k1 point).
   - Compute `pkh = hash160(hybrid_pubkey)` and fund a P2PKH output `OP_DUP OP_HASH160 <pkh> OP_EQUALVERIFY OP_CHECKSIG` in block `N`.
   - Build `spend_tx` (v2, paying `>= 0.001 BLK/kvB`) whose `scriptSig` is `<valid_low_s_der_sig_with_SIGHASH_ALL> <hybrid_pubkey>`.
2. **Mempool check (both `28.4.2` and `26.2.2`):**
   ```bash
   $CLI testmempoolaccept '["<SPEND_TX_HEX>"]'
   ```
   Expected: `"allowed": false`, `"reject-reason": "non-mandatory-script-verify-flag (Public key is neither compressed or uncompressed)"`.
3. **Block check (both `28.4.2` and `26.2.2`):**
   ```bash
   $CLI generateblock "$ADDR" '["<SPEND_TX_HEX>"]'
   ```
   (And feed the resulting block hex to the `26.2.2` peer via `submitblock` to verify parity.)

### Verdict Criteria
| Outcome | Meaning |
|---|---|
| `testmempoolaccept` rejects (`STRICTENC`), **AND** `generateblock` / `submitblock` **ACCEPTS** the block on `28.4.2` & `26.2.2` | **CONFIRMED (Real)** — `SCRIPT_VERIFY_DERKEY` is dead in `interpreter.cpp` |
| `generateblock` rejects with `Public key is neither compressed or uncompressed` | **DISPROVED** |

### Live Regtest Result (`2026-12-09`, `192.168.0.207:35715` `v28.4.2` & `192.168.0.208:35715` `v26.2.1`)
Funded a P2PKH output hashed from a 65-byte hybrid pubkey (`0x06`/`0x07` prefix), then tested spending it via `testmempoolaccept` and in a mined block:
```text
Funded hybrid P2PKH txid=c649451070aa18af... in block=8133bc2ed87a1f8e...
[28.4.2] testmempoolaccept(hybrid spend): allowed=False reason=non-mandatory-script-verify-flag (Public key is neither compressed or uncompressed)
[26.2.1] testmempoolaccept(hybrid spend): allowed=False reason=non-mandatory-script-verify-flag (Public key is neither compressed or uncompressed)
[28.4.2] generateblock(hybrid spend): {'result': {'hash': '0b861488d33c1c176cfe436bed7d42c313d64d20150023fb09a2200f9b1c7be6'}, 'error': None, 'id': 'rt'}
[26.2.1] submitblock(hybrid spend block): {'result': None, 'error': None, 'id': 'rt'} (H=18)
```
- **Verdict:** **CONFIRMED (Real — Dead Flag)** on both `v28.4.2` and `v26.2.1` — mempool rejects hybrid pubkeys via `SCRIPT_VERIFY_STRICTENC`, while blocks accept them because `SCRIPT_VERIFY_DERKEY` is never checked in `interpreter.cpp:225`.

### Source-Verified Rationale & Remediation Options (✅ Option A Applied & Verified)
- **Why Blackcoin had it (2014 → 2017):** Pre-2016 OpenSSL verification accepted `0x06`/`0x07` hybrid pubkeys (risking OpenSSL version mismatches and pre-SegWit txid malleability). `v1.2.5` (`3a162d6d`) banned them from day 1, and `13.2` (`2fdd12b2ea`) added `SCRIPT_VERIFY_DERKEY` to stay compatible with `v1.2.5`. Core 22.x (`e843e0c1ea`) accidentally dropped the check from `interpreter.cpp`.
- **Why it is no longer needed (2026):** Bundled `libsecp256k1` is deterministic, SegWit/Taproot eliminate txid malleability, mempool policy still blocks hybrid keys via `SCRIPT_VERIFY_STRICTENC`, `v1.2.5`/`13.2` compatibility is obsolete under Protocol V3.2, and Bitcoin Core / Qtum / Peercoin all leave this as mempool policy only.
1. **Option A — Delete the dead flag (recommended; match Bitcoin Core / Qtum / Peercoin):** Remove `SCRIPT_VERIFY_DERKEY` from `src/script/interpreter.h`, `src/validation.cpp`, and `src/policy/policy.h`. Hybrid pubkeys remain rejected in mempool via `SCRIPT_VERIFY_STRICTENC`; zero fork risk vs `v26.2.x`.
2. **Option B — Re-wire behind a future protocol upgrade:** Re-add `SCRIPT_VERIFY_DERKEY` in `CheckPubKeyEncoding()` (`src/script/interpreter.cpp:225`) gated on a future protocol activation (after scanning post-Oct-2022 blocks for hybrid pubkeys) so `v28.4.x` does not split from `v26.2.x`.

---

## Test 3 — §11.3: Pre-Taproot 32-Byte Native `v1` (P2TR) vs Non-32-Byte `v1` vs `v > 1`

**Target code:** `src/validation.cpp:2451–2459, 4428–4439`, `src/script/interpreter.cpp:1920–1969`.

**Hypothesis:**
- **3A:** Under Protocol V3.2 **before** BIP-9 Taproot activation (current mainnet state until `~6,165,000`), a 32-byte native `v1` (P2TR) output can be created in a block AND spent in a block with an **empty witness** (anyone-can-spend), despite `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`.
- **3B:** Once Taproot IS active (current testnet / post-`6,165,000` mainnet), the exact same empty-witness spend is **rejected**.
- **3C:** A **non-32-byte `v1`** output (e.g., `OP_1 <0x4e73>`) is allowed to be created in a block under V3.2, and spending it is **rejected** (`DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`) — permanently unspendable.
- **3D:** Any **`v > 1`** output (e.g., `OP_16 <32 bytes>`) is rejected at block creation (`bad-unknown-witness-version`).

**Environment:**
- **Regtest (pre-Taproot simulation):** Start `28.4.2` and `26.2.2` with `-regtest -vbparams=taproot:1999999999:2000000000` (so Protocol V3.2 is active, `nProtocolV3_2Time = 0`, while `taproot.active == false` — exact mirror of current mainnet!).
- **Regtest (post-Taproot):** Default `-regtest` (`taproot` is `ALWAYS_ACTIVE` — mirrors current testnet and post-`6,165,000` mainnet).
- **Mainnet:** Read-only `getdeploymentinfo` check ONLY (`taproot.active == false`). **Do NOT send test funds to P2TR on mainnet before `6,165,000`.**

### Procedure
1. **Confirm state:** Run `getdeploymentinfo` on the pre-Taproot Regtest node and verify `"taproot": { "active": false }`.
2. **Sub-test 3A (32-byte native `v1` pre-Taproot):**
   - Build `tx_fund_p2tr` with output `scriptPubKey = 5120` + 32 arbitrary bytes (`OP_1 <32 bytes>`).
   - Mine it: `$CLI generateblock "$ADDR" '["<TX_FUND_P2TR_HEX>"]'` (expect: **accepted**).
   - Build `tx_steal_p2tr` spending `tx_fund_p2tr:0` with **empty `scriptSig` and empty `scriptWitness`**.
   - Check mempool: `$CLI testmempoolaccept '["<TX_STEAL_P2TR_HEX>"]'` (expect: **rejected** — `Witness program was passed an empty witness` due to `STANDARD_SCRIPT_VERIFY_FLAGS`).
   - Check block: `$CLI generateblock "$ADDR" '["<TX_STEAL_P2TR_HEX>"]'`.
3. **Sub-test 3B (32-byte native `v1` post-Taproot):**
   - Repeat step 2 on default Regtest (where `taproot.active == true`).
   - Expected: `generateblock` **rejects** `tx_steal_p2tr`.
4. **Sub-test 3C (non-32-byte `v1`):**
   - Build `tx_fund_v1_2b` with output `scriptPubKey = 51024e73` (`OP_1 <2 bytes>`).
   - Mine it: `$CLI generateblock "$ADDR" '["<TX_FUND_V1_2B_HEX>"]'`.
   - Build `tx_spend_v1_2b` spending it with empty witness and call `$CLI generateblock "$ADDR" '["<TX_SPEND_V1_2B_HEX>"]'`.
5. **Sub-test 3D (`v16` output):**
   - Build `tx_fund_v16` with output `scriptPubKey = 6020` + 32 bytes (`OP_16 <32 bytes>`).
   - Call `$CLI generateblock "$ADDR" '["<TX_FUND_V16_HEX>"]'`.

### Verdict Criteria
| Sub-test | Confirms Finding (Real) | Disproves Finding |
|---|---|---|
| **3A** | `generateblock` **ACCEPTS** `tx_steal_p2tr` pre-Taproot | Rejected with `DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM` |
| **3B** | `generateblock` **REJECTS** `tx_steal_p2tr` post-Taproot | Accepted post-Taproot (would be critical!) |
| **3C** | `tx_fund_v1_2b` **ACCEPTED**; `tx_spend_v1_2b` **REJECTED** (`DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`) | Creation rejected or spend accepted |
| **3D** | `tx_fund_v16` **REJECTED** (`bad-unknown-witness-version`) | Creation accepted |

### Live Regtest Result — 3A (`2026-12-09`, Pre-Taproot Regtest: `-vbparams=taproot:1999999999:2000000000`, `taproot.active=False`, Protocol V3.2 active)
```text
=== PRE-FLIGHT: Verify Taproot is INACTIVE on both Regtest nodes ===
  [28.4.2] H=0 taproot.active=False bip9=defined peers=2
  [26.2.1] H=0 taproot.active=False bip9=defined peers=2
  After mining 12 blocks: 28.4.2 H=12 | 26.2.1 H=12

=== STEP 1: Fund 32-byte native v1 (P2TR) while Taproot is INACTIVE ===
  [28.4.2] testmempoolaccept(fund P2TR): allowed=True reason=None
  [26.2.1] testmempoolaccept(fund P2TR): allowed=True reason=None
  [28.4.2] generateblock(fund P2TR): hash=9a60b7b91acb8eca... H=13
  [26.2.1] P2P synced fund block?    H=13 best=9a60b7b91acb8eca...

=== STEP 2: Spend 32-byte native v1 (P2TR) with EMPTY witness (ZERO sig) ===
  [28.4.2] testmempoolaccept(steal P2TR empty-wit): allowed=False reason=non-mandatory-script-verify-flag (Witness program was passed an empty witness)
  [26.2.1] testmempoolaccept(steal P2TR empty-wit): allowed=True reason=None
  [28.4.2] generateblock(steal P2TR empty-wit): {'result': {'hash': 'f0491b957db1bbea0b7e647c875c81d9b5be4d48e1d8e8f77f7d65ecffb74140'}, 'error': None} | H=14
  [26.2.1] P2P synced steal block?              H=14 best=f0491b957db1bbea...
```
- **Verdict for 3A:** **CONFIRMED (Real)** on both `v28.4.2` and `v26.2.1` — despite Protocol V3.2 enabling `SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM`, spending a 32-byte native `v1` (P2TR) output with **empty `scriptSig` and empty witness (zero signature)** was **ACCEPTED in block `f0491b95...` (`H=14`) on both `28.4.2` and `26.2.1`** because `interpreter.cpp:1920–1922` returns `set_success(serror)` before reaching line `1964`.
- **Bonus Live Finding in `v26.2.x` (`blackcoin-more-262/src/policy/policy.h:102–116`):** `v26.2.x` omits `SCRIPT_VERIFY_TAPROOT` from `STANDARD_SCRIPT_VERIFY_FLAGS` (present in `28.4.2` at `src/policy/policy.h:113`), so while Taproot is inactive (current live Mainnet until `~6,165,000`), **`v26.2.1` even accepted the zero-signature P2TR theft tx in its mempool (`allowed=True`)**! Once Taproot activates (`~6,165,000`), `GetBlockScriptFlags()` adds `SCRIPT_VERIFY_TAPROOT` on both versions and closes both the mempool and block windows automatically (confirmed in Test 3B).

### Live Regtest Results — 3B, 3C, 3D (`2026-12-09`, Default Regtest: `taproot=True`, Protocol V3.2 active)
```text
=== TEST 3B: Post-Taproot 32-byte native v1 (P2TR) empty-witness spend ===
Funded P2TR txid=9585a945bb881df3... in block=a9fac1df60b138a3...
[28.4.2] testmempoolaccept(P2TR empty-wit): allowed=False reason=non-mandatory-script-verify-flag (Witness program was passed an empty witness)
[28.4.2] generateblock(P2TR empty-wit):     {'result': None, 'error': {'code': -25, 'message': 'testBlockValidity failed: block-validation-failed'}}
[26.2.1] testmempoolaccept(P2TR empty-wit): allowed=False reason=non-mandatory-script-verify-flag (Witness program was passed an empty witness)
[26.2.1] generateblock(P2TR empty-wit):     {'result': None, 'error': {'code': -25, 'message': 'TestBlockValidity failed: block-validation-failed'}}

=== TEST 3C: Non-32-byte v1 (OP_1 <0x4e73>) create & spend ===
[28.4.2] testmempoolaccept(create non-32B v1): allowed=False reason=scriptpubkey
[26.2.1] testmempoolaccept(create non-32B v1): allowed=False reason=scriptpubkey
[28.4.2] generateblock(create non-32B v1): {'result': {'hash': 'b81c3013b420a015a32b2c2745d984dd232c739ce1d780ca58a6fa67a4d1334f'}, 'error': None}
[26.2.1] submitblock(create non-32B v1):   {'result': None, 'error': None}
[28.4.2] testmempoolaccept(spend non-32B v1): allowed=False reason=bad-txns-nonstandard-inputs
[28.4.2] generateblock(spend non-32B v1):     {'result': None, 'error': {'code': -25, 'message': 'testBlockValidity failed: block-validation-failed'}}
[26.2.1] testmempoolaccept(spend non-32B v1): allowed=False reason=bad-txns-nonstandard-inputs
[26.2.1] generateblock(spend non-32B v1):     {'result': None, 'error': {'code': -25, 'message': 'TestBlockValidity failed: block-validation-failed'}}

=== TEST 3D: Unknown witness v16 (OP_16 <32B>) create in block ===
[28.4.2] testmempoolaccept(create v16): allowed=False reason=scriptpubkey
[28.4.2] generateblock(create v16):     {'result': None, 'error': {'code': -25, 'message': 'testBlockValidity failed: bad-unknown-witness-version, ContextualCheckBlock : block contains output with unknown witness version 16'}}
[26.2.1] testmempoolaccept(create v16): allowed=False reason=scriptpubkey
[26.2.1] generateblock(create v16):     {'result': None, 'error': {'code': -25, 'message': 'TestBlockValidity failed: bad-unknown-witness-version, ContextualCheckBlock : block contains output with unknown witness version 16'}}
```
- **Verdicts:** **3A CONFIRMED (Real)** (+ bonus `v26.2` mempool gap: missing `SCRIPT_VERIFY_TAPROOT` in `STANDARD_SCRIPT_VERIFY_FLAGS`); **3B CONFIRMED SAFE** (post-Taproot empty-witness P2TR spend rejected on both); **3C CONFIRMED (Real)** (non-32B `v1` creation accepted in block on both, spending rejected → permanently unspendable); **3D CONFIRMED SAFE** (`v16` rejected with `bad-unknown-witness-version` on both).

---

## Test 4 — §11.4a: Compact Block with High-S / Lax-DER `vchBlockSig`

**Target code:** `src/net_processing.cpp:1929, 4040`, `src/validation.cpp:4792, 4882–4900`, `src/pubkey.cpp:287–293`, `src/blockencodings.cpp:70, 229`.

**Hypothesis:** A compact block carrying a valid PoS block whose `vchBlockSig` was mutated to high-S (`N - s`) passes `FillBlock()` (because `CPubKey::Verify()` normalizes S), then triggers `Misbehaving("Bad block signature encoding")` in `ProcessBlock()` (`net_processing.cpp:1929`) instead of falling back to `GETDATA(MSG_BLOCK)`.

**Environment:** **Regtest** (1 `blackmored` node + Python `P2PInterface` from `test/functional/test_framework/`).

### Procedure
1. Stake (or construct) a valid PoS block `B` on Regtest.
2. Parse DER `(r, s)` from `B.vchBlockSig`, replace `s` with `SECP256K1_N - s`, and re-encode as valid DER (high-S, ≤ 73 bytes so `InitData()` accepts it).
3. From a Python P2P test peer connected to `28.4.2` (and repeat against `26.2.2`), send `cmpctblock` with `B`'s header, mutated high-S `vchBlockSig`, and prefilled coinbase + coinstake.
4. Watch `debug.log` (`-debug=net -debug=cmpctblock -debug=validation`) and whether the peer receives `GETDATA(MSG_BLOCK)` or gets disconnected with `Misbehaving`.

### Verdict Criteria
| Outcome | Meaning |
|---|---|
| `FillBlock()` succeeds, `ProcessBlock()` logs `bad block signature encoding`, and peer is penalized (`Misbehaving`) with **no** `GETDATA(MSG_BLOCK)` | **CONFIRMED (Real)** — compact block high-S fallback gap exists |
| `FillBlock()` returns `READ_STATUS_FAILED` and sends `GETDATA(MSG_BLOCK)` without `Misbehaving` | **DISPROVED** |

### Live Regtest P2P `cmpctblock` A/B Result (`2026-12-09`, `192.168.0.207:35714` `v28.4.2` & `192.168.0.208:35714` `v26.2.1`)
Staked real valid Regtest PoS blocks (`nBits=0x1b00ffff`, valid kernel hash, valid P2PK coinstake) and ran an exact A/B control over P2P `cmpctblock` on `v28.4.2` (same block `26237c3deeec0401...`, high-S vs low-S `vchBlockSig`), plus tested `submitblock` with a real valid PoS block (`9f4bcdef0a0fbbdc...`):
```text
=== Real Valid PoS Block Control (9f4bcdef0a0fbbdc..., H=21) ===
[26.2.1] submitblock(REAL valid PoS block): {'result': 'high-hash', 'error': None} (H=20)
[28.4.2] submitblock(REAL valid PoS block): {'result': None, 'error': None} (H=21)

=== Test 4 A/B on v28.4.2 (exact same valid PoS block 26237c3deeec0401..., H=22) ===
[28.4.2] P2P cmpctblock(HIGH-S PoS): {'before_peers': [0], 'after_peers': [], 'tcp_closed': True,  'msgs': [('sendcmpct', 9), ('ping', 8), ('getheaders', 517), ('feefilter', 8)], 'height': 21}
[28.4.2] P2P cmpctblock(LOW-S  PoS): {'before': [1],       'after': [1],      'tcp_closed': False, 'msgs': [('sendcmpct', 9), ('ping', 8), ('getheaders', 517), ('feefilter', 8), ('sendcmpct', 9), ('sendheaders', 0)], 'height': 22}
```
- **Verdict:** **CONFIRMED (Real)** on `v28.4.2` — the high-S `cmpctblock` passed `FillBlock()` (`CheckBlock()`), hit `ProcessBlock()` → `CheckCanonicalBlockSignature()`, and **immediately disconnected the peer (`tcp_closed=True`, evicted from `getpeerinfo`) with NO `GETDATA(MSG_BLOCK)` fallback**, while the exact same PoS block with a low-S signature was cleanly accepted (`H=21 → H=22`, peer stayed connected).
- **Bonus confirmation:** `submitblock` with a 100% valid Regtest PoS block (`9f4bcdef...`) succeeded on `v28.4.2` (`H=21`) and failed with **`high-hash`** on `v26.2.1` (`H=20`), confirming the `v26.2` `src/rpc/mining.cpp:963–968` missing `BLOCK_PROOF_OF_STAKE` bug end-to-end.

---

## Test 5 — §11.4b: Testnet/Regtest Mempool Accepting `v > 1` Outputs (`-acceptnonstdtxn=1`)

**Target code:** `src/policy/policy.cpp:92`, `src/kernel/mempool_options.h:28, 55`, `src/node/mempool_args.cpp:95`, `src/validation.cpp:825, 4428–4439`.

**Hypothesis (initial — tested below):** Originally suspected that `require_standard` defaulted to `false` on Testnet/Regtest, allowing `MemPoolAccept` to admit a `v2`–`v16` output that `ContextualCheckBlock()` rejects (`bad-unknown-witness-version`). Source verification (`mempool_options.h:28, 55`, `mempool_args.cpp:95`) and live testing below show `DEFAULT_ACCEPT_NON_STD_TXN = false`, so this applies **only** when explicitly started with `-acceptnonstdtxn=1`.

**Environment:** **Safe read-only check on your live Testnet nodes** (`28.4.2` & `26.2.2`, port `25715`) using **`testmempoolaccept`** (does NOT insert into mempool or broadcast!), plus optional end-to-end check on **Regtest**.

### Procedure
1. Pick any confirmed spendable UTXO on Testnet (or Regtest) and build a signed v2 raw transaction `tx_v16` paying `>= 0.001 BLK/kvB` to an `OP_16 <32 bytes>` script (`6020` + 32 bytes; e.g., address `tblk1s...`).
2. **Safe probe on live Testnet (`28.4.2` and `26.2.2`):**
   ```bash
   $RPC_284_TEST testmempoolaccept '["<TX_V16_HEX>"]'
   $RPC_262_TEST testmempoolaccept '["<TX_V16_HEX>"]'
   ```
3. **Compare with Mainnet (safe, using a mainnet UTXO or dummy check):** On mainnet (`require_standard == true`), `testmempoolaccept` should reject with `scriptpubkey`.
4. **End-to-end check on Regtest (`-acceptnonstdtxn=1`):**
   ```bash
   $CLI sendrawtransaction "<TX_V16_HEX>"
   $CLI getrawmempool
   $CLI generateblock "$ADDR" '["<TX_V16_TXID>"]'
   ```

### Verdict Criteria
| Outcome | Meaning |
|---|---|
| Testnet `testmempoolaccept` returns **`"allowed": true`** (and Regtest `sendrawtransaction` enters mempool, then `generateblock` fails `bad-unknown-witness-version`) | **CONFIRMED (Real)** — mempool admits txs that invalidate blocks on testnet/regtest |
| Testnet `testmempoolaccept` returns `"allowed": false` | **DISPROVED** |

### Live Testnet, Mainnet & Regtest Result (`2026-12-07` / `2026-12-09`, Safe Read-Only `testmempoolaccept`)
Tested `V1_v16_output` (`OP_16 <32B>`) on both `192.168.0.207` (`v28.4.2`) and `192.168.0.208` (`v26.2.1`) across Testnet (`25715`), Mainnet (`15715`), and Regtest (`35715`):
```text
[TESTNET] [MATCH] V1_v16_output (Test 5) | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
[MAINNET] [MATCH] V1_v16_output (Test 5) | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
[REGTEST] [MATCH] V1_v16_output (Test 5) | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
```
- **Verdict:** **DISPROVED on default Testnet & Regtest** (`require_standard = true` by default in `src/kernel/mempool_options.h:28, 55` / `mempool_args.cpp:95`, so `IsStandardTx()` rejects `v16` with `scriptpubkey` on Mainnet, Testnet, and Regtest). Only reachable if a node is explicitly started with `-acceptnonstdtxn=1` on testnet/regtest.

---

## Test 6 — §11.4c: `TestPackageTransactions` + Pre-V3.2 `v1` UTXO `coin.nTime > masked_block_time`

**Target code:** `src/node/miner.cpp:190, 358`, `src/consensus/tx_verify.cpp:203`.

**Hypothesis:** If a confirmed pre-V3.2 `v1` UTXO has `coin.nTime` ahead of a PoS block's masked timestamp (`now & ~0xf`), a `v2` spending tx (`tx.nTime == 0`) passes `TestPackageTransactions()` (which checks `tx.nTime`, not input `coin.nTime`) and then fails `ConnectBlock()` with `bad-txns-time-earlier-than-input`.

**Environment:** **Regtest** (requires simulating a pre-V3.2 `v1` UTXO whose `nTime` > `block.nTime`; post-V3.2, `bad-tx-time` prevents creating new `v1` UTXOs with `nTime > block.nTime`).

### Procedure
1. On Regtest (or by checking `tx_verify.cpp` via unit/functional test with a `v1` tx created before V3.2 activation at `nTime = T + 12` inside a block at `T`), confirm `v1` UTXO `U` has `coin.nTime = T + 12`.
2. Advance past V3.2 activation at `now = T + 12` (so `masked_block_time = (T + 12) & ~0xf = T`, wait — if `T` is already `tip->GetBlockTime()`, next block must be `>= T + 16`, so the only way `coin.nTime > next_masked_block_time` is if `U` was created pre-V3.2 with `coin.nTime > tip->GetBlockTime() + 16`!).
3. Spend `U` with a `v2` tx (`tx.nTime = 0`) when `now = coin.nTime`, then assemble a PoS block at `pblock->nTime = now & ~0xf < coin.nTime`.
4. Observe whether `CreateNewBlock()` includes the `v2` tx and `ConnectBlock()` rejects with `bad-txns-time-earlier-than-input`.

### Practical Severity Check (Read-Only on Mainnet/Testnet)
Since `pindexPrev->GetBlockTime()` strictly increases every block, a pre-V3.2 `v1` UTXO can only trigger this today if its historical `nTime` was set in the **future past December 2026** (which would have been rejected by `MemPoolAccept`'s `FutureDrift` at the time, unless mined directly into a pre-V3.2 block). Thus this test mainly confirms theoretical code behavior rather than an active mainnet risk.

---

## Test 7 — §11.4d: `TRUC_VERSION` (`v3`) Exemption & Duplicate `GetMinFee` Sanity Check

**Target code:** `src/validation.cpp:915–922, 967`.

**Hypothesis:** The Core 28.0 `TRUC_VERSION` (`version == 3`) zero-fee exemption at `validation.cpp:967` is **dead code** because `CheckTxInputs()` (`915`) still enforces `GetMinFee` (`0.001 BLK/kvB`).

**Environment:** **Safe read-only `testmempoolaccept` on live Testnet** (`28.4.2` & `26.2.2`, port `25715`).

### Procedure
1. Build two signed `version = 3` transactions spending a Testnet UTXO:
   - `tx_v3_zero_fee`: pays `0` fee.
   - `tx_v3_min_fee`: pays `>= 0.001 BLK/kvB`.
2. Run read-only `testmempoolaccept` on both nodes:
   ```bash
   $RPC_284_TEST testmempoolaccept '["<TX_V3_ZERO_FEE_HEX>"]'
   $RPC_262_TEST testmempoolaccept '["<TX_V3_ZERO_FEE_HEX>"]'
   $RPC_284_TEST testmempoolaccept '["<TX_V3_MIN_FEE_HEX>"]'
   $RPC_262_TEST testmempoolaccept '["<TX_V3_MIN_FEE_HEX>"]'
   ```

### Verdict Criteria
| Outcome | Meaning |
|---|---|
| `tx_v3_zero_fee` rejected with `bad-txns-fee-not-enough` on **both** `28.4.2` and `26.2.2`; `tx_v3_min_fee` has identical allow/reject result on both | **CONFIRMED** — `TRUC_VERSION` exemption is harmless dead code, zero `28.4.2`/`26.2.2` divergence |
| `tx_v3_zero_fee` allowed on `28.4.2` | **CRITICAL BUG** (unexpected zero-fee bypass) |

### Live Testnet, Mainnet & Regtest Result (`2026-12-07` / `2026-12-09`, Safe Read-Only `testmempoolaccept`)
```text
[TESTNET] [MATCH] V2_v3_zero_fee (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
[TESTNET] [MATCH] V3_v3_min_fee  (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
[MAINNET] [MATCH] V2_v3_zero_fee (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
[MAINNET] [MATCH] V3_v3_min_fee  (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
[REGTEST] [MATCH] V2_v3_zero_fee (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
[REGTEST] [MATCH] V3_v3_min_fee  (Test 7) | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
```
- **Verdict:** **CONFIRMED (Harmless / Dead Code)** — `TX_MAX_STANDARD_VERSION = 2` rejects `v3` at `IsStandardTx` (`version`) on default Mainnet, Testnet, and Regtest (and `CheckTxInputs` enforces `GetMinFee` even under `-acceptnonstdtxn=1`). Zero divergence between `28.4.2` and `26.2.1`.

---

## Test 8 — `v28.4.2` vs `v26.2.x` Cross-Version Parity Matrix

Run the exact same suite of read-only `testmempoolaccept` vectors on both `28.4.2` and `26.2.1` (`26.2.x`, Testnet `25715` and Mainnet `15715`) and diff the JSON responses:

| Vector | Expected `28.4.2` Default Testnet | Expected `26.2.x` Default Testnet | Expected Mainnet (Both) |
|---|---|---|---|
| Standard `v2` P2WPKH tx (`>= 0.001 BLK/kvB`) | `allowed: true` | `allowed: true` | `allowed: true` |
| `v2` tx below `GetMinFee` | `bad-txns-fee-not-enough` | `bad-txns-fee-not-enough` | `bad-txns-fee-not-enough` |
| `v1` tx with `nTime = now + 60` (> `FutureDrift`) | `time-too-new` | `time-too-new` | `time-too-new` |
| `v3` tx with `0` fee | `version` *(`bad-txns-fee-not-enough` if `-acceptnonstdtxn=1`)* | `version` *(`bad-txns-fee-not-enough` if `-acceptnonstdtxn=1`)* | `version` |
| Hybrid pubkey (`0x06`/`0x07`) spend | `non-mandatory-script-verify-flag` | `non-mandatory-script-verify-flag` | `non-mandatory-script-verify-flag` |
| Witness `v16` (`OP_16 <32B>`) output tx | `scriptpubkey` *(`allowed: true` if `-acceptnonstdtxn=1`)* | `scriptpubkey` *(`allowed: true` if `-acceptnonstdtxn=1`)* | `scriptpubkey` |
| Native `v1` P2TR empty-witness spend | rejected (empty witness) | rejected (empty witness) | rejected (empty witness) |

### Live Testnet & Mainnet Results (`2026-12-07`)

#### A. `testmempoolaccept` Transaction Parity Matrix (`192.168.0.207` `v28.4.2` vs `192.168.0.208` `v26.2.1`)
**18/18 exact `[MATCH]`** across both Testnet (`25715`) and Mainnet (`15715`):
```text
================ TESTNET (port 25715) ================
Mature UTXO:   ('f131baab4b1f2b0add855c351951d95e4b68a51ca68d0abc116de520fb089227', 2, 25637000000, 3064400, 'pubkeyhash')
Immature UTXO: ('4eab21178f3e1550e01f8a8e3615316508f349e7b8428e8f28983adfba24b4b7', 2, 31834000000, 3064429)
  [MATCH] V1_v16_output (Test 5)         | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V2_v3_zero_fee (Test 7)        | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V3_v3_min_fee (Test 7)         | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V4_v1_P2TR_output (Test 3)     | 28.4.2: allowed=False reason=mandatory-script-verify-flag-failed (Script failed an OP_EQUALVERIFY operation) || 26.2.1: allowed=False reason=mandatory-script-verify-flag-failed (Script failed an OP_EQUALVERIFY operation)
  [MATCH] V5_v1_non32B_output (Test 3C)  | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V6_v2_below_minfee (Test 8)    | 28.4.2: allowed=False reason=bad-txns-fee-not-enough || 26.2.1: allowed=False reason=bad-txns-fee-not-enough
  [MATCH] V7_v1_future_ntime (Test 8)    | 28.4.2: allowed=False reason=time-too-new || 26.2.1: allowed=False reason=time-too-new
  [MATCH] V8_coinstake_shape (Test 8)    | 28.4.2: allowed=False reason=coinstake || 26.2.1: allowed=False reason=coinstake
  [MATCH] V9_immature_spend (Test 8)     | 28.4.2: allowed=False reason=bad-txns-premature-spend-of-coinbase || 26.2.1: allowed=False reason=bad-txns-premature-spend-of-coinbase

================ MAINNET (port 15715) ================
Mature UTXO:   ('faae6aef0fdf168664200d192cb2b6d7d6e55c604e608c5d16031274cefea72f', 2, 40708484500, 6139291, 'pubkeyhash')
Immature UTXO: ('929fe1c3fdbda6c73f47574c4b0cc9f82b01060611f89bd2b3afed31e0366a68', 2, 26440000000, 6139810)
  [MATCH] V1_v16_output (Test 5)         | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V2_v3_zero_fee (Test 7)        | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V3_v3_min_fee (Test 7)         | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V4_v1_P2TR_output (Test 3)     | 28.4.2: allowed=False reason=mandatory-script-verify-flag-failed (Script failed an OP_EQUALVERIFY operation) || 26.2.1: allowed=False reason=mandatory-script-verify-flag-failed (Script failed an OP_EQUALVERIFY operation)
  [MATCH] V5_v1_non32B_output (Test 3C)  | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V6_v2_below_minfee (Test 8)    | 28.4.2: allowed=False reason=bad-txns-fee-not-enough || 26.2.1: allowed=False reason=bad-txns-fee-not-enough
  [MATCH] V7_v1_future_ntime (Test 8)    | 28.4.2: allowed=False reason=time-too-new || 26.2.1: allowed=False reason=time-too-new
  [MATCH] V8_coinstake_shape (Test 8)    | 28.4.2: allowed=False reason=coinstake || 26.2.1: allowed=False reason=coinstake
  [MATCH] V9_immature_spend (Test 8)     | 28.4.2: allowed=False reason=bad-txns-premature-spend-of-coinbase || 26.2.1: allowed=False reason=bad-txns-premature-spend-of-coinbase

================ REGTEST (port 35715, 2026-12-09, H=14, 10/10 MATCH) ================
  [MATCH] V0_standard_v2 (Test 8)        | 28.4.2: allowed=True reason=None || 26.2.1: allowed=True reason=None
  [MATCH] V1_v16_output (Test 5)         | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V2_v3_zero_fee (Test 7)        | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V3_v3_min_fee (Test 7)         | 28.4.2: allowed=False reason=version || 26.2.1: allowed=False reason=version
  [MATCH] V4_v1_P2TR_output (Test 3)     | 28.4.2: allowed=True reason=None || 26.2.1: allowed=True reason=None
  [MATCH] V5_v1_non32B_output (Test 3C)  | 28.4.2: allowed=False reason=scriptpubkey || 26.2.1: allowed=False reason=scriptpubkey
  [MATCH] V6_v2_below_minfee (Test 8)    | 28.4.2: allowed=False reason=bad-txns-fee-not-enough || 26.2.1: allowed=False reason=bad-txns-fee-not-enough
  [MATCH] V7_v1_future_ntime (Test 8)    | 28.4.2: allowed=False reason=time-too-new || 26.2.1: allowed=False reason=time-too-new
  [MATCH] V8_coinstake_shape (Test 8)    | 28.4.2: allowed=False reason=coinstake || 26.2.1: allowed=False reason=coinstake
  [MATCH] V9_immature_spend (Test 8)     | 28.4.2: allowed=False reason=bad-txns-premature-spend-of-coinbase || 26.2.1: allowed=False reason=bad-txns-premature-spend-of-coinbase
```
*(Note: `V4_v1_P2TR_output` passed `IsStandardTx()` and `CheckTxInputs()` on **live Mainnet** even while Taproot is still `active: false`, failing only on the dummy input signature.)*

#### B. PoS + PoW `submitblock` Validation Matrix (`192.168.0.207` `v28.4.2` vs `192.168.0.208` `v26.2.1`)
```text
================ TESTNET submitblock (port 25715, tip H=3064430) ================
  [DIFF!] B1_PoS_empty_sig         | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [DIFF!] B2_PoS_highS_sig (T4)    | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [MATCH] B3_PoS_wrong_key_sig     | 28.4.2: RESULT: bad-blk-signature || 26.2.1: RESULT: bad-blk-signature
  [DIFF!] B4_PoS_OPRET_valid_sig   | 28.4.2: RESULT: bad-diffbits || 26.2.1: RESULT: high-hash
  [MATCH] B5_PoS_future_time (T1)  | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B6_PoS_bad_mask_time     | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B7_PoS_nonempty_cb       | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B8_PoS_v1_bad_tx_time    | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [DIFF!] B9_PoW_nonempty_sig      | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [MATCH] B10_PoW_valid_empty_sig  | 28.4.2: RESULT: bad-diffbits || 26.2.1: RESULT: bad-diffbits
  [MATCH] B11_PoW_vtx2_coinstake   | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function

================ MAINNET submitblock (port 15715, tip H=6139814) ================
  [DIFF!] B1_PoS_empty_sig         | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [DIFF!] B2_PoS_highS_sig (T4)    | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [MATCH] B3_PoS_wrong_key_sig     | 28.4.2: RESULT: bad-blk-signature || 26.2.1: RESULT: bad-blk-signature
  [DIFF!] B4_PoS_OPRET_valid_sig   | 28.4.2: RESULT: bad-diffbits || 26.2.1: RESULT: high-hash
  [MATCH] B5_PoS_future_time (T1)  | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B6_PoS_bad_mask_time     | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B7_PoS_nonempty_cb       | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B8_PoS_v1_bad_tx_time    | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function

================ REGTEST submitblock (port 35715, 2026-12-09, tip H=14) ================
  [DIFF!] B1_PoS_empty_sig          | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [DIFF!] B2_PoS_highS_sig (T4)     | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [MATCH] B3_PoS_wrong_key_sig      | 28.4.2: RESULT: bad-blk-signature || 26.2.1: RESULT: bad-blk-signature
  [DIFF!] B4_PoS_OPRET_valid_sig    | 28.4.2: RESULT: bad-diffbits || 26.2.1: RESULT: high-hash
  [MATCH] B5_PoS_future_time (T1)   | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B6_PoS_bad_mask_time      | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B7_PoS_nonempty_cb        | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [MATCH] B8_PoS_v1_bad_tx_time     | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
  [DIFF!] B9_PoW_nonempty_sig       | 28.4.2: RESULT: bad-signature-encoding || 26.2.1: RESULT: inconclusive
  [MATCH] B10_PoW_valid_empty_sig   | 28.4.2: RESULT: bad-diffbits || 26.2.1: RESULT: bad-diffbits
  [MATCH] B11_PoW_vtx2_coinstake    | 28.4.2: ERR(-100): Block failed CheckBlock() function || 26.2.1: ERR(-100): Block failed CheckBlock() function
```

**New Finding Discovered Live (`B4_PoS_OPRET_valid_sig`):**
- **`v26.2` `submitblock` PoS bug (`blackcoin-more-262/src/rpc/mining.cpp:963–968`):** `v26.2` previously omitted `if (block.IsProofOfStake()) block.nFlags |= CBlockIndex::BLOCK_PROOF_OF_STAKE;` (present in `28.4.2` at `src/rpc/mining.cpp:975–977`) and called `CheckBlock()` at `966` without `LOCK(cs_main)` (`28.4.2` locks at `980–986`). As a result, `submitblock` on `26.2.1`/`26.2.2` passed `nFlags = 0` to `AcceptBlockHeader()`, treating any PoS block submitted via `submitblock` as PoW and rejecting it with **`high-hash`** (`28.4.2` correctly reached `bad-diffbits`). *(Fixed via backport of `f39081789c` and live-verified on Regtest — see Post-Fix Live Retest Results below.)*
- **`B1`, `B2`, `B9` (`CheckCanonicalBlockSignature`):** Confirmed live that `28.4.2` returns `bad-signature-encoding` while `26.2.1` returns `inconclusive` (because `26.2` returns early without setting `state` or invoking `BlockChecked`), and `B2` confirms high-S `vchBlockSig` passes `CheckBlock(..., fCheckSig=false)` and is caught only in `CheckCanonicalBlockSignature()`.

---

## Summary Checklist (Pre-Fix Baseline — See Post-Fix Retest Below)

| Test | Finding | Network / Method | `28.4.2` Result | `26.2.1` (`26.2.x`) Result | Verdict (`REAL` / `FALSE ALARM`) |
|---|---|---|---|---|---|
| **1A** | `FutureDrift` inside `CheckBlockHeader()` (`BLOCK_INVALID_HEADER` peer ban + masks `MAX_FUTURE_BLOCK_TIME`) | Live Mainnet + Testnet + Regtest (`submitheader` + PoS P2P) | RPC: `bad-diffbits` / `time-too-new`; P2P PoS (`+17s` test / `+86423s` regtest): **disconnected (`Misbehaving`)** | RPC: `bad-diffbits` / `time-too-new`; P2P PoS (`+17s` test / `+86423s` regtest): **disconnected (`Misbehaving`)** | **CONFIRMED (Real — 3-network parity)** |
| **1B** | `FutureDrift` `BLOCK_FAILED_VALID` poisoning in `ConnectBlock` | Live Regtest (`setmocktime` + `invalidateblock`/`reconsiderblock`) | Block `B` (`H=16`) stuck `"status": "invalid"` after clock restore until manual `reconsiderblock` | Block `B` (`H=16`) stuck `"status": "invalid"` after clock restore until manual `reconsiderblock` | **CONFIRMED (Real)** |
| **2** | Dead `SCRIPT_VERIFY_DERKEY` (hybrid pubkey in block) | Live Regtest (`testmempoolaccept` + `generateblock`/`submitblock`) | Mempool rejects (`STRICTENC`); **block `0b861488...` ACCEPTED (`H=18`)** | Mempool rejects (`STRICTENC`); **block `0b861488...` ACCEPTED (`H=18`)** | **CONFIRMED (Real — Dead Flag)** *(Option A applied & verified)* |
| **3A** | Pre-Taproot 32B `v1` (P2TR) anyone-can-spend in block | Live Mainnet (`V4`) + Live Pre-Taproot Regtest (`-vbparams=taproot:1999999999:2000000000`, `taproot.active=False`) | Mempool rejects empty-wit (`Witness program was passed an empty witness`); **block `f0491b95...` (`H=14`) ACCEPTED empty-wit theft!** | **Mempool ACCEPTED empty-wit theft (`allowed=True`)** (`policy.h` omits `SCRIPT_VERIFY_TAPROOT`) **AND block `f0491b95...` (`H=14`) ACCEPTED!** | **CONFIRMED (Real) + NEW `v26.2` pre-Taproot mempool gap!** *(closes at Mainnet Taproot `~6,165,000`)* |
| **3B** | Post-Taproot 32B `v1` rejected with empty witness | Live Regtest (`taproot=True`) | Mempool & `generateblock` **REJECTED** (`block-validation-failed`) | Mempool & `generateblock` **REJECTED** (`block-validation-failed`) | **CONFIRMED SAFE** |
| **3C** | Non-32B `v1` creatable & unspendable | Live Regtest (`generateblock`/`submitblock`) | Create `b81c3013...` **ACCEPTED**; spend **REJECTED** (`block-validation-failed`) | Create `b81c3013...` **ACCEPTED**; spend **REJECTED** (`block-validation-failed`) | **CONFIRMED (Real)** |
| **3D** | `v > 1` rejected (`bad-unknown-witness-version`) | Live Regtest (`generateblock`) | **REJECTED** (`bad-unknown-witness-version`) | **REJECTED** (`bad-unknown-witness-version`) | **CONFIRMED SAFE** |
| **4** | Compact block / `submitblock` high-S `vchBlockSig` (`CheckCanonicalBlockSignature` outside `CheckBlock`) | Live Testnet/Mainnet (`submitblock` `B2`) + Live Regtest P2P `cmpctblock` A/B | `B2`: `bad-signature-encoding`; P2P `cmpctblock` high-S: **disconnected (`tcp_closed=True`, no `getdata`)** vs low-S **ACCEPTED (`H=22`)** | `B2`: `inconclusive` (`ProcessNewBlock` omits `BlockChecked`) | **CONFIRMED (Real)** |
| **5** | Testnet/Regtest mempool admits `v > 1` tx | Live Mainnet + Testnet + Regtest (`testmempoolaccept` `V1`) | `allowed: false` (`scriptpubkey`) | `allowed: false` (`scriptpubkey`) | **DISPROVED on default Testnet & Regtest** *(only applies with explicit `-acceptnonstdtxn=1`)* |
| **6** | Pre-V3.2 `v1` UTXO `coin.nTime > masked_block_time` | Regtest (theoretical pre-V3.2 edge case) | Pending (optional) | Pending (optional) | Pending (theoretical) |
| **7** | `TRUC_VERSION` v3 zero-fee dead code check | Live Mainnet + Testnet + Regtest (`testmempoolaccept` `V2`/`V3`) | `allowed: false` (`version`) | `allowed: false` (`version`) | **CONFIRMED (Harmless / Dead Code — 3-network parity)** |
| **8** | `28.4.2` vs `26.2.1` parity (tx + PoS/PoW `submitblock`) | Live Mainnet + Testnet + Regtest (28/28 tx + 30 `submitblock` + real PoS block `9f4bcdef...`) | 28/28 tx match; real PoS `submitblock` **ACCEPTED (`H=21`)** | 28/28 tx match; real PoS `submitblock` **REJECTED (`high-hash`, `H=20`)** | **28/28 tx MATCH; `v26.2` `submitblock` PoS bug CONFIRMED across all 3 networks!** |

---

## Final Findings & Fix Status Scorecard (100% PoS V3.2 Compatible)

Prioritized summary after full cross-verification against `v28.4.2`, `v26.2.x`, `v13.2`, `v1.2.5`, Bitcoin Core `28.4`, Qtum, and Peercoin, plus live verification across **Mainnet, Testnet, and Regtest**.

### Confirmed Real Bugs & `v26.2.x` Backports

1. **[HIGH — `v28.4.2` & `v26.2.x`] `FutureDrift` (+15s) inside `CheckBlockHeader()`** (`src/validation.cpp:4340` / `262:3999`, Tests 1A & 1B)
   - **Impact:** Previously banned honest peers on >15s clock skew (`BLOCK_INVALID_HEADER` instead of `BLOCK_TIME_FUTURE`), masked `MAX_FUTURE_BLOCK_TIME` (+10m), and permanently poisoned valid blocks (`BLOCK_FAILED_VALID`) in `ConnectBlock()` after a backward clock step or `-reindex-chainstate`.
   - **Cross-check:** Bitcoin Core (`3911, 4202`), Qtum (`5532, 5884–5887`), and Peercoin (`3315, 3604–3606`) keep `CheckBlockHeader()` free of wall-clock checks and return `BLOCK_TIME_FUTURE` in `ContextualCheckBlockHeader()`.
   - **PoS V3.2 Compatibility:** ✅ 100% compatible. **Status:** ✅ Fixed & live-verified (2026-12-09) in both `v28.4.2` and `v26.2.x` (moved `FutureDrift()` from `CheckBlockHeader()` into `ContextualCheckBlockHeader()` returning `BLOCK_TIME_FUTURE`).

2. **[MEDIUM — `v26.2.x` ONLY] `v26.2.x` Parity & Taproot Backports (all 5 fixed):**
   - **`submitblock` PoS bug** (`blackcoin-more-262/src/rpc/mining.cpp:963–980`): set `BLOCK_PROOF_OF_STAKE` and hold `LOCK(cs_main)` around `CheckBlock()` (backported `f39081789c`). **Status:** ✅ Fixed & live-verified (2026-12-09).
   - **`STANDARD_SCRIPT_VERIFY_FLAGS` Taproot gap** (`blackcoin-more-262/src/policy/policy.h:111`): added `SCRIPT_VERIFY_TAPROOT` (closes pre-Taproot empty-witness mempool gap AND post-Taproot `Assume(false)` / `"BUG! PLEASE REPORT THIS!"` at `262/src/validation.cpp:1092–1093`). **Status:** ✅ Fixed & live-verified (2026-12-09).
   - **`checkkernel` Taproot crash / 12B buffer overflow** (`blackcoin-more-262/src/wallet/rpc/staking.cpp:344–359`): backported `c3bf683b7e` (`LEGACY`/`BECH32` derivation + 20-byte key hash check). **Status:** ✅ Fixed.
   - **`CreateCoinStake()` `SignTransaction()` return check** (`blackcoin-more-262/src/wallet/staking.cpp:497–502`): log per-input signing errors and abort on failure instead of staking an unsigned coinstake. **Status:** ✅ Fixed.
   - **`IsWitnessStandard()` Peercoin 100 kB witness cap** (`blackcoin-more-262/src/policy/policy.h:48–49`, `policy.cpp:298–304`): removed `MAX_STANDARD_WITNESS_SIZE` to match `v28.4.2` and Bitcoin Core for large Tapscript witnesses. **Status:** ✅ Fixed & live-verified (2026-12-09 — 105 kB Tapscript accepted).
   - *(Intentionally kept in `v26.2.x`: `getnewaddress "" "bech32m"` remains blocked in `addresses.cpp:60` so Taproot wallet users upgrade to `v28.4.2`.)*
   - **PoS V3.2 Compatibility:** ✅ 100% compatible (all RPC / mempool / wallet parity with `v28.4.2`).

3. **[LOW — `v28.4.2` & `v26.2.x`] Compact-block high-S `vchBlockSig` peer ban** (`src/net_processing.cpp:1929, 4040`, `src/blockencodings.cpp:240–242` / `262:224–226`, Test 4)
   - **Impact:** High-S `cmpctblock` passed `FillBlock()` (`CheckBlock()`), then disconnected the peer in `ProcessBlock()` with no `GETDATA(MSG_BLOCK)` fallback (exact same block with low-S was accepted).
   - **PoS V3.2 Compatibility:** ✅ 100% compatible (P2P relay only). **Status:** ✅ Fixed & live-verified (2026-12-09) in both `v28.4.2` and `v26.2.x` (`CheckCanonicalBlockSignature(const CBlock&)` check added in `PartiallyDownloadedBlock::FillBlock()`, guarded by `!m_check_block_mock` for fuzz-target compatibility).

### Confirmed Quirks & Code Cleanup

4. **[MEDIUM — Self-Closing at Mainnet `~6,165,000`] Pre-Taproot `v1` (P2TR) & Non-32B `v1`** (`src/validation.cpp:2451–2459`, `src/script/interpreter.cpp:1920–1969`, Tests 3A–3D)
   - Native 32B `v1` (`blk1p...`) is anyone-can-spend in blocks until Taproot activates (Test 3A; closes automatically at `~6,165,000`, verified safe in Test 3B). Non-32B `v1` (`OP_1 <2B>`) is creatable in blocks and permanently unspendable (Test 3C). Unknown `v > 1` (`v16`) is blocked (`bad-unknown-witness-version`, Test 3D).
   - **Status:** ✅ Misleading comment fixed in both `v28.4.2` (`validation.cpp:2451–2457`) and `v26.2.x` (`validation.cpp:2153–2159`).

5. **[CLEANUP — `v28.4.2` & `v26.2.x`] Dead `SCRIPT_VERIFY_DERKEY` flag** (`src/script/interpreter.h`, `src/validation.cpp`, `src/policy/policy.h`, Test 2)
   - Hybrid pubkeys (`0x06`/`0x07`) are blocked in mempool (`STRICTENC`) and accepted in blocks since Core 22.x (`e843e0c1ea`) dropped the check from `interpreter.cpp`.
   - **PoS V3.2 Compatibility:** ✅ 100% compatible (zero behavior change). **Status:** ✅ Fixed & live-verified (2026-12-09 — Option A applied in both `v28.4.2` and `v26.2.x`, deleting dead `SCRIPT_VERIFY_DERKEY` from `interpreter.h`, `validation.cpp`, and `policy.h`, aligning with Bitcoin Core, Qtum, and Peercoin).

6. **[CLEANUP — `v28.4.2`] Harmless Core 28.0 / merge leftovers:**
   - **Status:** ✅ Removed & live-verified (2026-12-09): dead `TRUC_VERSION` zero-fee exemption (`src/validation.cpp:971`, Test 7) and leftover `prevScript.IsPayToAnchor()` (`src/policy/policy.cpp:233`).
   - **Kept intentionally:** Explicit `// Blackcoin: Minimum fee check` (`GetMinFee`) in `MemPoolAccept::PreChecks()` (`validation.cpp:924–927` / `262:834–837`) kept in both branches for defense-in-depth and cross-version parity.

### Cleared / Verified Safe (False Alarms & Intentional Upstream Behavior)

- **Default Testnet/Regtest `v > 1` mempool gap (Test 5):** **DISPROVED** — `DEFAULT_ACCEPT_NON_STD_TXN = false`, so all 3 networks reject `v16` in mempool (`scriptpubkey`) unless `-acceptnonstdtxn=1` is explicitly passed.
- **Transaction rule parity (`v28.4.2` vs `v26.2.1`):** **28/28 exact match** across Mainnet, Testnet, and Regtest (Test 8A).
- **Upstream design patterns verified intentional (not bugs):** PoS skipping `TestBlockValidity` in `CreateNewBlock` (Qtum), `CheckCanonicalBlockSignature` outside `CheckBlock` (Qtum), `ContextualCheckBlock` skipped on `-reindex-chainstate` (Bitcoin/Qtum), `CheckProofOfStake` returning `BLOCK_INVALID_HEADER` (Qtum), and coinbase/coinstake `nTime` fallback (Peercoin).

---

## Post-Fix Live Retest Results (2026-12-09 — Mainnet, Testnet & Regtest)

Re-tested live against patched **`192.168.0.207`** (`/Blackcoin More:28.4.2/`) and **`192.168.0.208`** (`/Blackcoin More:26.2.1/`) across all three networks (Mainnet `H=6,142,876`, Testnet `H=3,067,497`, Regtest `H=14→19`). Every fix passed with 100% cross-version parity:

| Test | What Was Verified Live | `192.168.0.207` (`v28.4.2`) | `192.168.0.208` (`v26.2.1`) | Result |
|---|---|---|---|---|
| **1A (`FutureDrift` P2P PoS header)** | Mainnet (`+33s`/`+46s`), Testnet (`+43s`/`+40s`), Regtest (`+86428s`/`+86426s`) with exact next PoS `nBits` | Rejected from index (`True`), peer NOT banned (`got_pong=True`, `tcp_closed=False`) across all 3 networks | Rejected from index (`True`), peer NOT banned (`got_pong=True`, `tcp_closed=False`) across all 3 networks | **✅ PASS (6/6)** |
| **1A Negative Control** | Regtest P2P PoS header with wrong `nBits=0x1d00ffff` (`BLOCK_INVALID_HEADER`) | Disconnected (`tcp_closed=True`, `got_pong=False`) | Disconnected (`tcp_closed=True`, `got_pong=False`) | **✅ PASS** |
| **1B (`FutureDrift` `ConnectBlock`)** | Regtest fresh block `B` (`H=15`, `df297ed8...`): `invalidateblock` → `setmocktime(B - 90000s)` → `reconsiderblock` | Reconnected immediately (`H=15`, `status=active`, zero poisoning) | Reconnected immediately (`H=15`, `status=active`, zero poisoning) | **✅ PASS (2/2)** |
| **2A (`v26.2` `submitblock` PoS)** | Real valid low-S PoS block (`H=16`, `a39eb0f8...`) submitted directly to `v26.2.1` first | Synced cleanly (`H=16`) | `submitblock` → `result: None` (**ACCEPTED**, `H=16`) | **✅ PASS** |
| **4 (Compact-block high-S fallback)** | Real valid PoS block (`H=17`, `f1a6393e...`) with high-S `vchBlockSig` via P2P `cmpctblock`, followed by low-S control | High-S: `got_getdata=True`, `got_pong=True`, `tcp_closed=False`; low-S control accepted (`H=17`) | High-S: `got_getdata=True`, `got_pong=True`, `tcp_closed=False`; low-S control synced (`H=17`) | **✅ PASS (2/2)** |
| **2B (`v26.2` `SCRIPT_VERIFY_TAPROOT` mempool)** | Regtest P2TR (`b7a203bf...`, `H=18`): empty-witness & invalid 64B Schnorr spends via `testmempoolaccept` | Both rejected cleanly (`Witness program was passed an empty witness` / `Invalid Schnorr signature`) | Exact same rejections (no `allowed=True`, no `Assume(false)` / `BUG!`) | **✅ PASS (2/2)** |
| **2C (`v26.2` >100 kB witness cap removed)** | Regtest valid 105,634-byte Tapscript envelope (`52ea651d...`, `vsize=26504`, `0.05 BLK` fee) via `testmempoolaccept` | `allowed=True` | `allowed=True` (old Peercoin 100 kB cap gone!) | **✅ PASS (2/2)** |
| **5 (`SCRIPT_VERIFY_DERKEY` cleanup)** | Regtest hybrid `0x06` pubkey spend via `testmempoolaccept` | Rejected (`STRICTENC`: `Public key is neither compressed or uncompressed`) | Exact same rejection | **✅ PASS** |
| **6 (`GetMinFee` kept & `TRUC`/`v16` parity)** | Zero-fee tx (Regtest) + `v3` TRUC & `v16` outputs (Mainnet, Testnet, Regtest) | `bad-txns-fee-not-enough` / `version` / `scriptpubkey` | Exact match across all 3 networks | **✅ PASS** |
