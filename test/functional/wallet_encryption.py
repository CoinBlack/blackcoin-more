#!/usr/bin/env python3
# Copyright (c) 2016-2022 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test Wallet encryption"""

import threading
import time

from test_framework.authproxy import JSONRPCException
from test_framework.blocktools import COINBASE_MATURITY
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_raises_rpc_error,
    assert_equal,
    get_rpc_proxy,
)
from test_framework.wallet_util import WalletUnlock


class WalletEncryptionTest(BitcoinTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        passphrase = "WalletPassphrase"
        passphrase2 = "SecondWalletPassphrase"

        # Make sure the wallet isn't encrypted first
        msg = "test message"
        address = self.nodes[0].getnewaddress(address_type='legacy')
        sig = self.nodes[0].signmessage(address, msg)
        assert self.nodes[0].verifymessage(address, sig, msg)
        assert_raises_rpc_error(-15, "Error: running with an unencrypted wallet, but walletpassphrase was called", self.nodes[0].walletpassphrase, 'ff', 1)
        assert_raises_rpc_error(-15, "Error: running with an unencrypted wallet, but walletpassphrasechange was called.", self.nodes[0].walletpassphrasechange, 'ff', 'ff')

        # Encrypt the wallet
        assert_raises_rpc_error(-8, "passphrase cannot be empty", self.nodes[0].encryptwallet, '')
        self.nodes[0].encryptwallet(passphrase)

        # Test that the wallet is encrypted
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase with walletpassphrase first", self.nodes[0].signmessage, address, msg)
        assert_raises_rpc_error(-15, "Error: running with an encrypted wallet, but encryptwallet was called.", self.nodes[0].encryptwallet, 'ff')
        assert_raises_rpc_error(-8, "passphrase cannot be empty", self.nodes[0].walletpassphrase, '', 1)
        assert_raises_rpc_error(-8, "passphrase cannot be empty", self.nodes[0].walletpassphrasechange, '', 'ff')

        # Check that walletpassphrase works
        self.nodes[0].walletpassphrase(passphrase, 2)
        sig = self.nodes[0].signmessage(address, msg)
        assert self.nodes[0].verifymessage(address, sig, msg)

        # Check that the timeout is right
        time.sleep(3)
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase with walletpassphrase first", self.nodes[0].signmessage, address, msg)

        # Test wrong passphrase
        assert_raises_rpc_error(-14, "wallet passphrase entered was incorrect", self.nodes[0].walletpassphrase, passphrase + "wrong", 10)

        # Test walletlock
        with WalletUnlock(self.nodes[0], passphrase):
            sig = self.nodes[0].signmessage(address, msg)
            assert self.nodes[0].verifymessage(address, sig, msg)
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase with walletpassphrase first", self.nodes[0].signmessage, address, msg)

        # Test passphrase changes
        self.nodes[0].walletpassphrasechange(passphrase, passphrase2)
        assert_raises_rpc_error(-14, "wallet passphrase entered was incorrect", self.nodes[0].walletpassphrase, passphrase, 10)
        with WalletUnlock(self.nodes[0], passphrase2):
            sig = self.nodes[0].signmessage(address, msg)
            assert self.nodes[0].verifymessage(address, sig, msg)

        # Test timeout bounds
        assert_raises_rpc_error(-8, "Timeout cannot be negative.", self.nodes[0].walletpassphrase, passphrase2, -10)

        self.log.info('Check a timeout less than the limit')
        MAX_VALUE = 100000000
        now = int(time.time())
        self.nodes[0].setmocktime(now)
        expected_time = now + MAX_VALUE - 600
        self.nodes[0].walletpassphrase(passphrase2, MAX_VALUE - 600)
        actual_time = self.nodes[0].getwalletinfo()['unlocked_until']
        assert_equal(actual_time, expected_time)

        self.log.info('Check a timeout greater than the limit')
        expected_time = now + MAX_VALUE
        self.nodes[0].walletpassphrase(passphrase2, MAX_VALUE + 1000)
        actual_time = self.nodes[0].getwalletinfo()['unlocked_until']
        assert_equal(actual_time, expected_time)
        self.nodes[0].walletlock()

        # Test passphrase with null characters
        passphrase_with_nulls = "Phrase\0With\0Nulls"
        self.nodes[0].walletpassphrasechange(passphrase2, passphrase_with_nulls)
        # walletpassphrasechange should not stop at null characters
        assert_raises_rpc_error(-14, "wallet passphrase entered was incorrect", self.nodes[0].walletpassphrase, passphrase_with_nulls.partition("\0")[0], 10)
        with WalletUnlock(self.nodes[0], passphrase_with_nulls):
            sig = self.nodes[0].signmessage(address, msg)
            assert self.nodes[0].verifymessage(address, sig, msg)

        # Test staking-only unlock protections
        self.log.info('Test staking-only unlock protections')
        self.nodes[0].setmocktime(0)
        self.generatetoaddress(self.nodes[0], COINBASE_MATURITY + 1, address)
        dest = self.nodes[0].getnewaddress()

        self.nodes[0].walletpassphrase(passphrase_with_nulls, 600, True)
        assert_equal(self.nodes[0].getwalletinfo()['unlocked_staking_only'], True)

        # Direct PSBT spend RPCs must not sign/broadcast while unlocked for staking only
        assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", self.nodes[0].send, {dest: 1})
        assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", self.nodes[0].sendall, [dest])

        # Unsigned PSBT creation/filling (sign=false) must still work, while sign=true must fail
        psbt = self.nodes[0].walletcreatefundedpsbt([], [{dest: 1}])['psbt']
        assert_equal(self.nodes[0].walletprocesspsbt(psbt, False)['complete'], False)
        assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", self.nodes[0].walletprocesspsbt, psbt, True)
        if self.options.descriptors:
            assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", self.nodes[0].listdescriptors, True)
        else:
            assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", self.nodes[0].newkeypool)

        # Concurrent wrong-passphrase smoke test: failed unlocks must leave staking-only mode intact
        stop_event = threading.Event()
        race_errors = []

        def spam_wrong_passphrase():
            rpc = get_rpc_proxy(self.nodes[0].url, 0, timeout=600, coveragedir=self.nodes[0].coverage_dir)
            while not stop_event.is_set():
                try:
                    rpc.walletpassphrase("wrong", 60)
                    race_errors.append("wrong passphrase unexpectedly succeeded")
                except JSONRPCException as e:
                    if e.error["code"] != -14:
                        race_errors.append(f"unexpected error: {e}")

        spammer = threading.Thread(target=spam_wrong_passphrase)
        spammer.start()
        try:
            probe_rpc = get_rpc_proxy(self.nodes[0].url, 0, timeout=600, coveragedir=self.nodes[0].coverage_dir)
            for _ in range(20):
                assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", probe_rpc.walletprocesspsbt, psbt, True)
                if self.options.descriptors:
                    assert_raises_rpc_error(-13, "Wallet is unlocked for staking only", probe_rpc.listdescriptors, True)
        finally:
            stop_event.set()
            spammer.join()
        assert_equal(race_errors, [])
        assert_equal(self.nodes[0].getwalletinfo()['unlocked_staking_only'], True)

        # Explicit JSON null for stakingonly must be treated as false (full unlock)
        self.nodes[0].walletpassphrase(passphrase_with_nulls, 60, None)
        assert_equal(self.nodes[0].getwalletinfo()['unlocked_staking_only'], False)

        # Locking must not report stale unlocked_staking_only: true in getwalletinfo
        self.nodes[0].walletpassphrase(passphrase_with_nulls, 60, True)
        assert_equal(self.nodes[0].getwalletinfo()['unlocked_staking_only'], True)
        self.nodes[0].walletlock()
        assert_equal(self.nodes[0].getwalletinfo()['unlocked_staking_only'], False)

        # newkeypool on a locked legacy wallet must fail without wiping the keypool
        if not self.options.descriptors:
            kp_before = self.nodes[0].getwalletinfo()['keypoolsize']
            assert_raises_rpc_error(-13, "Please enter the wallet passphrase with walletpassphrase first", self.nodes[0].newkeypool)
            assert_equal(self.nodes[0].getwalletinfo()['keypoolsize'], kp_before)


if __name__ == '__main__':
    WalletEncryptionTest(__file__).main()
