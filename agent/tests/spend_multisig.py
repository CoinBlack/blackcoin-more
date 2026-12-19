#!/usr/bin/env python3
"""Spend a legacy 2-of-3 multisig P2SH output using signrawtransactionwithkey."""
import argparse
import json
import sys
from blackmore_p2sh import (
    add_rpc_args,
    client_from_args,
    p2sh_script_pubkey,
)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    add_rpc_args(parser)
    parser.add_argument("--setup", default="/tmp/blackmore_scripttest_legacy_setup.json", help="Setup JSON path")
    parser.add_argument("--txid", required=True, help="Funding transaction ID")
    parser.add_argument("--vout", type=int, required=True, help="Funding output index")
    parser.add_argument("--return-addr", required=True, help="Destination address for returned funds")
    parser.add_argument("--amount", type=float, default=0.999, help="Output amount in BLK (default: 0.999)")
    parser.add_argument("--input-amount", type=float, default=1.0, help="Funding output amount in BLK for prevtx metadata (default: 1.0)")
    parser.add_argument("--broadcast", action="store_true", help="Broadcast via sendrawtransaction after testmempoolaccept passes")
    args = parser.parse_args()

    rpc = client_from_args(args)
    with open(args.setup) as f:
        setup = json.load(f)
    multisig = setup["multisig"]
    redeem = multisig["redeem_script_hex"]
    wif_keys = [rpc.wallet_call("dumpprivkey", [addr]) for addr in multisig["pubkey_addresses"]]

    raw = rpc.wallet_call(
        "createrawtransaction",
        [[{"txid": args.txid, "vout": args.vout}], [{args.return_addr: args.amount}]],
    )
    prevtx = {
        "txid": args.txid,
        "vout": args.vout,
        "scriptPubKey": p2sh_script_pubkey(redeem),
        "redeemScript": redeem,
        "amount": args.input_amount,
    }
    signed_result = rpc.wallet_call("signrawtransactionwithkey", [raw, wif_keys, [prevtx]])
    if not signed_result.get("complete"):
        raise RuntimeError(f"signrawtransactionwithkey did not complete: {signed_result}")
    signed_hex = signed_result["hex"]
    print(f"Signed tx: {signed_hex}")

    test = rpc.call("testmempoolaccept", [[signed_hex]])
    print(f"Mempool accept: {test[0]['allowed']}")
    if not test[0]["allowed"]:
        print(f"  reject-reason: {test[0].get('reject-reason', 'unknown')}")
        sys.exit(1)
    print(f"  vsize: {test[0]['vsize']}, fees: {test[0]['fees']}")

    if args.broadcast:
        txid = rpc.call("sendrawtransaction", [signed_hex])
        print(f"Broadcast txid: {txid}")
    else:
        print("Dry run only (pass --broadcast to call sendrawtransaction).")


if __name__ == "__main__":
    main()
