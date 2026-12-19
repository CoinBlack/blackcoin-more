#!/usr/bin/env python3
"""Set up a minimal-encoding CSV P2SH test address on Blackcoin More (mainnet/testnet/regtest)."""
import argparse
import json
from blackmore_p2sh import (
    MAX_CSV_BLOCK_DELAY,
    add_rpc_args,
    client_from_args,
    encode_script_num,
    p2sh_address,
    push_data,
    validate_csv_block_delay,
)


def parse_block_delay(value: str) -> int:
    try:
        delay = int(value)
    except ValueError as e:
        raise argparse.ArgumentTypeError(f"delay must be an integer: {value!r}") from e
    try:
        return validate_csv_block_delay(delay)
    except ValueError as e:
        raise argparse.ArgumentTypeError(str(e)) from e


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_rpc_args(parser)
    parser.add_argument(
        "--delay",
        type=parse_block_delay,
        default=1,
        help=f"Relative CSV block delay, 0..{MAX_CSV_BLOCK_DELAY} (default: 1)",
    )
    parser.add_argument("--label", default="csv_correct", help="Address book label (default: csv_correct)")
    parser.add_argument("--out", default="/tmp/blackmore_csv_correct_setup.json", help="Output setup JSON path")
    args = parser.parse_args()

    rpc = client_from_args(args)
    mainnet = rpc.is_mainnet()

    print("Generating fresh legacy key for CSV test...")
    addr = rpc.wallet_call("getnewaddress", [args.label, "legacy"])
    info = rpc.wallet_call("getaddressinfo", [addr])
    pubkey = info["pubkey"]
    print(f"  pubkey address: {addr}")
    print(f"  pubkey:         {pubkey}")

    # <delay> OP_CHECKSEQUENCEVERIFY (0xb2) OP_DROP (0x75) <pubkey> OP_CHECKSIG (0xac)
    redeem_bytes = encode_script_num(args.delay) + b"\xb2\x75" + push_data(bytes.fromhex(pubkey)) + b"\xac"
    redeem_hex = redeem_bytes.hex()
    print(f"\nCSV redeem script: {redeem_hex}")

    dec = rpc.call("decodescript", [redeem_hex])
    print(f"Decoded asm:       {dec['asm']}")

    p2sh = p2sh_address(redeem_hex, mainnet=mainnet)
    assert p2sh == dec["p2sh"], f"Computed P2SH {p2sh} != decodescript {dec['p2sh']}"
    print(f"P2SH funding addr: {p2sh} ({'mainnet' if mainnet else 'testnet/regtest'})")

    rpc.wallet_call("importaddress", [p2sh, args.label, False])
    print("Imported as watch-only.")

    wait_confs = max(1, args.delay)
    output = {
        "wallet": args.wallet,
        "node": rpc.url + "/",
        "csv_correct": {
            "delay": args.delay,
            "pubkey": pubkey,
            "pubkey_address": addr,
            "redeem_script_hex": redeem_hex,
            "p2sh_address": p2sh,
            "note": f"Minimal Script encoding for delay={args.delay}. Spend with nSequence={args.delay} after at least {wait_confs} confirmation(s).",
        },
    }
    with open(args.out, "w") as f:
        json.dump(output, f, indent=2)

    print(f"\nSetup saved to {args.out}")
    print(f"Fund {p2sh}, wait at least {wait_confs} confirmation(s), then run spend_csv_correct.py.")


if __name__ == "__main__":
    main()
