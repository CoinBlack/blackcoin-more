#!/usr/bin/env python3
"""Set up legacy-wallet CLTV, CSV (historical flawed), and 2-of-3 multisig P2SH test data."""
import argparse
import json
from blackmore_p2sh import (
    add_rpc_args,
    client_from_args,
    encode_script_num,
    p2sh_address,
    push_data,
)


def parse_lock_height(value: str) -> int:
    try:
        height = int(value)
    except ValueError as e:
        raise argparse.ArgumentTypeError(f"lock height must be an integer: {value!r}") from e
    if not 0 <= height <= 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("lock height must be between 0 and 4294967295")
    return height


def new_legacy_pubkey(rpc, label: str) -> tuple[str, str]:
    addr = rpc.wallet_call("getnewaddress", [label, "legacy"])
    info = rpc.wallet_call("getaddressinfo", [addr])
    if "pubkey" not in info:
        raise RuntimeError(f"getaddressinfo returned no pubkey for {addr}")
    return addr, info["pubkey"]


def build_cltv_redeem(pubkey: str, lock_height: int) -> bytes:
    # <lock_height> OP_CHECKLOCKTIMEVERIFY OP_DROP <pubkey> OP_CHECKSIG
    return encode_script_num(lock_height) + b"\xb1\x75" + push_data(bytes.fromhex(pubkey)) + b"\xac"


def build_legacy_csv_redeem(pubkey: str) -> bytes:
    # Historical flawed first attempt: non-minimal <0> encoded as 0x0100.
    # <0> OP_CHECKSEQUENCEVERIFY OP_DROP <pubkey> OP_CHECKSIG
    return b"\x01\x00\xb2\x75" + push_data(bytes.fromhex(pubkey)) + b"\xac"


def build_multisig_redeem(pubkeys: list[str]) -> bytes:
    # 2 <pk1> <pk2> <pk3> 3 OP_CHECKMULTISIG
    return b"\x52" + b"".join(push_data(bytes.fromhex(pk)) for pk in pubkeys) + b"\x53\xae"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    add_rpc_args(parser)
    parser.add_argument("--lock-height", type=parse_lock_height, default=5900000, help="CLTV lock height (default: 5900000)")
    parser.add_argument("--label", default="scripttest", help="Address book label prefix (default: scripttest)")
    parser.add_argument("--out", default="/tmp/blackmore_scripttest_legacy_setup.json", help="Output setup JSON path")
    args = parser.parse_args()

    rpc = client_from_args(args)
    mainnet = rpc.is_mainnet()

    cltv_addr, cltv_pubkey = new_legacy_pubkey(rpc, f"{args.label}_cltv")
    csv_addr, csv_pubkey = new_legacy_pubkey(rpc, f"{args.label}_csv")
    multisig_addrs = []
    multisig_pubkeys = []
    for i in range(3):
        addr, pubkey = new_legacy_pubkey(rpc, f"{args.label}_ms{i + 1}")
        multisig_addrs.append(addr)
        multisig_pubkeys.append(pubkey)

    cltv_redeem = build_cltv_redeem(cltv_pubkey, args.lock_height)
    csv_redeem = build_legacy_csv_redeem(csv_pubkey)
    multisig_redeem = build_multisig_redeem(multisig_pubkeys)

    scripts = [
        ("cltv", cltv_redeem),
        ("csv", csv_redeem),
        ("multisig", multisig_redeem),
    ]
    p2sh_addresses = {}
    for name, redeem in scripts:
        redeem_hex = redeem.hex()
        p2sh = p2sh_address(redeem_hex, mainnet=mainnet)
        decoded = rpc.call("decodescript", [redeem_hex])
        if decoded.get("p2sh") != p2sh:
            raise RuntimeError(f"{name} P2SH mismatch: computed {p2sh}, decodescript {decoded.get('p2sh')}")
        p2sh_addresses[name] = p2sh
        rpc.wallet_call("importaddress", [p2sh, f"{args.label}_{name}", False])

    output = {
        "wallet": args.wallet,
        "node": rpc.url + "/",
        "cltv": {
            "lock_height": args.lock_height,
            "pubkey": cltv_pubkey,
            "pubkey_address": cltv_addr,
            "redeem_script_hex": cltv_redeem.hex(),
            "p2sh_address": p2sh_addresses["cltv"],
        },
        "csv": {
            "delay": 0,
            "pubkey": csv_pubkey,
            "pubkey_address": csv_addr,
            "redeem_script_hex": csv_redeem.hex(),
            "p2sh_address": p2sh_addresses["csv"],
        },
        "multisig": {
            "required": 2,
            "total": 3,
            "pubkeys": multisig_pubkeys,
            "pubkey_addresses": multisig_addrs,
            "redeem_script_hex": multisig_redeem.hex(),
            "p2sh_address": p2sh_addresses["multisig"],
        },
    }
    with open(args.out, "w") as f:
        json.dump(output, f, indent=2)

    print(f"Legacy script setup saved to {args.out}")
    print(f"  CLTV P2SH:     {p2sh_addresses['cltv']}")
    print(f"  CSV P2SH:      {p2sh_addresses['csv']} (historical non-minimal script; rejected by mempool policy)")
    print(f"  Multisig P2SH: {p2sh_addresses['multisig']}")
    print("Send 1 BLK to each P2SH address and wait for confirmation before spending.")


if __name__ == "__main__":
    main()
