#!/usr/bin/env python3
"""Test multiple nSequence values for a CSV P2SH spend via testmempoolaccept."""
import argparse
import json
from blackmore_p2sh import (
    add_rpc_args,
    build_p2sh_signed_tx,
    client_from_args,
    csv_config_from_setup,
    parse_tx,
    sign_p2sh_input,
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_rpc_args(parser)
    parser.add_argument("--setup", default="/tmp/blackmore_scripttest_legacy_setup.json", help="Setup JSON path")
    parser.add_argument("--txid", required=True, help="CSV funding txid")
    parser.add_argument("--vout", type=int, default=0, help="CSV funding vout (default: 0)")
    parser.add_argument("--return-addr", required=True, help="Destination address for returned funds")
    parser.add_argument("--amount", type=float, default=0.999, help="Output amount in BLK (default: 0.999)")
    parser.add_argument("--out", default="/tmp/csv_final_tx.txt", help="Path to write first passing tx hex")
    args = parser.parse_args()

    rpc = client_from_args(args)
    with open(args.setup) as f:
        setup = json.load(f)

    csv_cfg = csv_config_from_setup(setup)
    csv_wif = rpc.wallet_call("dumpprivkey", [csv_cfg["pubkey_address"]])
    csv_redeem = csv_cfg["redeem_script_hex"]

    for seq_label, seq in [
        ("0", 0),
        ("1", 1),
        ("0x40000001", 0x40000001),
        ("0x40000000", 0x40000000),
        ("0x00010000", 0x00010000),
    ]:
        raw = rpc.wallet_call(
            "createrawtransaction",
            [[{"txid": args.txid, "vout": args.vout, "sequence": seq}], [{args.return_addr: args.amount}], 0],
        )
        tx = parse_tx(raw)
        sig = sign_p2sh_input(csv_wif, tx, 0, csv_redeem)
        signed = build_p2sh_signed_tx(tx, 0, sig, csv_redeem)
        test = rpc.call("testmempoolaccept", [[signed]])
        print(f"nSequence={seq_label} ({seq}): allowed={test[0]['allowed']} reason={test[0].get('reject-reason', '')}")
        if test[0]["allowed"]:
            print(f"  SIGNED TX: {signed}")
            with open(args.out, "w") as f:
                f.write(signed)
            break


if __name__ == "__main__":
    main()
