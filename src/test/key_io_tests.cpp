// Copyright (c) 2011-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/data/key_io_invalid.json.h>
#include <test/data/key_io_valid.json.h>

#include <bech32.h>
#include <key.h>
#include <key_io.h>
#include <script/descriptor.h>
#include <script/script.h>
#include <script/signingprovider.h>
#include <test/util/json.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <univalue.h>

BOOST_FIXTURE_TEST_SUITE(key_io_tests, BasicTestingSetup)

// Goal: check that parsed keys match test payload
BOOST_AUTO_TEST_CASE(key_io_valid_parse)
{
    UniValue tests = read_json(json_tests::key_io_valid);
    CKey privkey;
    CTxDestination destination;
    SelectParams(ChainType::MAIN);

    for (unsigned int idx = 0; idx < tests.size(); idx++) {
        const UniValue& test = tests[idx];
        std::string strTest = test.write();
        if (test.size() < 3) { // Allow for extra stuff (useful for comments)
            BOOST_ERROR("Bad test: " << strTest);
            continue;
        }
        std::string exp_base58string = test[0].get_str();
        const std::vector<std::byte> exp_payload{ParseHex<std::byte>(test[1].get_str())};
        const UniValue &metadata = test[2].get_obj();
        bool isPrivkey = metadata.find_value("isPrivkey").get_bool();
        SelectParams(ChainTypeFromString(metadata.find_value("chain").get_str()).value());
        bool try_case_flip = metadata.find_value("tryCaseFlip").isNull() ? false : metadata.find_value("tryCaseFlip").get_bool();
        if (isPrivkey) {
            bool isCompressed = metadata.find_value("isCompressed").get_bool();
            // Must be valid private key
            privkey = DecodeSecret(exp_base58string);
            BOOST_CHECK_MESSAGE(privkey.IsValid(), "!IsValid:" + strTest);
            BOOST_CHECK_MESSAGE(privkey.IsCompressed() == isCompressed, "compressed mismatch:" + strTest);
            BOOST_CHECK_MESSAGE(Span{privkey} == Span{exp_payload}, "key mismatch:" + strTest);

            // Private key must be invalid public key
            destination = DecodeDestination(exp_base58string);
            BOOST_CHECK_MESSAGE(!IsValidDestination(destination), "IsValid privkey as pubkey:" + strTest);
        } else {
            // Must be valid public key
            destination = DecodeDestination(exp_base58string);
            CScript script = GetScriptForDestination(destination);
            BOOST_CHECK_MESSAGE(IsValidDestination(destination), "!IsValid:" + strTest);
            BOOST_CHECK_EQUAL(HexStr(script), HexStr(exp_payload));

            // Try flipped case version
            for (char& c : exp_base58string) {
                if (c >= 'a' && c <= 'z') {
                    c = (c - 'a') + 'A';
                } else if (c >= 'A' && c <= 'Z') {
                    c = (c - 'A') + 'a';
                }
            }
            destination = DecodeDestination(exp_base58string);
            BOOST_CHECK_MESSAGE(IsValidDestination(destination) == try_case_flip, "!IsValid case flipped:" + strTest);
            if (IsValidDestination(destination)) {
                script = GetScriptForDestination(destination);
                BOOST_CHECK_EQUAL(HexStr(script), HexStr(exp_payload));
            }

            // Public key must be invalid private key
            privkey = DecodeSecret(exp_base58string);
            BOOST_CHECK_MESSAGE(!privkey.IsValid(), "IsValid pubkey as privkey:" + strTest);
        }
    }
}

// Goal: check that generated keys match test vectors
BOOST_AUTO_TEST_CASE(key_io_valid_gen)
{
    UniValue tests = read_json(json_tests::key_io_valid);

    for (unsigned int idx = 0; idx < tests.size(); idx++) {
        const UniValue& test = tests[idx];
        std::string strTest = test.write();
        if (test.size() < 3) // Allow for extra stuff (useful for comments)
        {
            BOOST_ERROR("Bad test: " << strTest);
            continue;
        }
        std::string exp_base58string = test[0].get_str();
        std::vector<unsigned char> exp_payload = ParseHex(test[1].get_str());
        const UniValue &metadata = test[2].get_obj();
        bool isPrivkey = metadata.find_value("isPrivkey").get_bool();
        SelectParams(ChainTypeFromString(metadata.find_value("chain").get_str()).value());
        if (isPrivkey) {
            bool isCompressed = metadata.find_value("isCompressed").get_bool();
            CKey key;
            key.Set(exp_payload.begin(), exp_payload.end(), isCompressed);
            assert(key.IsValid());
            BOOST_CHECK_MESSAGE(EncodeSecret(key) == exp_base58string, "result mismatch: " + strTest);
        } else {
            CTxDestination dest;
            CScript exp_script(exp_payload.begin(), exp_payload.end());
            BOOST_CHECK(ExtractDestination(exp_script, dest));
            std::string address = EncodeDestination(dest);

            BOOST_CHECK_EQUAL(address, exp_base58string);
        }
    }

    SelectParams(ChainType::MAIN);
}


// Goal: check that base58 parsing code is robust against a variety of corrupted data
BOOST_AUTO_TEST_CASE(key_io_invalid)
{
    UniValue tests = read_json(json_tests::key_io_invalid); // Negative testcases
    CKey privkey;
    CTxDestination destination;

    for (unsigned int idx = 0; idx < tests.size(); idx++) {
        const UniValue& test = tests[idx];
        std::string strTest = test.write();
        if (test.size() < 1) // Allow for extra stuff (useful for comments)
        {
            BOOST_ERROR("Bad test: " << strTest);
            continue;
        }
        std::string exp_base58string = test[0].get_str();

        // must be invalid as public and as private key
        for (const auto& chain : {ChainType::MAIN, ChainType::TESTNET, ChainType::SIGNET, ChainType::REGTEST}) {
            SelectParams(chain);
            destination = DecodeDestination(exp_base58string);
            BOOST_CHECK_MESSAGE(!IsValidDestination(destination), "IsValid pubkey in mainnet:" + strTest);
            privkey = DecodeSecret(exp_base58string);
            BOOST_CHECK_MESSAGE(!privkey.IsValid(), "IsValid privkey in mainnet:" + strTest);
        }
    }
}

// Regression test for CoinBlack/blackcoin-more#55: valid mainnet Base58 P2PKH/P2SH
// addresses starting with [bB]L[kK] must not be misclassified as Bech32 ("blk" HRP),
// while valid BIP-173/BIP-350 Bech32/Bech32m addresses (blk1q/blk1p) continue to work.
BOOST_AUTO_TEST_CASE(key_io_base58_bech32_hrp_collision)
{
    SelectParams(ChainType::MAIN);

    // P2SH (version 85) starting with "bLk"
    const std::string p2sh_addr{"bLkzP6W2Lrv9kMP5JdG7WRrPo52AMvYdWi"};
    const CTxDestination p2sh_dest = DecodeDestination(p2sh_addr);
    BOOST_CHECK(IsValidDestination(p2sh_dest));
    BOOST_CHECK(std::holds_alternative<ScriptHash>(p2sh_dest));
    BOOST_CHECK_EQUAL(EncodeDestination(p2sh_dest), p2sh_addr);
    BOOST_CHECK_EQUAL(HexStr(GetScriptForDestination(p2sh_dest)), "a91458143897566fdb5f2e7c67cff03244970d47d0be87");

    // P2PKH (version 25) starting with "BLK"
    const std::string p2pkh_addr{"BLKZnbdxRAZCUtoPcVjZ6Q8RuS1XSKQtu9"};
    const CTxDestination p2pkh_dest = DecodeDestination(p2pkh_addr);
    BOOST_CHECK(IsValidDestination(p2pkh_dest));
    BOOST_CHECK(std::holds_alternative<PKHash>(p2pkh_dest));
    BOOST_CHECK_EQUAL(EncodeDestination(p2pkh_dest), p2pkh_addr);
    BOOST_CHECK_EQUAL(HexStr(GetScriptForDestination(p2pkh_dest)), "76a914ae163346fb3dc882322cb33174e2a73acf6caee388ac");

    // BIP-173 Bech32 v0 (blk1q / BLK1Q) and BIP-350 Bech32m v1 (blk1p / BLK1P) still work
    const WitnessV0KeyHash wv0{uint160{ParseHex("ae163346fb3dc882322cb33174e2a73acf6caee3")}};
    const std::string bech32_v0 = EncodeDestination(wv0);
    BOOST_CHECK(bech32_v0.rfind("blk1q", 0) == 0);
    BOOST_CHECK(DecodeDestination(bech32_v0) == CTxDestination{wv0});
    BOOST_CHECK(DecodeDestination(ToUpper(bech32_v0)) == CTxDestination{wv0});

    const WitnessV1Taproot wv1{XOnlyPubKey{uint256::ONE}};
    const std::string bech32m_v1 = EncodeDestination(wv1);
    BOOST_CHECK(bech32m_v1.rfind("blk1p", 0) == 0);
    BOOST_CHECK(DecodeDestination(bech32m_v1) == CTxDestination{wv1});
    BOOST_CHECK(DecodeDestination(ToUpper(bech32m_v1)) == CTxDestination{wv1});

    // Mixed-case Bech32 must still be rejected per BIP-173
    std::string mixed_v0 = bech32_v0;
    mixed_v0[0] = 'B';
    BOOST_CHECK(!IsValidDestination(DecodeDestination(mixed_v0)));
}

// blackcoin: verify DecodeDestination() rejects unknown witness versions (v2..v16) and
// non-32-byte v1 programs with clear errors, while EncodeDestination()/ExtractDestination()
// still display historical/on-chain unknown-witness scripts and InferDescriptor() falls back
// to a parseable raw(...) descriptor.
BOOST_AUTO_TEST_CASE(key_io_reject_unknown_witness_versions)
{
    SelectParams(ChainType::MAIN);

    // 1. Witness versions v2..v16 (including QQfork v14 blk1w..., v15 blk10..., v16 blk1s...)
    for (unsigned int ver : {2U, 3U, 14U, 15U, 16U}) {
        const std::vector<unsigned char> prog(32, static_cast<unsigned char>(ver));
        const WitnessUnknown wu{ver, prog};
        const CScript spk = GetScriptForDestination(wu);

        // ExtractDestination() + EncodeDestination() must still work for display
        CTxDestination extracted;
        BOOST_REQUIRE(ExtractDestination(spk, extracted));
        BOOST_CHECK(extracted == CTxDestination{wu});
        const std::string encoded = EncodeDestination(extracted);
        BOOST_REQUIRE(!encoded.empty());
        if (ver == 14U) BOOST_CHECK(encoded.rfind("blk1w", 0) == 0);
        if (ver == 15U) BOOST_CHECK(encoded.rfind("blk10", 0) == 0);
        if (ver == 16U) BOOST_CHECK(encoded.rfind("blk1s", 0) == 0);

        // DecodeDestination() must reject with clear version error and empty error_locations
        std::string err;
        std::vector<int> err_locs;
        const CTxDestination decoded = DecodeDestination(encoded, err, &err_locs);
        BOOST_CHECK(!IsValidDestination(decoded));
        BOOST_CHECK_EQUAL(err, strprintf("Unsupported Bech32 witness version %d (only v0 and v1 are supported)", ver));
        BOOST_CHECK(err_locs.empty());

        // InferDescriptor() must emit a parseable raw(...) descriptor rather than unparseable addr(...)
        FlatSigningProvider dummy_provider;
        auto inferred = InferDescriptor(spk, dummy_provider);
        BOOST_REQUIRE(inferred);
        const std::string desc_str = inferred->ToString();
        BOOST_CHECK(desc_str.rfind("raw(", 0) == 0);
        std::string parse_err;
        FlatSigningProvider parsed_provider;
        BOOST_CHECK(Parse(desc_str, parsed_provider, parse_err, /*require_checksum=*/true) != nullptr);
    }

    // 2. Non-32-byte v1 programs (2-byte P2A 51024e73, 40-byte v1)
    for (const std::vector<unsigned char>& prog : {std::vector<unsigned char>{0x4e, 0x73}, std::vector<unsigned char>(40, 0xaa)}) {
        const WitnessUnknown wu{1U, prog};
        const CScript spk = GetScriptForDestination(wu);

        CTxDestination extracted;
        BOOST_REQUIRE(ExtractDestination(spk, extracted));
        const std::string encoded = EncodeDestination(extracted);
        BOOST_REQUIRE(!encoded.empty());

        std::string err;
        std::vector<int> err_locs;
        BOOST_CHECK(!IsValidDestination(DecodeDestination(encoded, err, &err_locs)));
        BOOST_CHECK_EQUAL(err, strprintf("Invalid Bech32 v1 address program size (%d bytes), expected 32", prog.size()));
        BOOST_CHECK(err_locs.empty());

        FlatSigningProvider dummy_provider;
        auto inferred = InferDescriptor(spk, dummy_provider);
        BOOST_REQUIRE(inferred);
        const std::string desc_str = inferred->ToString();
        BOOST_CHECK(desc_str.rfind("raw(", 0) == 0);
        std::string parse_err;
        FlatSigningProvider parsed_provider;
        BOOST_CHECK(Parse(desc_str, parsed_provider, parse_err, /*require_checksum=*/true) != nullptr);
    }

    // 3. Witness version > 16 must retain existing invalid-version error
    {
        std::vector<unsigned char> data5 = {17}; // invalid witness version 17
        const std::vector<unsigned char> prog(20, 0x11);
        ConvertBits<8, 5, true>([&](unsigned char c) { data5.push_back(c); }, prog.begin(), prog.end());
        const std::string v17_addr = bech32::Encode(bech32::Encoding::BECH32M, "blk", data5);
        std::string err;
        std::vector<int> err_locs;
        BOOST_CHECK(!IsValidDestination(DecodeDestination(v17_addr, err, &err_locs)));
        BOOST_CHECK_EQUAL(err, "Invalid Bech32 address witness version");
        BOOST_CHECK(err_locs.empty());
    }

    // 4. Valid v0 P2WPKH / P2WSH and v1 32-byte Taproot still decode cleanly
    const WitnessV0KeyHash wv0_pkh{uint160{ParseHex("ae163346fb3dc882322cb33174e2a73acf6caee3")}};
    const WitnessV0ScriptHash wv0_sh{uint256::ONE};
    const WitnessV1Taproot wv1_tr{XOnlyPubKey{uint256::ONE}};
    BOOST_CHECK(DecodeDestination(EncodeDestination(wv0_pkh)) == CTxDestination{wv0_pkh});
    BOOST_CHECK(DecodeDestination(EncodeDestination(wv0_sh)) == CTxDestination{wv0_sh});
    BOOST_CHECK(DecodeDestination(EncodeDestination(wv1_tr)) == CTxDestination{wv1_tr});
}

BOOST_AUTO_TEST_SUITE_END()
