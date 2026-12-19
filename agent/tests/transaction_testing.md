# Transaction Testing: Multisig, CLTV, CSV on Blackcoin More v28.4.2

This document records a live mainnet test of advanced script types on Blackcoin More v28.4.2.

## Objective

Test that the v28.4.2 node can:

1. Create and spend **2-of-3 multisig** P2SH outputs.
2. Create and spend **CLTV** (absolute time-locked) P2SH outputs.
3. Create and spend **CSV** (relative time-locked) P2SH outputs.

The test was performed on a private mainnet node. Funds were sent from an external wallet, then spent back to a controlled return address.

## Test Wallet

A dedicated **legacy wallet** was created on the v28.4.2 node to hold the keys used inside the test scripts. Sensitive details (wallet name, RPC endpoint, keys, scripts, and addresses) are redacted in the checked-in files.

It is a non-descriptor (legacy) wallet because custom P2SH redeem scripts are easier to import with `importaddress` in legacy wallets.

## Files in this Directory

| File | Purpose |
|---|---|---|
| `blackmore_scripttest_legacy_setup.json` | Contains placeholder wallet name, RPC endpoint, keys, redeem scripts, and P2SH funding addresses used for the first test. |
| `blackmore_scripttest_manual_signed_v2.json` | Contains the manually signed CLTV spending transaction that passed mempool validation (signed hex redacted). |
| `blackmore_csv_correct_setup.json` | Setup data for the second, correctly-encoded CSV test (sensitive fields redacted). |
| `blackmore_csv_correct_result.json` | Confirmed spending transaction for the correctly-encoded CSV test (sensitive fields redacted). |
| `csv_funding_utxo.json` | The UTXO record for the corrected CSV funding transaction (txid, vout, amount, confirmations). |
| `blackmore_p2sh.py` | Shared RPC, Base58/WIF (mainnet + testnet/regtest), v1/v2 tx parser, minimal CScriptNum/pushdata, and low-S ECDSA signing helpers. |
| `sign_p2sh_custom.py` | First attempt at manual signing. Has a high-S signature mistake (does not enforce low-S); kept for historical reference only. |
| `sign_p2sh_custom_v2.py` | Reusable manual signer for CLTV/CSV-style P2SH outputs (`--rpc-url`/`RPC_URL`, `--wallet`, `--cltv-txid`, `--csv-txid`, `--return-addr`). |
| `legacy_scripts_setup.py` | Generates fresh legacy-wallet CLTV, historical flawed CSV, and 2-of-3 multisig setup data, verifies P2SH addresses via `decodescript`, and imports them watch-only. |
| `spend_multisig.py` | Spends a legacy 2-of-3 multisig P2SH output via `signrawtransactionwithkey`, dry-runs with `testmempoolaccept`, and broadcasts with `--broadcast`. |
| `csv_test_sequences.py` | Tests multiple `nSequence` values for a CSV P2SH spend via `testmempoolaccept`. |
| `csv_bypass_attempt.py` | Compares `testmempoolaccept` (or `sendrawtransaction` with `--broadcast`) across primary and `--peer-rpc-url` nodes. |
| `csv_correct_setup.py` | Generates a fresh key, builds a minimal-encoded CSV P2SH address (`--delay`, block delay 0..65535), verifies via `decodescript`, and imports watch-only. |
| `spend_csv_correct.py` | Builds, signs (low-S), and dry-runs via `testmempoolaccept` (pass `--broadcast` to call `sendrawtransaction`). |
| `transaction_testing.md` | This documentation file. |

## Funding Addresses

Three P2SH addresses were generated and funded with 1 BLK each. The actual addresses and redeem scripts are redacted from this checked-in copy.

| Test | P2SH Address | Redeem Script (hex) |
|---|---|---|
| CLTV | `<CLTV_P2SH_ADDRESS>` | `<CLTV_REDEEM_SCRIPT>` |
| CSV | `<CSV_P2SH_ADDRESS>` | `<CSV_REDEEM_SCRIPT>` |
| Multisig | `<MULTISIG_P2SH_ADDRESS>` | `<MULTISIG_REDEEM_SCRIPT>` |

### Decoded Scripts

- **CLTV**: `<lock_height> OP_CHECKLOCKTIMEVERIFY OP_DROP <pubkey> OP_CHECKSIG`
  - Locks until block height `5,900,000` (already passed at test time).
- **CSV**: `<delay> OP_CHECKSEQUENCEVERIFY OP_DROP <pubkey> OP_CHECKSIG`
  - Relative delay `0`. **Known flawed script** — see CSV result below.
- **Multisig**: `2 <pk1> <pk2> <pk3> 3 OP_CHECKMULTISIG`
  - 2-of-3 P2SH multisig.

## How to Read the JSON Files

### `blackmore_scripttest_legacy_setup.json`

Top-level fields:

- `wallet`: name of the wallet on the v28.4.2 node (redacted placeholder).
- `node`: RPC endpoint used (redacted placeholder).
- `cltv`: all data for the CLTV test.
  - `lock_height`: absolute block height lock (`5,900,000`).
  - `pubkey`: public key inside the script (redacted placeholder).
  - `pubkey_address`: the legacy address whose private key controls this pubkey (redacted placeholder).
  - `redeem_script_hex`: the full redeem script (redacted placeholder).
  - `p2sh_address`: the P2SH funding address (redacted placeholder).
- `csv`: same structure for CSV.
  - `delay`: relative delay value (`0`).
- `multisig`:
  - `required` / `total`: 2-of-3.
  - `pubkeys`: the three public keys (redacted placeholders).
  - `pubkey_addresses`: the three controlling legacy addresses (redacted placeholders).
  - `redeem_script_hex`: the full 2-of-3 multisig redeem script (redacted placeholder).
  - `p2sh_address`: the P2SH funding address (redacted placeholder).

### `blackmore_scripttest_manual_signed_v2.json`

A simple object mapping test name to the signed transaction hex that passed `testmempoolaccept`. The sensitive hex values are redacted in the checked-in copy.

In this run only CLTV produced a passing manual signature. Multisig was signed successfully by `signrawtransactionwithkey`, and the first CSV attempt failed (see Results).

### `blackmore_csv_correct_setup.json`

Setup data for the corrected CSV test:

- `wallet`: wallet name (redacted placeholder).
- `node`: RPC endpoint (redacted placeholder).
- `csv_correct`:
  - `delay`: relative locktime delay in blocks (`1`).
  - `pubkey`: public key inside the script (redacted placeholder).
  - `pubkey_address`: legacy address whose private key controls the pubkey (redacted placeholder).
  - `redeem_script_hex`: minimal-encoded CSV redeem script (redacted placeholder).
  - `p2sh_address`: funding address (redacted placeholder).
  - `note`: spending instructions.

### `blackmore_csv_correct_result.json`

Result of the corrected CSV spend:

- `funding_txid` / `funding_vout`: where the test coins came from.
- `spending_txid`: the confirmed transaction that returned the funds.
- `spending_hex`: full signed transaction hex (redacted placeholder).
- `redeem_script`: the CSV redeem script used (redacted placeholder).
- `nSequence`: the input sequence value (`1`).
- `fee` / `return_address`: fee paid and destination (redacted placeholder).

### `csv_funding_utxo.json`

The wallet's view of the corrected CSV funding UTXO, as returned by `listunspent`:

- `txid`, `vout`, `amount`, `confirmations`
- `scriptPubKey`: the P2SH scriptPubKey
- `spendable`/`solvable`: `false` because it is watch-only; the private key is held separately by the wallet address listed in the redacted setup file.

## Python Environment

### Required version

All scripts were written and tested with **Python 3.x** (specifically Python 3.14 in this environment). They require **Python 3.10 or newer** because `blackmore_p2sh.py` uses PEP 604 union annotations such as `str | None`.

### Required libraries

- `ecdsa` — for secp256k1 private-key signing
- `requests` — for JSON-RPC calls to the Blackcoin node

### Installation

Create an isolated virtual environment and install the dependencies:

```bash
python3 -m venv /tmp/venv_btc
/tmp/venv_btc/bin/pip install ecdsa requests
```

### Running a script

All active scripts accept RPC settings via CLI flags (`--rpc-url`, `--rpc-user`, `--rpc-pass`, `--wallet`) or environment variables (`RPC_URL`, `RPC_USER`, `RPC_PASS`, `RPC_WALLET`). `legacy_scripts_setup.py` and `csv_correct_setup.py` detect mainnet vs testnet/signet/regtest via `getblockchaininfo` when computing P2SH addresses.

```bash
export RPC_URL="http://127.0.0.1:25715/"
export RPC_USER="your_rpc_user"
export RPC_PASS="your_rpc_pass"
export RPC_WALLET="scripttest"

/tmp/venv_btc/bin/python agent/tests/csv_correct_setup.py --delay 1
/tmp/venv_btc/bin/python agent/tests/spend_csv_correct.py \
  --txid <FUNDING_TXID> --vout 1 --return-addr <RETURN_ADDRESS>        # dry-run
  # add --broadcast to submit via sendrawtransaction
```

> ⚠️ **Security warning**: These scripts dump private keys from the test wallet and sign mainnet transactions. They are only safe because they were run against a dedicated test wallet with no other funds. Never run them against a wallet holding significant value.

### `sign_p2sh_custom_v2.py`

**Purpose**: Manually signs CLTV/CSV-style P2SH spending transactions from a setup JSON and tests them with `testmempoolaccept`.

**What it does**:
1. Loads the `--setup` JSON (default `/tmp/blackmore_scripttest_legacy_setup.json`). For CSV, it accepts either a legacy `csv` entry or a corrected `csv_correct` entry.
2. Fetches the private keys for the requested CLTV and/or CSV pubkey addresses from the wallet.
3. Builds raw transactions spending `--cltv-txid`/`--csv-txid` to `--return-addr` for `--amount` BLK (using the CLTV `lock_height` as `locktime` and the CSV `delay` as `nSequence`).
4. Computes the legacy Bitcoin sighash for P2SH (`SIGHASH_ALL`).
5. Signs with the `ecdsa` library, enforcing **low-S**.
6. Builds a P2SH `scriptSig` as `<sig> <redeem_script>`.
7. Calls `testmempoolaccept` on the node.
8. Saves passing transactions to `--out` (default `/tmp/blackmore_scripttest_manual_signed_v2.json`).

**Key options**:
- `--rpc-url`/`RPC_URL`, `--rpc-user`/`RPC_USER`, `--rpc-pass`/`RPC_PASS`, `--wallet`/`RPC_WALLET`: RPC settings.
- `--setup`: setup JSON path.
- `--return-addr` (required): destination address for returned funds.
- `--amount`: output amount in BLK (default `0.999`).
- `--cltv-txid`/`--cltv-vout`, `--csv-txid`/`--csv-vout`: funding outpoints (provide at least one).
- `--out`: output JSON path for passing signed transactions.

### `csv_test_sequences.py`

**Purpose**: Diagnose why the CSV spend is rejected by trying multiple `nSequence` values.

**What it does**:
- Rebuilds the CSV spend with `nSequence` values: `0`, `1`, `0x40000001`, `0x40000000`, `0x00010000`.
- Calls `testmempoolaccept` for each.
- Prints the rejection reason.

In this test, every sequence was rejected with:

```
non-mandatory-script-verify-flag (unknown error)
```

### `csv_bypass_attempt.py`

**Purpose**: Compare the same CSV spend across a primary node and an optional peer node using `testmempoolaccept` (default) or `sendrawtransaction` (`--broadcast`).

**What it does**:
- Loads a setup JSON (`csv_correct` or legacy `csv`) and builds/signs the CSV spend with `--sequence`.
- Calls `testmempoolaccept` by default, or `sendrawtransaction` when `--broadcast` is passed.
- Queries the primary node and, if `--peer-rpc-url` is supplied, a second node (e.g. v26.2 vs v28.4.2).
- Prints the result or RPC error for each node.

In the historical run, both nodes rejected the flawed CSV transaction.

### `csv_correct_setup.py`

**Purpose**: Generate a fresh key and create a correctly minimal-encoded CSV P2SH address.

**What it does**:
1. Fetches a new legacy address and public key from the configured test wallet.
2. Builds the redeem script using minimal Script encoding for `--delay` (block delay 0..65535; default 1).
3. Computes the P2SH address manually (matching `decodescript`).
4. Imports the P2SH address as watch-only.
5. Saves the setup to `--out` (default `/tmp/blackmore_csv_correct_setup.json`).

**Output**: A single P2SH address to fund for the corrected CSV test.

### `spend_csv_correct.py`

**Purpose**: Spend the correctly-encoded CSV P2SH output.

**What it does**:
1. Loads `blackmore_csv_correct_setup.json`.
2. Fetches the private key for the CSV pubkey address.
3. Builds a raw spend with input `nSequence` set to the setup `delay` (or `--sequence`); default delay is 1.
4. Manually signs with low-S enforcement.
5. Calls `testmempoolaccept`.
6. Broadcasts with `sendrawtransaction` only if `--broadcast` is passed; otherwise exits after the dry run.
7. Saves the result to `--out` (default `/tmp/blackmore_csv_correct_result.json`).

### `legacy_scripts_setup.py`

**Purpose**: Generate fresh legacy-wallet keys and P2SH setup data for the CLTV, historical flawed CSV, and 2-of-3 multisig tests.

**What it does**:
1. Generates legacy addresses and public keys for CLTV, CSV, and three multisig signers.
2. Builds the redeem scripts with minimal Script encoding for CLTV/multisig and the historical non-minimal `<0>` CSV script.
3. Verifies each P2SH address against `decodescript` and imports it as watch-only.
4. Saves the setup to `--out` (default `/tmp/blackmore_scripttest_legacy_setup.json`).

### `spend_multisig.py`

**Purpose**: Spend a legacy 2-of-3 multisig P2SH output using `signrawtransactionwithkey`.

**What it does**:
1. Loads the legacy setup JSON and fetches the three private keys from the wallet.
2. Builds and signs the raw transaction with the multisig redeem script metadata.
3. Calls `testmempoolaccept`; pass `--broadcast` to call `sendrawtransaction`.

### `sign_p2sh_custom.py`

**Purpose**: First manual-signing attempt.

**Status**: **Deprecated**. It does not enforce low-S signatures. The CLTV transaction it produced was rejected with:

```
Non-canonical signature: S value is unnecessarily high
```

This is another example of a **test-script mistake**, not a node bug: the `ecdsa` library can produce high-S signatures, and Bitcoin/Blackcoin correctly reject them. `sign_p2sh_custom_v2.py` fixes this by reducing `s` to its low-S complement.

## Results

### Multisig ✅

- **Funding tx**: `<REDACTED>`
- **Spending tx**: `<REDACTED>`
- **Status**: Broadcast and confirmed.
- **Returned**: 0.999 BLK to a controlled return address.
- **Notes**: Signed with `signrawtransactionwithkey` using the three private keys from the test wallet. The wallet had all three keys, so it could produce both required signatures.

### CLTV ✅

- **Funding tx**: `<REDACTED>`
- **Spending tx**: `<REDACTED>`
- **Status**: Broadcast and confirmed.
- **Returned**: 0.999 BLK to a controlled return address.
- **Notes**: Signed manually with `sign_p2sh_custom_v2.py` because `signrawtransactionwithwallet` does not handle nonstandard CLTV redeem scripts. Lock height `5,900,000` was already passed, so the spend was valid immediately. Transaction `locktime` was set to `5,900,000` and input `nSequence` was `0xFFFFFFFE` (not final, so locktime is enforced).

### CSV ❌ (First Attempt — Test Construction Mistake)

- **Funding tx**: `<REDACTED>`
- **Funding vout**: `0`
- **Funding address**: `<REDACTED>`
- **Spending tx**: None broadcast.
- **Status**: **Stuck**.
- **Returned**: 0 BLK so far.

> **Important distinction**: The funding transaction is a normal, valid P2PKH→P2SH payment. It is correctly confirmed on-chain. The spending transaction — the one that would unlock the 1 BLK using the CSV redeem script — was never accepted by the mempool or mined into a block.

#### Why it failed

The mistake was in how the test redeem script was constructed. It was built as:

```asm
0100 b2 75 21 <pubkey> ac
```

`0100` pushes a 1-byte value `0x00`. This is a **non-minimal** encoding of the number `0`. The minimal encoding in Bitcoin Script is `00` (`OP_0`).

Both Bitcoin Core and Blackcoin enforce minimal encoding when `SCRIPT_VERIFY_MINIMALDATA` is active (standard/mempool policy). The interpreter correctly rejected the script with:

```
non-mandatory-script-verify-flag (unknown error)
```

This is **not a bug in Blackcoin or Bitcoin**; it is the expected behavior. The bug was in the test setup.

Because the redeem script is committed to by the P2SH hash, it **cannot be changed** after funding. The 1 BLK is therefore not spendable through normal `sendrawtransaction` on either v26.2.0 or v28.4.2.

#### Did the flawed CSV transaction end up in the mempool?

**No.** The flawed CSV transaction was rejected by both nodes and never entered either mempool. Here is the exact sequence:

| Step | Action | Result |
|---|---|---|
| 1 | `testmempoolaccept` on v28.4.2 | ❌ Rejected: `non-mandatory-script-verify-flag (unknown error)` |
| 2 | `testmempoolaccept` on v26.2.0 | ❌ Rejected: `non-mandatory-script-verify-flag (unknown error)` |
| 3 | `sendrawtransaction` on v28.4.2 | ❌ Rejected (HTTP 500) |
| 4 | `sendrawtransaction` on v26.2.0 | ❌ Rejected (HTTP 500) |

The 1 BLK remains unspent at the redacted funding address.

#### Is the CSV 1 BLK permanently lost?

No. Block-level consensus does **not** enforce `SCRIPT_VERIFY_MINIMALDATA`, so a miner could still include the transaction in a block. However, the test wallet has no staking weight, so it cannot mint a block itself.

#### How to recover

A staker/miner who trusts the raw transaction can include it in a block manually. The raw CSV spend hex that would be valid at consensus level was saved locally during the test and is not checked into this repository.

### CSV ✅ (Second Attempt — Correct Minimal Encoding)

A new test was run with a correctly minimal-encoded CSV script.

- **Funding address**: `<REDACTED>`
- **Funding tx**: `<REDACTED>`
- **Funding vout**: `1`
- **Redeem script**: `<REDACTED>`
  - Decoded: `1 OP_CHECKSEQUENCEVERIFY OP_DROP <pubkey> OP_CHECKSIG`
  - `51` = `OP_1` (minimal encoding of delay = 1 block)
- **Spending tx**: `<REDACTED>`
- **Input nSequence**: `1`
- **Status**: ✅ Broadcast and **confirmed** (8+ confirmations).
- **Returned**: 0.999 BLK to a controlled return address.
- **Notes**: After the funding tx had 1 confirmation, `spend_csv_correct.py` built a spend with `nSequence=1`, signed it manually with low-S enforcement, passed `testmempoolaccept`, and broadcast it successfully.

## Code Comparison with Bitcoin Core

The CSV minimal-data behavior is **identical** between Blackcoin More 28.4.2 and Bitcoin Core.

### `OP_CHECKSEQUENCEVERIFY`

Blackcoin More 28.4.2 (`src/script/interpreter.cpp`):

```cpp
const CScriptNum nSequence(stacktop(-1), fRequireMinimal, 5);
```

Bitcoin Core (`src/script/interpreter.cpp`):

```cpp
const CScriptNum nSequence(stacktop(-1), fRequireMinimal, 5);
```

### `fRequireMinimal`

Both codebases set:

```cpp
bool fRequireMinimal = (flags & SCRIPT_VERIFY_MINIMALDATA) != 0;
```

### `CScriptNum` minimal encoding check

Both codebases throw `scriptnum_error("non-minimally encoded script number")` when `fRequireMinimal` is true and the operand has a non-minimal encoding such as `0100`.

Therefore the first CSV failure is **not a Blackcoin quirk** — it is the same behavior Bitcoin Core would exhibit under standard/mempool policy.

## Lessons Learned

1. **Use legacy wallets for custom P2SH scripts**: Descriptor wallets reject `importaddress` for nonstandard scripts.
2. **Always encode Script numbers minimally**:
   - Use `00` for the number `0` (`OP_0`), not `0100`.
   - Use `01<value>` only for values that cannot be represented by a single opcode (`OP_1`–`OP_16`).
3. **Low-S signatures are mandatory**: Both mempool policy and block-level `SCRIPT_VERIFY_LOW_S` require low-S DER signatures. The `ecdsa` library default can produce high-S; enforce reduction with `if s > N/2: s = N - s`. The rejection of high-S is correct node behavior, not a bug.
4. **Manual signing is required for nonstandard redeem scripts**: `signrawtransactionwithwallet` / `signrawtransactionwithkey` recognize standard multisig but not arbitrary CLTV/CSV patterns.
5. **Test on regtest/testnet first**: This would have caught the CSV minimal-data mistake before locking real mainnet coins.

## Correct CSV Script for Future Tests

For a relative delay of `N` blocks, the minimal redeem script is:

```
<N minimally encoded> OP_CHECKSEQUENCEVERIFY OP_DROP <pubkey> OP_CHECKSIG
```

Examples:

| Delay | Minimal script hex |
|---|---|
| 0 | `00b27521<pubkey>ac` |
| 1 | `51b27521<pubkey>ac` |
| 2 | `52b27521<pubkey>ac` |
| 16 | `60b27521<pubkey>ac` |
| 17 | `0111b27521<pubkey>ac` |

For values `1`–`16`, use opcodes `OP_1`–`OP_16` (`51`–`60`). For value `0`, use `OP_0` (`00`). For larger block-delay values (17–65535), use the minimal CScriptNum push; `csv_correct_setup.py` validates `--delay` against this block-based CSV range.

## Reproducing the Test

### Full test (multisig + CLTV + first CSV attempt)

1. Set up the Python environment (Python 3.10+):
   ```bash
   python3 -m venv /tmp/venv_btc
   /tmp/venv_btc/bin/pip install ecdsa requests
   ```
2. Ensure a legacy wallet exists on the v28.4.2 node (note: creating a legacy BDB wallet in v28.4.2 requires `-deprecatedrpc=create_bdb` on `blackmored`):
   ```bash
   curl -u <rpcuser>:<rpcpassword> --data-binary '{"jsonrpc":"1.0","method":"createwallet","params":["<wallet_name>",false,false,"",false,false]}' -H 'content-type: text/plain;' http://<node>:<port>/
   ```
3. Set RPC settings for the helper scripts (or pass the equivalent flags to each command):
   ```bash
   export RPC_URL="http://127.0.0.1:25715/"
   export RPC_USER="your_rpc_user"
   export RPC_PASS="your_rpc_pass"
   export RPC_WALLET="<wallet_name>"
   ```
4. Generate fresh CLTV/CSV/multisig keys, redeem scripts, P2SH addresses, and setup JSON:
   ```bash
   /tmp/venv_btc/bin/python agent/tests/legacy_scripts_setup.py --lock-height 5900000
   ```
   The script writes `/tmp/blackmore_scripttest_legacy_setup.json`, imports the three P2SH addresses watch-only, and prints them.
5. Send 1 BLK to each of the printed CLTV, CSV, and Multisig P2SH addresses and wait for confirmation. The CLTV script requires the chain height to be at least the configured lock height (`5,900,000` by default).
6. Sign and test the CLTV spend (add `--csv-txid <CSV_FUNDING_TXID> --csv-vout <CSV_VOUT>` to reproduce the expected policy rejection of the historical flawed CSV script):
   ```bash
   /tmp/venv_btc/bin/python agent/tests/sign_p2sh_custom_v2.py \
     --cltv-txid <CLTV_FUNDING_TXID> --cltv-vout <CLTV_VOUT> \
     --return-addr <RETURN_ADDRESS>
   ```
   Passing transactions are saved to `/tmp/blackmore_scripttest_manual_signed_v2.json`; broadcast the CLTV hex from that file with `sendrawtransaction`.
7. Sign, test, and optionally broadcast the multisig spend:
   ```bash
   /tmp/venv_btc/bin/python agent/tests/spend_multisig.py \
     --txid <MULTISIG_FUNDING_TXID> --vout <MULTISIG_VOUT> \
     --return-addr <RETURN_ADDRESS>
   # add --broadcast to call sendrawtransaction after testmempoolaccept passes
   ```

### Corrected CSV test only

1. Set up the Python environment (if not already done):
   ```bash
   python3 -m venv /tmp/venv_btc
   /tmp/venv_btc/bin/pip install ecdsa requests
   ```
2. Set RPC settings (or pass flags to the commands below):
   ```bash
   export RPC_URL="http://127.0.0.1:25715/"
   export RPC_USER="your_rpc_user"
   export RPC_PASS="your_rpc_pass"
   export RPC_WALLET="<wallet_name>"
   ```
3. Run `csv_correct_setup.py` to generate the P2SH funding address (default delay 1 block):
   ```bash
   /tmp/venv_btc/bin/python agent/tests/csv_correct_setup.py --delay 1
   ```
   This writes `/tmp/blackmore_csv_correct_setup.json` and prints the P2SH funding address.
4. Send 1 BLK to the printed P2SH address and wait for at least 1 confirmation (or at least `delay` confirmations if you used a larger `--delay`).
5. Sign and test the spend (dry run), then broadcast by adding `--broadcast`:
   ```bash
   /tmp/venv_btc/bin/python agent/tests/spend_csv_correct.py \
     --txid <FUNDING_TXID> --vout <FUNDING_VOUT> \
     --return-addr <RETURN_ADDRESS>
   # add --broadcast to call sendrawtransaction
   ```

## Appendix: Key RPC Commands Used

```bash
# Create legacy wallet
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"createwallet","params":["<wallet_name>",false,false,"",false,false]}' \
  http://<node>:<port>/

# Get new legacy address and its pubkey
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"getnewaddress","params":["label","legacy"]}' \
  http://<node>:<port>/wallet/<wallet_name>

curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"getaddressinfo","params":["<address>"]}' \
  http://<node>:<port>/wallet/<wallet_name>

# Import P2SH watch-only address
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"importaddress","params":["<p2sh>","label",false]}' \
  http://<node>:<port>/wallet/<wallet_name>

# Check UTXOs
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"listunspent","params":[1,999999,["<p2sh>"]]}' \
  http://<node>:<port>/wallet/<wallet_name>

# Test mempool acceptance
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"testmempoolaccept","params":[["<hex>"]]}' \
  http://<node>:<port>/

# Broadcast
curl -u <rpcuser>:<rpcpassword> -H 'content-type: text/plain;' \
  --data-binary '{"jsonrpc":"1.0","method":"sendrawtransaction","params":["<hex>"]}' \
  http://<node>:<port>/
```
