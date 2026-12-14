// Copyright (c) 2014-2023 The Blackcoin developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparamsbase.h>
#include <common/args.h>
#include <rpc/util.h>
#include <rpc/blockchain.h>
#include <rpc/server.h>
#include <rpc/server_util.h>
#include <wallet/rpc/util.h>
#include <wallet/rpc/staking.h>
#include <wallet/wallet.h>
#include <node/context.h>
#include <node/miner.h>
#include <node/warnings.h>
#include <key_io.h> // For EncodeDestination
#include <pow.h> // For GetNextTargetRequired

#include <univalue.h>

using node::BlockAssembler;
using node::NodeContext;

namespace wallet {

static RPCHelpMan getstakinginfo()
{
    return RPCHelpMan{"getstakinginfo",
                "\nReturns an object containing staking-related information.",
                {},
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::BOOL, "enabled", "'true' if staking is enabled"},
                        {RPCResult::Type::BOOL, "staking", "'true' if wallet is currently staking"},
                        {RPCResult::Type::NUM, "blocks", "The current block"},
                        {RPCResult::Type::NUM, "currentblockweight", /*optional=*/true, "The block weight of the last assembled block (only present if a block was ever assembled)"},
                        {RPCResult::Type::NUM, "currentblocktx", /*optional=*/true, "The number of block transactions of the last assembled block (only present if a block was ever assembled)"},
                        {RPCResult::Type::NUM, "pooledtx", "The size of the mempool"},
                        {RPCResult::Type::NUM, "difficulty", "The current difficulty"},
                        {RPCResult::Type::NUM, "search-interval", "The staker search interval"},
                        {RPCResult::Type::NUM, "weight", "The staker weight"},
                        {RPCResult::Type::NUM, "netstakeweight", "Network stake weight"},
                        {RPCResult::Type::NUM, "expectedtime", "Expected time to earn reward"},
                        {RPCResult::Type::STR, "chain", "current network name (" LIST_CHAIN_NAMES ")"},
                        (IsDeprecatedRPCEnabled("warnings") ?
                            RPCResult{RPCResult::Type::STR, "warnings", "any network and blockchain warnings (DEPRECATED)"} :
                            RPCResult{RPCResult::Type::ARR, "warnings", "any network and blockchain warnings (run with `-deprecatedrpc=warnings` to return the latest warning as a single string)",
                            {
                                {RPCResult::Type::STR, "", "warning"},
                            }
                            }
                        ),
                    }
                },
                RPCExamples{
                    HelpExampleCli("getstakinginfo", "")
            + HelpExampleRpc("getstakinginfo", "")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return NullUniValue;

    uint64_t nWeight = 0;
    uint64_t lastCoinStakeSearchInterval = 0;
    bool stakerActive = false;

    if (pwallet)
    {
        LOCK(pwallet->cs_wallet);
        nWeight = pwallet->GetStakeWeight();
        lastCoinStakeSearchInterval = pwallet->m_enabled_staking ? pwallet->m_last_coin_stake_search_interval.load() : 0;
        stakerActive = pwallet->m_enabled_staking && pwallet->m_staker_active.load();
    }

    const CTxMemPool& mempool = pwallet->chain().mempool();
    ChainstateManager& chainman = pwallet->chain().chainman();
    LOCK(cs_main);
    const CChain& active_chain = chainman.ActiveChain();

    UniValue obj(UniValue::VOBJ);

    uint64_t nNetworkWeight = 1.1429 * GetPoSKernelPS(chainman);
    bool staking = stakerActive && nWeight;

    const Consensus::Params& consensusParams = Params().GetConsensus();
    int64_t nTargetSpacing = consensusParams.nTargetSpacing;
    uint64_t nExpectedTime = staking ? 1.0455 * nTargetSpacing * nNetworkWeight / nWeight : 0;

    obj.pushKV("enabled", pwallet->m_enabled_staking.load());
    obj.pushKV("staking", staking);

    obj.pushKV("blocks", active_chain.Height());
    if (BlockAssembler::m_last_block_weight) obj.pushKV("currentblockweight", *BlockAssembler::m_last_block_weight);
    if (BlockAssembler::m_last_block_num_txs) obj.pushKV("currentblocktx", *BlockAssembler::m_last_block_num_txs);
    obj.pushKV("pooledtx", (uint64_t)mempool.size());

    obj.pushKV("difficulty", GetDifficulty(*CHECK_NONFATAL(GetLastBlockIndex(chainman.m_best_header, true))));

    obj.pushKV("search-interval", (int)lastCoinStakeSearchInterval);
    obj.pushKV("weight", (uint64_t)nWeight);
    obj.pushKV("netstakeweight", (uint64_t)nNetworkWeight);
    obj.pushKV("expectedtime", nExpectedTime);

    obj.pushKV("chain", chainman.GetParams().GetChainTypeString());

    if (NodeContext* const node_context = pwallet->chain().context()) {
        obj.pushKV("warnings", node::GetWarningsForRpc(*CHECK_NONFATAL(node_context->warnings), IsDeprecatedRPCEnabled("warnings")));
    } else {
        obj.pushKV("warnings", IsDeprecatedRPCEnabled("warnings") ? UniValue{UniValue::VSTR} : UniValue{UniValue::VARR});
    }
    return obj;
},
    };
}

static RPCHelpMan staking()
{
    return RPCHelpMan{"staking",
            "Gets or sets the current staking configuration.\n"
            "When called without an argument, returns the current status of staking.\n"
            "When called with an argument, enables or disables staking.\n",
            {
                {"generate", RPCArg::Type::BOOL, RPCArg::Optional::OMITTED, "To enable or disable staking."},

            },
            RPCResult{
                RPCResult::Type::OBJ, "", "",
                {
                    {RPCResult::Type::BOOL, "staking", "if staking is active or not. false: inactive, true: active"},
                    {RPCResult::Type::STR, "error", /*optional=*/true, "Error message if staking could not be enabled"},
                }
            },
            RPCExamples{
                HelpExampleCli("staking", "true")
                + HelpExampleRpc("staking", "true")
            },
            [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return NullUniValue;

    std::string error = "";
    if (request.params.size() > 0 && !request.params[0].isNull())
    {
        if (request.params[0].get_bool())
        {
            if (!node::CanStake()) {
                error = "Staking is disabled for this node";
            } else if (pwallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
                error = "The wallet can't contain any private keys";
            } else if (pwallet->IsWalletFlagSet(WALLET_FLAG_BLANK_WALLET)) {
                error = "The wallet is blank";
            } else if (!pwallet->m_enabled_staking) {
                StartStake(*pwallet);
            }
        }
        else {
            StopStake(*pwallet);
        }
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("staking", pwallet->m_enabled_staking.load());
    if (!error.empty()) {
        result.pushKV("error", error);
    }
    return result;
},
    };
}

static RPCHelpMan reservebalance()
{
    return RPCHelpMan{"reservebalance",
            "\nSet reserve amount not participating in network protection."
            "\nIf no parameters provided current setting is printed.\n",
            {
                {"reserve", RPCArg::Type::BOOL, RPCArg::Optional::OMITTED,"is true or false to turn balance reserve on or off."},
                {"amount", RPCArg::Type::AMOUNT, RPCArg::Optional::OMITTED, "is a real and rounded to cent."},
            },
            RPCResult{
                RPCResult::Type::OBJ, "", "",
                {
                    {RPCResult::Type::BOOL, "reserve", "Balance reserve on or off"},
                    {RPCResult::Type::STR_AMOUNT, "amount", "Amount reserve rounded to cent"}
                }
            },
             RPCExamples{
            "\nSet reserve balance to 100\n"
            + HelpExampleCli("reservebalance", "true 100") +
            "\nSet reserve balance to 0\n"
            + HelpExampleCli("reservebalance", "false") +
            "\nGet reserve balance\n"
            + HelpExampleCli("reservebalance", "")			},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return NullUniValue;

    LOCK(pwallet->cs_wallet);

    if (request.params.size() > 0 && !request.params[0].isNull())
    {
        bool fReserve = request.params[0].get_bool();
        if (fReserve)
        {
            if (request.params.size() == 1 || request.params[1].isNull())
                throw JSONRPCError(RPC_INVALID_PARAMETER, "must provide amount to reserve balance.");
            int64_t nAmount = AmountFromValue(request.params[1]);
            nAmount = (nAmount / CENT) * CENT;  // round to cent
            if (nAmount < 0)
                throw JSONRPCError(RPC_INVALID_PARAMETER, "amount cannot be negative.");
            pwallet->m_reserve_balance = nAmount;
        }
        else
        {
            if (request.params.size() > 1 && !request.params[1].isNull())
                throw JSONRPCError(RPC_INVALID_PARAMETER, "cannot specify amount to turn off reserve.");
            pwallet->m_reserve_balance = 0;
        }
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("reserve", (pwallet->m_reserve_balance > 0));
    result.pushKV("amount", ValueFromAmount(pwallet->m_reserve_balance));
    return result;
},
    };
}

static RPCHelpMan checkkernel()
{
    return RPCHelpMan{"checkkernel",
                "\nCheck if one of given inputs is a kernel input at the moment.\n",
                {
                    {"inputs", RPCArg::Type::ARR, RPCArg::Optional::NO, "The inputs",
                        {
                            {"", RPCArg::Type::OBJ, RPCArg::Optional::OMITTED, "",
                                {
                                    {"txid", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "The transaction id"},
                                    {"vout", RPCArg::Type::NUM, RPCArg::Optional::NO, "The output number"},
                                    {"sequence", RPCArg::Type::NUM, RPCArg::DefaultHint{"depends on the value of the 'locktime' argument"}, "The sequence number"},
                                },
                            },
                        },
                    },
                    {"createblocktemplate", RPCArg::Type::BOOL, RPCArg::Default{false}, "Create block template?"},
                },
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::BOOL, "found", "Whether a valid staking kernel was found"},
                        {RPCResult::Type::OBJ, "kernel", /*optional=*/true, "The winning kernel (only present if found is true)",
                            {
                                {RPCResult::Type::STR_HEX, "txid", "The transaction hash in hex"},
                                {RPCResult::Type::NUM, "vout", "The output index"},
                                {RPCResult::Type::NUM_TIME, "time", "The kernel timestamp"},
                            }},
                        {RPCResult::Type::STR_HEX, "blocktemplate", /*optional=*/true, "Hex-encoded block template (only present if found and createblocktemplate are true)"},
                        {RPCResult::Type::NUM, "blocktemplatefees", /*optional=*/true, "Total fees in satoshis for the block template (only present if found and createblocktemplate are true)"},
                        {RPCResult::Type::STR_HEX, "blocktemplatesignkey", /*optional=*/true, "Hex-encoded public key for signing the block template (only present if found and createblocktemplate are true)"},
                    },
                },
                RPCExamples{
                HelpExampleCli("checkkernel", "\"[{\\\"txid\\\":\\\"myid\\\",\\\"vout\\\":0}]\" \"false\"")
                + HelpExampleCli("checkkernel", "\"[{\\\"txid\\\":\\\"myid\\\",\\\"vout\\\":0}]\" \"true\"")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return NullUniValue;

    const CTxMemPool& mempool = pwallet->chain().mempool();
    ChainstateManager& chainman = pwallet->chain().chainman();
    // Acquire cs_wallet before cs_main to match Bitcoin Core / PoSMiner lock order
    // and guard pwallet->stakeCache access throughout checkkernel.
    LOCK2(pwallet->cs_wallet, cs_main);
    const CChain& active_chain = chainman.ActiveChain();
    Chainstate& active_chainstate = chainman.ActiveChainstate();

    UniValue inputs = request.params[0].get_array();
    bool fCreateBlockTemplate = (request.params.size() > 1 && !request.params[1].isNull()) ? request.params[1].get_bool() : false;

    if (!Params().IsTestChain()) {
        if (pwallet->chain().getNodeCount(ConnectionDirection::Both) == 0) {
            throw JSONRPCError(RPC_CLIENT_NOT_CONNECTED, PACKAGE_NAME " is not connected!");
        }

        if (chainman.IsInitialBlockDownload()) {
            throw JSONRPCError(RPC_CLIENT_IN_INITIAL_DOWNLOAD, PACKAGE_NAME " is in initial sync and waiting for blocks...");
        }
    }

    COutPoint kernel;
    CBlockIndex* pindexPrev = active_chain.Tip();
    unsigned int nBits = GetNextTargetRequired(pindexPrev, Params().GetConsensus(), true);
    int64_t nTime = GetAdjustedTimeSeconds();
    nTime &= ~Params().GetConsensus().nStakeTimestampMask;

    std::vector<COutPoint> parsed_inputs;
    parsed_inputs.reserve(inputs.size());
    for (unsigned int idx = 0; idx < inputs.size(); idx++) {
        const UniValue& o = inputs[idx].get_obj();

        const UniValue& txid_v = o.find_value("txid");
        if (!txid_v.isStr())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, missing txid key");
        const Txid txid = Txid::FromUint256(ParseHashV(txid_v, "txid"));

        const UniValue& vout_v = o.find_value("vout");
        if (!vout_v.isNum())
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, missing vout key");
        int nOutput = vout_v.getInt<int>();
        if (nOutput < 0)
            throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid parameter, vout must be positive");

        parsed_inputs.emplace_back(txid, static_cast<uint32_t>(nOutput));
    }

    constexpr size_t MAX_STAKE_CACHE_ENTRIES = 10000;
    bool fStakeCache = gArgs.GetBoolArg("-stakecache", node::DEFAULT_STAKE_CACHE);
    if (fStakeCache) {
        if (pwallet->stakeCache.size() >= MAX_STAKE_CACHE_ENTRIES) {
            pwallet->stakeCache.clear();
        }
        for (const COutPoint& cInput : parsed_inputs) {
            if (pwallet->stakeCache.size() >= MAX_STAKE_CACHE_ENTRIES) break;
            CacheKernel(pwallet->stakeCache, cInput, pindexPrev, active_chainstate.CoinsTip());
        }
    } // blackcoin: stakecache

    for (const COutPoint& cInput : parsed_inputs) {
        if (fStakeCache ? CheckKernel(pindexPrev, nBits, nTime, cInput, active_chainstate.CoinsTip(), pwallet->stakeCache)
                        : CheckKernel(pindexPrev, nBits, nTime, cInput, active_chainstate.CoinsTip()))
        {
            kernel = cInput;
            break;
        } // blackcoin: stakecache
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("found", !kernel.IsNull());

    if (kernel.IsNull())
        return result;

    UniValue oKernel(UniValue::VOBJ);
    oKernel.pushKV("txid", kernel.hash.GetHex());
    oKernel.pushKV("vout", (int64_t)kernel.n);
    oKernel.pushKV("time", nTime);
    result.pushKV("kernel", oKernel);

    if (!fCreateBlockTemplate)
        return result;

    if (!pwallet->IsLocked())
        pwallet->TopUpKeyPool();

    bool fPoSCancel = false;
    int64_t nFees;
    BlockAssembler::Options options;
    // CreateNewBlock() with pwallet == nullptr builds a PoW-shaped template (no coinstake yet);
    // skip TestBlockValidity so it doesn't fail with reject-pow past nLastPOWBlock on mainnet,
    // and pass the masked PoS timestamp so addPackageTxs() excludes mid-slot v1 txs and reserves coinstake weight.
    options.test_block_validity = false;
    options.pos_block_time = nTime;
    std::unique_ptr<node::CBlockTemplate> pblocktemplate(BlockAssembler{active_chainstate, &mempool, options}.CreateNewBlock(CScript(), nullptr, &fPoSCancel, &nFees));
    if (!pblocktemplate.get())
        throw JSONRPCError(RPC_INTERNAL_ERROR, "Couldn't create new block");

    CBlock *pblock = &pblocktemplate->block;
    CMutableTransaction coinstakeTx(*pblock->vtx[0]);
    pblock->nTime = coinstakeTx.nTime = nTime;
    pblock->vtx[0] = MakeTransactionRef(std::move(coinstakeTx));

    CDataStream ss(SER_DISK);
    ss << TX_WITH_WITNESS(*pblock);

    result.pushKV("blocktemplate", HexStr(ss));
    result.pushKV("blocktemplatefees", nFees);

    if (!pwallet->CanGetAddresses(true)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Error: This wallet has no available keys");
    }

    // Prepare reserve destination (must yield a 20-byte key hash for CKeyID / GetPubKey;
    // Bech32m Taproot returns a 32-byte x-only pubkey and P2SH-SegWit returns a script hash).
    CTxDestination dest;
    if (auto op_dest = pwallet->GetNewChangeDestination(OutputType::LEGACY)) {
        dest = *op_dest;
    } else if (auto op_dest_bech32 = pwallet->GetNewChangeDestination(OutputType::BECH32)) {
        dest = *op_dest_bech32;
    } else {
        throw JSONRPCError(RPC_WALLET_ERROR, "Error: Keypool ran out, please call keypoolrefill first");
    }
    std::vector<valtype> vSolutionsTmp;
    CScript scriptPubKeyTmp = GetScriptForDestination(dest);
    const TxoutType whichType = Solver(scriptPubKeyTmp, vSolutionsTmp);
    if ((whichType != TxoutType::PUBKEYHASH && whichType != TxoutType::WITNESS_V0_KEYHASH) ||
        vSolutionsTmp.empty() || vSolutionsTmp[0].size() != 20) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Error: failed to derive signing key");
    }
    std::unique_ptr<SigningProvider> provider = pwallet->GetSolvingProvider(scriptPubKeyTmp);
    if (!provider) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Error: failed to get signing provider");
    }
    CKeyID ckey = CKeyID(uint160(vSolutionsTmp[0]));
    CPubKey pkey;
    if (!provider.get()->GetPubKey(ckey, pkey)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Error: failed to get key");
    }
    result.pushKV("blocktemplatesignkey", HexStr(pkey));

    return result;
},
    };
}

Span<const CRPCCommand> GetStakingRPCCommands()
{
// clang-format off
static const CRPCCommand commands[] =
{ //  category              actor (function)
  //  ------------------    ------------------------
    { "staking",            &getstakinginfo,                 },
    { "staking",            &reservebalance,                 },
    { "staking",            &staking,                        },
    { "staking",            &checkkernel,                    },
};
// clang-format on
    return commands;
}

} // namespace wallet
