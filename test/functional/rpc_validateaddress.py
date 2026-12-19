#!/usr/bin/env python3
# Copyright (c) 2023 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test validateaddress for main chain"""

from test_framework.address import byte_to_base58
from test_framework.segwit_addr import (
    Encoding,
    bech32_encode,
    convertbits,
    encode_segwit_address,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal


def blk_address(version: int, program: bytes, encoding=None) -> str:
    if encoding is None:
        encoding = Encoding.BECH32 if version == 0 else Encoding.BECH32M
    data = [version] + convertbits(program, 8, 5)
    return bech32_encode(encoding, "blk", data)


class ValidateAddressMainTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.chain = ""  # main
        self.num_nodes = 1

    def check_valid(self, addr, spk):
        info = self.nodes[0].validateaddress(addr)
        assert_equal(info["isvalid"], True)
        assert_equal(info["scriptPubKey"], spk)
        assert "error" not in info
        assert "error_locations" not in info

    def check_invalid(self, addr, error_str, error_locations):
        res = self.nodes[0].validateaddress(addr)
        assert_equal(res["isvalid"], False)
        assert_equal(res["error"], error_str)
        assert_equal(res["error_locations"], error_locations)

    def test_validateaddress(self):
        # Valid Bech32m (Taproot), Bech32 (P2WPKH/P2WSH), and Base58 addresses
        taproot_program = bytes.fromhex("79be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798")
        p2wpkh_program = bytes.fromhex("751e76e8199196d454941c45d1b3a323f1433bd6")
        p2wsh_program = bytes.fromhex("1863143c14c5166804bd19203356da136c985678cd4d27a1b8c6329604903262")
        self.check_valid(encode_segwit_address("blk", 1, taproot_program), "5120" + taproot_program.hex())
        self.check_valid(encode_segwit_address("blk", 0, p2wpkh_program).upper(), "0014" + p2wpkh_program.hex())
        self.check_valid(encode_segwit_address("blk", 0, p2wsh_program), "0020" + p2wsh_program.hex())

        pkh_hash = bytes.fromhex("751e76e8199196d454941c45d1b3a323f1433bd6")
        sh_hash = bytes.fromhex("1863143c14c5166804bd19203356da136c985678")
        self.check_valid(byte_to_base58(pkh_hash, 25), "76a914" + pkh_hash.hex() + "88ac")
        self.check_valid(byte_to_base58(sh_hash, 85), "a914" + sh_hash.hex() + "87")

        # Unsupported witness versions (v2-v16, including QQfork v14-v16)
        for version, program in [
            (2, bytes([0x42]) * 32),
            (14, bytes([0x42]) * 32),
            (15, bytes([0x42]) * 32),
            (16, bytes([0x42]) * 40),
        ]:
            self.check_invalid(
                blk_address(version, program),
                f"Unsupported Bech32 witness version {version} (only v0 and v1 are supported)",
                [],
            )

        # Non-32-byte v1 programs (including P2A and 40-byte v1)
        self.check_invalid(
            blk_address(1, bytes.fromhex("4e73")),
            "Invalid Bech32 v1 address program size (2 bytes), expected 32",
            [],
        )
        self.check_invalid(
            blk_address(1, bytes([0xaa]) * 40),
            "Invalid Bech32 v1 address program size (40 bytes), expected 32",
            [],
        )

        # Invalid Bech32/Bech32m formats and checksums
        self.check_invalid(
            blk_address(0, bytes([0x11]) * 16),
            "Invalid Bech32 v0 address program size (16 bytes), per BIP141",
            [],
        )
        self.check_invalid(
            blk_address(0, p2wpkh_program, Encoding.BECH32M),
            "Version 0 witness address must use Bech32 checksum",
            [],
        )
        self.check_invalid(
            blk_address(1, taproot_program, Encoding.BECH32),
            "Version 1+ witness address must use Bech32m checksum",
            [],
        )
        v17_data = [17] + convertbits(taproot_program, 8, 5)
        self.check_invalid(
            bech32_encode(Encoding.BECH32M, "blk", v17_data),
            "Invalid Bech32 address witness version",
            [],
        )
        self.check_invalid(
            encode_segwit_address("tblk", 0, p2wpkh_program),
            "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",
            [],
        )
        valid_v0 = encode_segwit_address("blk", 0, p2wpkh_program)
        bad_checksum_bech32 = valid_v0[:-1] + ("q" if valid_v0[-1] != "q" else "p")
        self.check_invalid(
            bad_checksum_bech32,
            "Invalid Bech32 checksum",
            [len(valid_v0) - 1],
        )
        self.check_invalid(
            bech32_encode(Encoding.BECH32, "blk", []),
            "Empty Bech32 data section",
            [],
        )
        padding_data = [1] + convertbits(taproot_program, 8, 5)
        padding_data[-1] ^= 1
        self.check_invalid(
            bech32_encode(Encoding.BECH32M, "blk", padding_data),
            "Invalid padding in Bech32 data section",
            [],
        )
        invalid_char = valid_v0[:6] + "o" + valid_v0[7:]
        self.check_invalid(
            invalid_char,
            "Invalid Base 32 character",
            [6],
        )
        mixed_case = valid_v0[:5] + valid_v0[5].upper() + valid_v0[6:]
        self.check_invalid(
            mixed_case,
            "Invalid character or mixed case",
            [5],
        )
        no_separator = valid_v0[:3] + "q" + valid_v0[4:]
        self.check_invalid(
            no_separator,
            "Missing separator",
            [],
        )
        self.check_invalid(
            blk_address(1, bytes([0x42])),
            "Invalid Bech32 v1 address program size (1 byte), expected 32",
            [],
        )
        self.check_invalid(
            blk_address(1, bytes([0x42]) * 41),
            "Invalid Bech32 v1 address program size (41 bytes), expected 32",
            [],
        )

        # Blackcoin mainnet Base58 addresses whose [bB]L[kK] prefix collides with blk HRP
        self.check_valid(
            "bLkzP6W2Lrv9kMP5JdG7WRrPo52AMvYdWi",
            "a91458143897566fdb5f2e7c67cff03244970d47d0be87",
        )
        self.check_valid(
            "BLKZnbdxRAZCUtoPcVjZ6Q8RuS1XSKQtu9",
            "76a914ae163346fb3dc882322cb33174e2a73acf6caee388ac",
        )

        # Invalid Base58 addresses
        self.check_invalid(byte_to_base58(pkh_hash, 111), "Invalid or unsupported Base58-encoded address.", [])
        bad_checksum = byte_to_base58(pkh_hash, 25)[:-1] + "p"
        self.check_invalid(bad_checksum, "Invalid checksum or length of Base58 address (P2PKH or P2SH)", [])

    def run_test(self):
        self.test_validateaddress()


if __name__ == '__main__':
    ValidateAddressMainTest(__file__).main()
