#!/usr/bin/env python3
# Copyright (c) 2020-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test error messages for 'getaddressinfo' and 'validateaddress' RPC commands."""

from test_framework.segwit_addr import (
    Encoding,
    bech32_encode,
    convertbits,
    encode_segwit_address,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)


def blrt_address(version: int, program: bytes, encoding=None) -> str:
    if encoding is None:
        encoding = Encoding.BECH32 if version == 0 else Encoding.BECH32M
    data = [version] + convertbits(program, 8, 5)
    return bech32_encode(encoding, "blrt", data)


P2WPKH_PROGRAM = bytes.fromhex("751e76e8199196d454941c45d1b3a323f1433bd6")
P2WSH_PROGRAM = bytes.fromhex("1863143c14c5166804bd19203356da136c985678cd4d27a1b8c6329604903262")
TAPROOT_PROGRAM = bytes.fromhex("79be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798")

BASE58_VALID = 'mipcBbFg9gMiCh81Kj8tqqdgoZub1ZJRfn'
BASE58_INVALID_PREFIX = '17VZNX1SN5NtKa8UQFxwQbFeFc3iqRYhem'
BASE58_INVALID_CHECKSUM = 'mipcBbFg9gMiCh81Kj8tqqdgoZub1ZJJfn'
BASE58_INVALID_LENGTH = '2VKf7XKMrp4bVNVmuRbyCewkP8FhGLP2E54LHDPakr9Sq5mtU2'

INVALID_ADDRESS = 'asfah14i8fajz0123f'
INVALID_ADDRESS_2 = '1q049ldschfnwystcqnsvyfpj23mpsg3jcedq9xv'


class InvalidAddressErrorMessageTest(BitcoinTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1

    def check_valid(self, addr):
        info = self.nodes[0].validateaddress(addr)
        assert info['isvalid']
        assert 'error' not in info
        assert 'error_locations' not in info

    def check_invalid(self, addr, error_str, error_locations):
        res = self.nodes[0].validateaddress(addr)
        assert not res['isvalid']
        assert_equal(res['error'], error_str)
        assert_equal(res['error_locations'], error_locations)

    def test_validateaddress(self):
        valid_v0 = encode_segwit_address("blrt", 0, P2WPKH_PROGRAM)
        valid_v0_wsh = encode_segwit_address("blrt", 0, P2WSH_PROGRAM)
        valid_v1 = encode_segwit_address("blrt", 1, TAPROOT_PROGRAM)

        # Invalid Bech32/Bech32m
        self.check_invalid(
            blrt_address(16, bytes([0x11]) * 41),
            "Unsupported Bech32 witness version 16 (only v0 and v1 are supported)",
            [],
        )
        self.check_invalid(
            blrt_address(14, bytes([0x42]) * 32),
            "Unsupported Bech32 witness version 14 (only v0 and v1 are supported)",
            [],
        )
        self.check_invalid(
            blrt_address(1, bytes([0x42]) * 2),
            "Invalid Bech32 v1 address program size (2 bytes), expected 32",
            [],
        )
        self.check_invalid(
            blrt_address(1, bytes([0x42]) * 40),
            "Invalid Bech32 v1 address program size (40 bytes), expected 32",
            [],
        )
        self.check_invalid(
            blrt_address(0, bytes([0x11]) * 21),
            "Invalid Bech32 v0 address program size (21 bytes), per BIP141",
            [],
        )
        self.check_invalid(
            blrt_address(0, P2WPKH_PROGRAM, Encoding.BECH32M),
            "Version 0 witness address must use Bech32 checksum",
            [],
        )
        self.check_invalid(
            blrt_address(1, TAPROOT_PROGRAM, Encoding.BECH32),
            "Version 1+ witness address must use Bech32m checksum",
            [],
        )
        self.check_invalid(
            bech32_encode(Encoding.BECH32M, "blrt", [17] + convertbits(TAPROOT_PROGRAM, 8, 5)),
            "Invalid Bech32 address witness version",
            [],
        )
        self.check_invalid(
            encode_segwit_address("blk", 1, TAPROOT_PROGRAM),
            "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",
            [],
        )

        # Error locating cases
        too_long = "blrt1" + "q" * 100
        self.check_invalid(too_long, "Bech32 string too long", list(range(90, len(too_long))))
        bad_checksum = valid_v0[:-1] + ("q" if valid_v0[-1] != "q" else "p")
        self.check_invalid(bad_checksum, "Invalid Bech32 checksum", [len(valid_v0) - 1])
        mixed_case = valid_v0[:5] + valid_v0[5].upper() + valid_v0[6:]
        self.check_invalid(mixed_case, "Invalid character or mixed case", [5])
        no_separator = "blrtq049ldschfnwystcqnsvyfpj23mpsg3jcedq9xv"
        self.check_invalid(no_separator, "Missing separator", [])
        invalid_char = valid_v0[:6] + "o" + valid_v0[7:]
        self.check_invalid(invalid_char, "Invalid Base 32 character", [6])
        one_error = valid_v0[:-2] + valid_v0[-1] + valid_v0[-2]
        self.check_invalid(one_error, "Invalid Bech32 checksum", [len(valid_v0) - 2, len(valid_v0) - 1])

        # Valid Bech32/Bech32m
        self.check_valid(valid_v0)
        self.check_valid(valid_v0.upper())
        self.check_valid(valid_v0_wsh)
        self.check_valid(valid_v1)

        # Invalid Base58
        self.check_invalid(BASE58_INVALID_PREFIX, 'Invalid or unsupported Base58-encoded address.', [])
        self.check_invalid(BASE58_INVALID_CHECKSUM, 'Invalid checksum or length of Base58 address (P2PKH or P2SH)', [])
        self.check_invalid(BASE58_INVALID_LENGTH, 'Invalid checksum or length of Base58 address (P2PKH or P2SH)', [])

        # Valid Base58
        self.check_valid(BASE58_VALID)

        # Invalid address format
        self.check_invalid(INVALID_ADDRESS, 'Invalid or unsupported Segwit (Bech32) or Base58 encoding.', [])
        self.check_invalid(INVALID_ADDRESS_2, 'Invalid or unsupported Segwit (Bech32) or Base58 encoding.', [])

        node = self.nodes[0]

        # Missing arg returns the help text
        assert_raises_rpc_error(-1, "Return information about the given blackcoin address.", node.validateaddress)
        # Explicit None is not allowed for required parameters
        assert_raises_rpc_error(-3, "JSON value of type null is not of expected type string", node.validateaddress, None)

    def test_getaddressinfo(self):
        node = self.nodes[0]

        v14_addr = blrt_address(14, bytes([0x42]) * 32)
        v1_bad_size = blrt_address(1, bytes([0x42]) * 2)
        assert_raises_rpc_error(-5, "Unsupported Bech32 witness version 14 (only v0 and v1 are supported)", node.getaddressinfo, v14_addr)
        assert_raises_rpc_error(-5, "Invalid Bech32 v1 address program size (2 bytes), expected 32", node.getaddressinfo, v1_bad_size)
        assert_raises_rpc_error(-5, "Invalid or unsupported Segwit (Bech32) or Base58 encoding.", node.getaddressinfo, INVALID_ADDRESS)
        assert_raises_rpc_error(-5, "Invalid or unsupported Base58-encoded address.", node.getaddressinfo, BASE58_INVALID_PREFIX)
        assert_equal(False, node.getaddressinfo(encode_segwit_address("blrt", 0, P2WPKH_PROGRAM))["isscript"])

    def run_test(self):
        self.test_validateaddress()

        if self.is_wallet_compiled():
            self.init_wallet(node=0)
            self.test_getaddressinfo()


if __name__ == '__main__':
    InvalidAddressErrorMessageTest(__file__).main()
