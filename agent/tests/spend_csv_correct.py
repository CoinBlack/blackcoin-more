#!/usr/bin/env python3
"""Spend a minimal-encoding CSV P2SH test output (dry-run via testmempoolaccept unless --broadcast)."""
import argparse
import json
import sys
from blackmore_p2sh import (
    add_rpc_args,
    build_p2sh_signed_tx,
    client_from_args,
    parse_tx,
    sign_p2sh_input,
    validate_csv_block_delay,
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_rpc_args(parser)
    parser.add_argument("--setup", default="/tmp/blackmore_csv_correct_setup.json", help="Setup JSON from csv_correct_setup.py")
    parser.add_argument("--txid", required=True, help="Funding transaction ID")
    parser.add_argument("--vout", type=int, required=True, help="Funding output index")
    parser.add_argument("--return-addr", required=True, help="Destination address for returned funds")
    parser.add_argument("--amount", type=float, default=0.999, help="Output amount in BLK (default: 0.999)")
    parser.add_argument("--fee", type=float, default=0.001, help="Fee metadata in BLK (default: 0.001)")
    parser.add_argument("--sequence", type=int, default=None, help="Input nSequence (default: delay from setup JSON)")
    parser.add_argument("--broadcast", action="store_true", help="Broadcast via sendrawtransaction after testmempoolaccept passes")
    parser.add_argument("--out", default="/tmp/blackmore_csv_correct_result.json", help="Output result JSON path")
    args = parser.parse_args()

    rpc = client_from_args(args)
    with open(args.setup) as f:
        setup = json.load(f)

    cfg = setup["csv_correct"]
    redeem = cfg["redeem_script_hex"]
    pubkey_addr = cfg["pubkey_address"]
    try:
        sequence = validate_csv_block_delay(cfg["delay"] if args.sequence is None else args.sequence)
    except ValueError as e:
        parser.error(str(e))
    wif = rpc.wallet_call("dumpprivkey", [pubkey_addr])

    print(f"CSV redeem script: {redeem}")
    print(f"Funding UTXO:      {args.txid}:{args.vout} (nSequence={sequence})")

    raw = rpc.wallet_call(
        "createrawtransaction",
        [[{"txid": args.txid, "vout": args.vout, "sequence": sequence}], [{args.return_addr: args.amount}], 0],
    )
    tx = parse_tx(raw)
    sig_hex = sign_p2sh_input(wif, tx, 0, redeem)
    signed = build_p2sh_signed_tx(tx, 0, sig_hex, redeem)
    print(f"Signed tx:         {signed}")

    test = rpc.call("testmempoolaccept", [[signed]])
    print(f"\nMempool accept: {test[0]['allowed']}")
    if not test[0]["allowed"]:
        print(f"  reject-reason: {test[0].get('reject-reason', 'unknown')}")
        sys.exit(1)
    print(f"  vsize: {test[0]['vsize']}, fees: {test[0]['fees']}")

    txid = None
    if args.broadcast:
        print("\nBroadcasting...")
        txid = rpc.call("sendrawtransaction", [signed])
        print(f"Broadcast txid: {txid}")
    else:
        print("\nDry run only (pass --broadcast to call sendrawtransaction).")

    result = {
        "funding_txid": args.txid,
        "funding_vout": args.vout,
        "spending_txid": txid,
        "spending_hex": signed,
        "redeem_script": redeem,
        "nSequence": sequence,
        "fee": args.fee,
        "return_address": args.return_addr,
    }
    with open(args.out, "w") as f:
        json.dump(result, f, indent=2)
    print(f"Result saved to {args.out}")


if __name__ == "__main__":
    main()
