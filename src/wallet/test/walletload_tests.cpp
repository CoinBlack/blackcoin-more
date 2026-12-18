// Copyright (c) 2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php.

#include <key_io.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <util/strencodings.h>
#include <wallet/test/util.h>
#include <wallet/wallet.h>
#include <test/util/logging.h>
#include <test/util/setup_common.h>

#include <boost/test/unit_test.hpp>

namespace wallet {

BOOST_AUTO_TEST_SUITE(walletload_tests)

class DummyDescriptor final : public Descriptor {
private:
    std::string desc;
public:
    explicit DummyDescriptor(const std::string& descriptor) : desc(descriptor) {};
    ~DummyDescriptor() = default;

    std::string ToString(bool compat_format) const override { return desc; }
    std::optional<OutputType> GetOutputType() const override { return OutputType::UNKNOWN; }

    bool IsRange() const override { return false; }
    bool IsSolvable() const override { return false; }
    bool IsSingleType() const override { return true; }
    bool ToPrivateString(const SigningProvider& provider, std::string& out) const override { return false; }
    bool ToNormalizedString(const SigningProvider& provider, std::string& out, const DescriptorCache* cache = nullptr) const override { return false; }
    bool Expand(int pos, const SigningProvider& provider, std::vector<CScript>& output_scripts, FlatSigningProvider& out, DescriptorCache* write_cache = nullptr) const override { return false; };
    bool ExpandFromCache(int pos, const DescriptorCache& read_cache, std::vector<CScript>& output_scripts, FlatSigningProvider& out) const override { return false; }
    void ExpandPrivate(int pos, const SigningProvider& provider, FlatSigningProvider& out) const override {}
    std::optional<int64_t> ScriptSize() const override { return {}; }
    std::optional<int64_t> MaxSatisfactionWeight(bool) const override { return {}; }
    std::optional<int64_t> MaxSatisfactionElems() const override { return {}; }
    void GetPubKeys(std::set<CPubKey>& pubkeys, std::set<CExtPubKey>& ext_pubs) const override {}
};

BOOST_FIXTURE_TEST_CASE(wallet_load_descriptors, TestingSetup)
{
    std::unique_ptr<WalletDatabase> database = CreateMockableWalletDatabase();
    {
        // Write unknown active descriptor
        WalletBatch batch(*database, false);
        std::string unknown_desc = "trx(tpubD6NzVbkrYhZ4Y4S7m6Y5s9GD8FqEMBy56AGphZXuagajudVZEnYyBahZMgHNCTJc2at82YX6s8JiL1Lohu5A3v1Ur76qguNH4QVQ7qYrBQx/86'/1'/0'/0/*)#8pn8tzdt";
        WalletDescriptor wallet_descriptor(std::make_shared<DummyDescriptor>(unknown_desc), 0, 0, 0, 0);
        BOOST_CHECK(batch.WriteDescriptor(uint256(), wallet_descriptor));
        BOOST_CHECK(batch.WriteActiveScriptPubKeyMan(static_cast<uint8_t>(OutputType::UNKNOWN), uint256(), false));
    }

    {
        // Now try to load the wallet and verify the error.
        const std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", std::move(database)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::UNKNOWN_DESCRIPTOR);
    }

    // Test 2
    // Now write a valid descriptor with an invalid ID.
    // As the software produces another ID for the descriptor, the loading process must be aborted.
    database = CreateMockableWalletDatabase();

    // Verify the error
    bool found = false;
    DebugLogHelper logHelper("The descriptor ID calculated by the wallet differs from the one in DB", [&](const std::string* s) {
        found = true;
        return false;
    });

    {
        // Write valid descriptor with invalid ID
        WalletBatch batch(*database, false);
        std::string desc = "wpkh([d34db33f/84h/0h/0h]xpub6DJ2dNUysrn5Vt36jH2KLBT2i1auw1tTSSomg8PhqNiUtx8QX2SvC9nrHu81fT41fvDUnhMjEzQgXnQjKEu3oaqMSzhSrHMxyyoEAmUHQbY/0/*)#cjjspncu";
        WalletDescriptor wallet_descriptor(std::make_shared<DummyDescriptor>(desc), 0, 0, 0, 0);
        BOOST_CHECK(batch.WriteDescriptor(uint256::ONE, wallet_descriptor));
    }

    {
        // Now try to load the wallet and verify the error.
        const std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", std::move(database)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::CORRUPT);
        BOOST_CHECK(found); // The error must be logged
    }
}

bool HasAnyRecordOfType(WalletDatabase& db, const std::string& key)
{
    std::unique_ptr<DatabaseBatch> batch = db.MakeBatch(false);
    BOOST_CHECK(batch);
    std::unique_ptr<DatabaseCursor> cursor = batch->GetNewCursor();
    BOOST_CHECK(cursor);
    while (true) {
        DataStream ssKey{};
        DataStream ssValue{};
        DatabaseCursor::Status status = cursor->Next(ssKey, ssValue);
        assert(status != DatabaseCursor::Status::FAIL);
        if (status == DatabaseCursor::Status::DONE) break;
        std::string type;
        ssKey >> type;
        if (type == key) return true;
    }
    return false;
}

template<typename... Args>
SerializeData MakeSerializeData(const Args&... args)
{
    CDataStream s(0);
    SerializeMany(s, args...);
    return {s.begin(), s.end()};
}


BOOST_FIXTURE_TEST_CASE(wallet_load_ckey, TestingSetup)
{
    SerializeData ckey_record_key;
    SerializeData ckey_record_value;
    MockableData records;

    {
        // Context setup.
        // Create and encrypt legacy wallet
        std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", CreateMockableWalletDatabase()));
        LOCK(wallet->cs_wallet);
        auto legacy_spkm = wallet->GetOrCreateLegacyScriptPubKeyMan();
        BOOST_CHECK(legacy_spkm->SetupGeneration(true));

        // Retrieve a key
        CTxDestination dest = *Assert(legacy_spkm->GetNewDestination(OutputType::LEGACY));
        CKeyID key_id = GetKeyForDestination(*legacy_spkm, dest);
        CKey first_key;
        BOOST_CHECK(legacy_spkm->GetKey(key_id, first_key));

        // Encrypt the wallet
        BOOST_CHECK(wallet->EncryptWallet("encrypt"));
        wallet->Flush();

        // Store a copy of all the records
        records = GetMockableDatabase(*wallet).m_records;

        // Get the record for the retrieved key
        ckey_record_key = MakeSerializeData(DBKeys::CRYPTED_KEY, first_key.GetPubKey());
        ckey_record_value = records.at(ckey_record_key);
    }

    {
        // First test case:
        // Erase all the crypted keys from db and unlock the wallet.
        // The wallet will only re-write the crypted keys to db if any checksum is missing at load time.
        // So, if any 'ckey' record re-appears on db, then the checksums were not properly calculated, and we are re-writing
        // the records every time that 'CWallet::Unlock' gets called, which is not good.

        // Load the wallet and check that is encrypted
        std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", CreateMockableWalletDatabase(records)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::LOAD_OK);
        BOOST_CHECK(wallet->IsCrypted());
        BOOST_CHECK(HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));

        // Now delete all records and check that the 'Unlock' function doesn't re-write them
        BOOST_CHECK(wallet->GetLegacyScriptPubKeyMan()->DeleteRecords());
        BOOST_CHECK(!HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));
        BOOST_CHECK(wallet->Unlock("encrypt"));
        BOOST_CHECK(!HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));
    }

    {
        // Second test case:
        // Verify that loading up a 'ckey' with no checksum triggers a complete re-write of the crypted keys.

        // Cut off the 32 byte checksum from a ckey record
        records[ckey_record_key].resize(ckey_record_value.size() - 32);

        // Load the wallet and check that is encrypted
        std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", CreateMockableWalletDatabase(records)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::LOAD_OK);
        BOOST_CHECK(wallet->IsCrypted());
        BOOST_CHECK(HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));

        // Now delete all ckey records and check that the 'Unlock' function re-writes them
        // (this is because the wallet, at load time, found a ckey record with no checksum)
        BOOST_CHECK(wallet->GetLegacyScriptPubKeyMan()->DeleteRecords());
        BOOST_CHECK(!HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));
        BOOST_CHECK(wallet->Unlock("encrypt"));
        BOOST_CHECK(HasAnyRecordOfType(wallet->GetDatabase(), DBKeys::CRYPTED_KEY));
    }

    {
        // Third test case:
        // Verify that loading up a 'ckey' with an invalid checksum throws an error.

        // Cut off the 32 byte checksum from a ckey record
        records[ckey_record_key].resize(ckey_record_value.size() - 32);
        // Fill in the checksum space with 0s
        records[ckey_record_key].resize(ckey_record_value.size());

        std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", CreateMockableWalletDatabase(records)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::CORRUPT);
    }

    {
        // Fourth test case:
        // Verify that loading up a 'ckey' with an invalid pubkey throws an error
        CPubKey invalid_key;
        BOOST_CHECK(!invalid_key.IsValid());
        SerializeData key = MakeSerializeData(DBKeys::CRYPTED_KEY, invalid_key);
        records[key] = ckey_record_value;

        std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", CreateMockableWalletDatabase(records)));
        BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::CORRUPT);
    }
}

// blackcoin: verify LoadWallet() skips unsupported unknown-witness address-book records
// (NAME, PURPOSE, DESTDATA) without failing, without polluting m_address_book with CNoDestination{},
// and without deleting the underlying DB rows.
BOOST_FIXTURE_TEST_CASE(wallet_load_ignores_unsupported_witness_address_book, TestingSetup)
{
    const CTxDestination unsupported_dest{WitnessUnknown{14U, std::vector<unsigned char>(32, 0x42)}};
    const std::string unsupported_v14 = EncodeDestination(unsupported_dest);
    BOOST_REQUIRE(!unsupported_v14.empty());
    BOOST_REQUIRE(!IsValidDestination(DecodeDestination(unsupported_v14)));

    const CTxDestination valid_dest{WitnessV0KeyHash{uint160{std::vector<unsigned char>(20, 0x11)}}};
    const std::string valid_addr = EncodeDestination(valid_dest);
    BOOST_REQUIRE(IsValidDestination(DecodeDestination(valid_addr)));

    std::unique_ptr<WalletDatabase> database = CreateMockableWalletDatabase();
    {
        WalletBatch batch(*database, false);
        BOOST_REQUIRE(batch.WriteName(unsupported_v14, "qq_v14_label"));
        BOOST_REQUIRE(batch.WritePurpose(unsupported_v14, "send"));
        BOOST_REQUIRE(batch.WriteAddressPreviouslySpent(unsupported_dest, true));
        BOOST_REQUIRE(batch.WriteName(valid_addr, "valid_label"));
        BOOST_REQUIRE(batch.WritePurpose(valid_addr, "receive"));
    }

    const std::shared_ptr<CWallet> wallet(new CWallet(m_node.chain.get(), "", std::move(database)));
    BOOST_CHECK_EQUAL(wallet->LoadWallet(), DBErrors::LOAD_OK);

    {
        LOCK(wallet->cs_wallet);
        // Unsupported v14 records must not collapse onto CNoDestination{}
        BOOST_CHECK(wallet->m_address_book.find(CNoDestination{}) == wallet->m_address_book.end());
        // Valid address-book entry must still load normally
        const auto* entry = wallet->FindAddressBookEntry(valid_dest);
        BOOST_REQUIRE(entry);
        BOOST_CHECK_EQUAL(entry->GetLabel(), "valid_label");
        BOOST_CHECK(entry->purpose && *entry->purpose == AddressPurpose::RECEIVE);
    }

    // Raw DB records for the unsupported address must remain untouched on disk (non-destructive)
    const auto& records = GetMockableDatabase(*wallet).m_records;
    BOOST_CHECK(records.count(MakeSerializeData(DBKeys::NAME, unsupported_v14)) == 1U);
    BOOST_CHECK(records.count(MakeSerializeData(DBKeys::PURPOSE, unsupported_v14)) == 1U);
    BOOST_CHECK(records.count(MakeSerializeData(DBKeys::DESTDATA, unsupported_v14, std::string{"used"})) == 1U);
}

// blackcoin: verify SetAddressBook()/ImportScriptPubKeys()/AddWalletDescriptor() do not write
// address-book rows for unsupported witness destinations that LoadAddressBookRecords() would
// ignore on the next wallet load.
BOOST_FIXTURE_TEST_CASE(wallet_ignores_unsupported_witness_address_book_writes, TestingSetup)
{
    const CTxDestination unsupported_dest{WitnessUnknown{14U, std::vector<unsigned char>(32, 0x42)}};
    const CScript v14_script = GetScriptForDestination(unsupported_dest);
    const std::string unsupported_v14 = EncodeDestination(unsupported_dest);
    BOOST_REQUIRE(!unsupported_v14.empty());
    BOOST_REQUIRE(!IsValidDestination(DecodeDestination(unsupported_v14)));

    // Legacy wallet paths: direct SetAddressBook() and raw script import with label.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            BOOST_REQUIRE(wallet.GetOrCreateLegacyScriptPubKeyMan() != nullptr);

            BOOST_CHECK(wallet.SetAddressBook(unsupported_dest, "qq_v14_label", AddressPurpose::RECEIVE));
            BOOST_CHECK(wallet.m_address_book.find(unsupported_dest) == wallet.m_address_book.end());
            BOOST_CHECK(wallet.m_address_book.find(CNoDestination{}) == wallet.m_address_book.end());

            BOOST_CHECK(wallet.ImportScriptPubKeys("qq_v14_imported", {v14_script}, /*have_solving_data=*/false, /*apply_label=*/true, /*timestamp=*/1));
            BOOST_CHECK(wallet.m_address_book.find(unsupported_dest) == wallet.m_address_book.end());
            BOOST_CHECK(wallet.m_address_book.find(CNoDestination{}) == wallet.m_address_book.end());
        }

        const auto& records = GetMockableDatabase(wallet).m_records;
        BOOST_CHECK(records.count(MakeSerializeData(DBKeys::NAME, unsupported_v14)) == 0U);
        BOOST_CHECK(records.count(MakeSerializeData(DBKeys::PURPOSE, unsupported_v14)) == 0U);
    }

    // Descriptor wallet path: AddWalletDescriptor() with a raw unknown-witness descriptor and label.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            FlatSigningProvider keys;
            std::string parse_err;
            auto desc = Parse("raw(" + HexStr(v14_script) + ")", keys, parse_err, /*require_checksum=*/false);
            BOOST_REQUIRE(desc != nullptr);
            WalletDescriptor w_desc(std::move(desc), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/0, /*next_index=*/0);
            BOOST_REQUIRE(wallet.AddWalletDescriptor(w_desc, keys, "qq_v14_descriptor", /*internal=*/false) != nullptr);
            BOOST_CHECK(wallet.m_address_book.find(unsupported_dest) == wallet.m_address_book.end());
            BOOST_CHECK(wallet.m_address_book.find(CNoDestination{}) == wallet.m_address_book.end());
        }

        const auto& records = GetMockableDatabase(wallet).m_records;
        BOOST_CHECK(records.count(MakeSerializeData(DBKeys::NAME, unsupported_v14)) == 0U);
        BOOST_CHECK(records.count(MakeSerializeData(DBKeys::PURPOSE, unsupported_v14)) == 0U);
    }
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
