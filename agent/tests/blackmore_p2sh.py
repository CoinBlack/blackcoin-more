#!/usr/bin/env python3
"""Shared RPC, Script, and manual P2SH signing helpers for Blackcoin More tests."""
import argparse
import hashlib
import os
import requests
from ecdsa import SigningKey, SECP256k1

SIGHASH_ALL = 0x01
SECP_N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
B58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"

# Blackcoin Base58 prefixes (src/kernel/chainparams.cpp)
MAINNET_P2SH_VERSION = 85
TESTNET_P2SH_VERSION = 196
MAINNET_WIF_PREFIX = 0x99   # 153
TESTNET_WIF_PREFIX = 0xEF   # 239


class RPCClient:
    def __init__(self, url: str, user: str, password: str, wallet: str | None = None):
        if not url or "<" in url:
            raise SystemExit("Set --rpc-url (or RPC_URL env var) to your node RPC URL, e.g. http://127.0.0.1:25715/")
        self.url = url.rstrip("/")
        self.user = user
        self.password = password
        self.wallet = wallet

    def call(self, method: str, params=None, wallet: str | None = None):
        params = [] if params is None else params
        w = wallet if wallet is not None else None
        target = f"{self.url}/wallet/{w}" if w else f"{self.url}/"
        r = requests.post(
            target,
            auth=(self.user, self.password),
            json={"jsonrpc": "1.0", "id": "1", "method": method, "params": params},
            headers={"content-type": "text/plain;"},
            timeout=60,
        )
        try:
            j = r.json()
        except ValueError:
            r.raise_for_status()
            raise RuntimeError(f"{method} {params}: non-JSON response: {r.text.strip()}")
        if isinstance(j, dict) and j.get("error"):
            raise RuntimeError(f"{method} {params}: {j['error']}")
        r.raise_for_status()
        if not isinstance(j, dict) or "result" not in j:
            raise RuntimeError(f"{method} {params}: malformed JSON-RPC response: {j!r}")
        return j["result"]

    def wallet_call(self, method: str, params=None):
        if not self.wallet or "<" in self.wallet:
            raise SystemExit("Set --wallet (or RPC_WALLET env var) to your test wallet name")
        return self.call(method, params, wallet=self.wallet)

    def is_mainnet(self) -> bool:
        return self.call("getblockchaininfo")["chain"] == "main"


def add_rpc_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--rpc-url", default=os.environ.get("RPC_URL", ""), help="Node RPC URL (or RPC_URL env)")
    parser.add_argument("--rpc-user", default=os.environ.get("RPC_USER", ""), help="RPC username (or RPC_USER env)")
    parser.add_argument("--rpc-pass", default=os.environ.get("RPC_PASS", ""), help="RPC password (or RPC_PASS env)")
    parser.add_argument("--wallet", default=os.environ.get("RPC_WALLET", ""), help="Legacy test wallet name (or RPC_WALLET env)")


def client_from_args(args: argparse.Namespace) -> RPCClient:
    return RPCClient(args.rpc_url, args.rpc_user, args.rpc_pass, args.wallet)


def hash256(data: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(data).digest()).digest()


def b58encode(data: bytes) -> str:
    num = int.from_bytes(data, "big")
    out = ""
    while num > 0:
        num, rem = divmod(num, 58)
        out = B58[rem] + out
    for b in data:
        if b == 0:
            out = "1" + out
        else:
            break
    return out


def b58decode(s: str) -> bytes:
    num = 0
    for c in s:
        num = num * 58 + B58.index(c)
    data = num.to_bytes((num.bit_length() + 7) // 8, "big") if num else b""
    for c in s:
        if c == "1":
            data = b"\x00" + data
        else:
            break
    return data


def wif_to_privkey(wif: str) -> tuple[bytes, bool]:
    data = b58decode(wif)
    payload = data[:-4]
    if data[-4:] != hash256(payload)[:4]:
        raise ValueError("WIF checksum failed")
    if payload[0] not in (MAINNET_WIF_PREFIX, TESTNET_WIF_PREFIX):
        raise ValueError(f"Unexpected Blackcoin WIF prefix 0x{payload[0]:02x} (expected 0x99 or 0xef)")
    if len(payload) == 34 and payload[-1] == 0x01:
        return payload[1:-1], True
    if len(payload) == 33:
        return payload[1:], False
    raise ValueError(f"Unexpected WIF payload length {len(payload)}")


def p2sh_address(redeem_hex: str, mainnet: bool = True) -> str:
    version = MAINNET_P2SH_VERSION if mainnet else TESTNET_P2SH_VERSION
    h160 = hashlib.new("ripemd160", hashlib.sha256(bytes.fromhex(redeem_hex)).digest()).digest()
    payload = bytes([version]) + h160
    return b58encode(payload + hash256(payload)[:4])


def p2sh_script_pubkey(redeem_hex: str) -> str:
    """Return the P2SH output scriptPubKey hex for a redeem script."""
    h160 = hashlib.new("ripemd160", hashlib.sha256(bytes.fromhex(redeem_hex)).digest()).digest()
    return "a914" + h160.hex() + "87"


def csv_config_from_setup(setup: dict) -> dict:
    """Return the current CSV entry from either the corrected or legacy setup JSON."""
    return setup.get("csv_correct") or setup["csv"]


MAX_CSV_BLOCK_DELAY = 0xFFFF


def validate_csv_block_delay(delay: int) -> int:
    if not 0 <= delay <= MAX_CSV_BLOCK_DELAY:
        raise ValueError(f"Block-based CSV delay must be between 0 and {MAX_CSV_BLOCK_DELAY}, got {delay}")
    return delay


def encode_script_num(n: int) -> bytes:
    """Minimal Bitcoin Script encoding for a non-negative integer."""
    if n < 0:
        raise ValueError("Negative script numbers not supported here")
    if n == 0:
        return b"\x00"  # OP_0
    if 1 <= n <= 16:
        return bytes([0x50 + n])  # OP_1 .. OP_16
    raw = bytearray()
    v = n
    while v:
        raw.append(v & 0xFF)
        v >>= 8
    if raw[-1] & 0x80:
        raw.append(0x00)
    return push_data(bytes(raw))


def push_data(data: bytes) -> bytes:
    """Minimal Bitcoin Script pushdata encoding (handles >=76-byte scripts safely)."""
    n = len(data)
    if n < 0x4C:
        return bytes([n]) + data
    if n <= 0xFF:
        return b"\x4c" + bytes([n]) + data
    if n <= 0xFFFF:
        return b"\x4d" + n.to_bytes(2, "little") + data
    return b"\x4e" + n.to_bytes(4, "little") + data


def varint(n: int) -> bytes:
    if n < 0xFD:
        return bytes([n])
    if n <= 0xFFFF:
        return b"\xfd" + n.to_bytes(2, "little")
    if n <= 0xFFFFFFFF:
        return b"\xfe" + n.to_bytes(4, "little")
    return b"\xff" + n.to_bytes(8, "little")


def parse_varint(raw: bytes, idx: int) -> tuple[int, int]:
    b = raw[idx]
    if b < 0xFD:
        return b, idx + 1
    if b == 0xFD:
        return int.from_bytes(raw[idx + 1 : idx + 3], "little"), idx + 3
    if b == 0xFE:
        return int.from_bytes(raw[idx + 1 : idx + 5], "little"), idx + 5
    return int.from_bytes(raw[idx + 1 : idx + 9], "little"), idx + 9


def parse_tx(raw_hex: str) -> dict:
    """Parse a non-witness Blackcoin v1 (with nTime) or v2+ transaction."""
    raw = bytes.fromhex(raw_hex)
    idx = 0
    version = int.from_bytes(raw[idx : idx + 4], "little", signed=True)
    idx += 4
    ntime = None
    if version < 2:
        ntime = int.from_bytes(raw[idx : idx + 4], "little")
        idx += 4
    vin_count, idx = parse_varint(raw, idx)
    inputs = []
    for _ in range(vin_count):
        txid = raw[idx : idx + 32][::-1].hex()
        idx += 32
        vout = int.from_bytes(raw[idx : idx + 4], "little")
        idx += 4
        sl, idx = parse_varint(raw, idx)
        script = raw[idx : idx + sl].hex()
        idx += sl
        seq = int.from_bytes(raw[idx : idx + 4], "little")
        idx += 4
        inputs.append({"txid": txid, "vout": vout, "scriptSig": script, "sequence": seq})
    vout_count, idx = parse_varint(raw, idx)
    outputs = []
    for _ in range(vout_count):
        val = int.from_bytes(raw[idx : idx + 8], "little")
        idx += 8
        sl, idx = parse_varint(raw, idx)
        script = raw[idx : idx + sl].hex()
        idx += sl
        outputs.append({"value": val, "scriptPubKey": script})
    locktime = int.from_bytes(raw[idx : idx + 4], "little")
    return {"version": version, "nTime": ntime, "inputs": inputs, "outputs": outputs, "locktime": locktime}


def serialize_tx(tx: dict) -> bytes:
    out = int(tx["version"]).to_bytes(4, "little", signed=True)
    if tx["version"] < 2:
        out += int(tx.get("nTime") or 0).to_bytes(4, "little")
    out += varint(len(tx["inputs"]))
    for inp in tx["inputs"]:
        out += bytes.fromhex(inp["txid"])[::-1]
        out += int(inp["vout"]).to_bytes(4, "little")
        script = bytes.fromhex(inp["scriptSig"])
        out += varint(len(script)) + script
        out += int(inp["sequence"]).to_bytes(4, "little")
    out += varint(len(tx["outputs"]))
    for outp in tx["outputs"]:
        out += int(outp["value"]).to_bytes(8, "little")
        script = bytes.fromhex(outp["scriptPubKey"])
        out += varint(len(script)) + script
    out += int(tx["locktime"]).to_bytes(4, "little")
    return out


def legacy_sighash(tx: dict, input_idx: int, redeem_hex: str) -> bytes:
    tx2 = {
        "version": tx["version"],
        "nTime": tx.get("nTime"),
        "locktime": tx["locktime"],
        "inputs": [],
        "outputs": tx["outputs"],
    }
    for i, inp in enumerate(tx["inputs"]):
        ni = dict(inp)
        ni["scriptSig"] = redeem_hex if i == input_idx else ""
        tx2["inputs"].append(ni)
    return hash256(serialize_tx(tx2) + SIGHASH_ALL.to_bytes(4, "little"))


def der_sig_low_s(r: int, s: int) -> bytes:
    if s > SECP_N // 2:
        s = SECP_N - s

    def enc(x: int) -> bytes:
        b = x.to_bytes((x.bit_length() + 7) // 8, "big")
        return b"\x00" + b if (b[0] & 0x80) else b

    rb = b"\x02" + bytes([len(enc(r))]) + enc(r)
    sb = b"\x02" + bytes([len(enc(s))]) + enc(s)
    total = rb + sb
    return b"\x30" + bytes([len(total)]) + total


def sign_p2sh_input(wif: str, tx: dict, input_idx: int, redeem_hex: str) -> str:
    priv, _ = wif_to_privkey(wif)
    sk = SigningKey.from_string(priv, curve=SECP256k1)
    digest = legacy_sighash(tx, input_idx, redeem_hex)
    sig = sk.sign_digest(digest, sigencode=lambda r, s, order: der_sig_low_s(r, s))
    return (sig + bytes([SIGHASH_ALL])).hex()


def build_p2sh_signed_tx(tx: dict, input_idx: int, sig_hex: str, redeem_hex: str) -> str:
    tx2 = dict(tx)
    tx2["inputs"] = [dict(inp) for inp in tx["inputs"]]
    script_sig = push_data(bytes.fromhex(sig_hex)) + push_data(bytes.fromhex(redeem_hex))
    tx2["inputs"][input_idx]["scriptSig"] = script_sig.hex()
    return serialize_tx(tx2).hex()
