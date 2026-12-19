#!/usr/bin/env python3
"""Compare sendrawtransaction / testmempoolaccept behavior for a CSV spend across two nodes (e.g. v26.2 vs v28.4)."""
import argparse
import json
import os
from blackmore_p2sh import (
    RPCClient,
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
    parser.add_argument("--peer-rpc-url", default=os.environ.get("PEER_RPC_URL", ""), help="Second node RPC URL (e.g. v26.2)")
    parser.add_argument("--peer-rpc-user", default=os.environ.get("PEER_RPC_USER", ""), help="Second node RPC user (defaults to --rpc-user)")
    parser.add_argument("--peer-rpc-pass", default=os.environ.get("PEER_RPC_PASS", ""), help="Second node RPC pass (defaults to --rpc-pass)")
    parser.add_argument("--setup", default="/tmp/blackmore_scripttest_legacy_setup.json", help="Setup JSON path")
    parser.add_argument("--txid", required=True, help="CSV funding txid")
    parser.add_argument("--vout", type=int, default=0, help="CSV funding vout (default: 0)")
    parser.add_argument("--return-addr", required=True, help="Destination address for returned funds")
    parser.add_argument("--amount", type=float, default=0.999, help="Output amount in BLK (default: 0.999)")
    parser.add_argument("--sequence", type=int, default=0, help="Input nSequence (default: 0)")
    parser.add_argument("--broadcast", action="store_true", help="Call sendrawtransaction instead of dry-run testmempoolaccept")
    args = parser.parse_args()

    node1 = client_from_args(args)
    nodes = [("primary", node1)]
    if args.peer_rpc_url:
        nodes.append((
            "peer",
            RPCClient(
                args.peer_rpc_url,
                args.peer_rpc_user or args.rpc_user,
                args.peer_rpc_pass or args.rpc_pass,
            ),
        ))

    with open(args.setup) as f:
        setup = json.load(f)

    csv_cfg = csv_config_from_setup(setup)
    csv_wif = node1.wallet_call("dumpprivkey", [csv_cfg["pubkey_address"]])
    csv_redeem = csv_cfg["redeem_script_hex"]

    raw = node1.wallet_call(
        "createrawtransaction",
        [[{"txid": args.txid, "vout": args.vout, "sequence": args.sequence}], [{args.return_addr: args.amount}], 0],
    )
    tx = parse_tx(raw)
    sig = sign_p2sh_input(csv_wif, tx, 0, csv_redeem)
    signed = build_p2sh_signed_tx(tx, 0, sig, csv_redeem)
    print(f"CSV signed tx: {signed}")

    method = "sendrawtransaction" if args.broadcast else "testmempoolaccept"
    params = [signed] if args.broadcast else [[signed]]
    for label, client in nodes:
        print(f"\nTrying {method} on {label} ({client.url})...")
        try:
            res = client.call(method, params)
            print(f"  result: {res}")
        except Exception as e:
            print(f"  rejected: {e}")


if __name__ == "__main__":
    main()
