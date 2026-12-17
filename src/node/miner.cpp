// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// PoSMiner by Peercoin
// Copyright (c) 2020-2022 The Peercoin developers

// Staking start/stop algos by Qtum
// Copyright (c) 2016-2023 The Qtum developers

#include <node/miner.h>

#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <common/args.h>
#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <consensus/merkle.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <deploymentstatus.h>
#include <logging.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <pos.h>
#include <pow.h>
#include <primitives/transaction.h>
#include <util/time.h>
#include <util/exception.h>
#include <util/moneystr.h>
#include <util/thread.h>
#include <util/threadnames.h>
#include <wallet/coincontrol.h>
#include <wallet/spend.h>
#include <wallet/wallet.h>
#ifdef ENABLE_WALLET
#include <wallet/staking.h>
#endif

#include <algorithm>
#include <thread>
#include <utility>

using wallet::CWallet;
using wallet::CWalletTx;
using wallet::COutput;
using wallet::CCoinControl;
using wallet::ReserveDestination;

namespace node {

int64_t MsUntilNextWindow(const Consensus::Params& consensus, int64_t mtp)
{
    const int64_t now_ms = TicksSinceEpoch<std::chrono::milliseconds>(NodeClock::now());
    const int64_t now = now_ms / 1000;
    int64_t nextBoundary = (now & ~consensus.nStakeTimestampMask)
                         + (consensus.nStakeTimestampMask + 1);

    // Advance past MTP. Block timestamp must be strictly greater than MTP.
    while (nextBoundary <= mtp)
        nextBoundary += (consensus.nStakeTimestampMask + 1);

    // Wake 50ms into the next 16s window so GetAdjustedTimeSeconds() has ticked
    // past nextBoundary without drifting up to 999ms late on every cycle.
    return std::max<int64_t>(50, nextBoundary * 1000 - now_ms + 50);
}

int64_t UpdateTime(CBlock* pblock, const Consensus::Params& consensusParams, const CBlockIndex* pindexPrev)
{
    int64_t nOldTime = pblock->nTime;
    int64_t nNewTime{std::max<int64_t>(pindexPrev->GetMedianTimePast() + 1, GetAdjustedTimeSeconds())};

    if (consensusParams.enforce_BIP94) {
        // Height of block to be mined.
        const int height{pindexPrev->nHeight + 1};
        if (height % consensusParams.DifficultyAdjustmentInterval() == 0) {
            nNewTime = std::max<int64_t>(nNewTime, pindexPrev->GetBlockTime() - MAX_TIMEWARP);
        }
    }

    if (nOldTime < nNewTime) {
        pblock->nTime = nNewTime;
    }

    // Updating time can change work required on testnet:
    if (consensusParams.fPowAllowMinDifficultyBlocks) {
        pblock->nBits = GetNextTargetRequired(pindexPrev, consensusParams, pblock->IsProofOfStake());
    }

    return nNewTime - nOldTime;
}

int64_t GetMaxTransactionTime(CBlock* pblock)
{
    int64_t maxTransactionTime = 0;
    for (std::vector<CTransactionRef>::const_iterator it(pblock->vtx.begin()); it != pblock->vtx.end(); ++it) {
        if (static_cast<int32_t>(it->get()->version) < 2) {
            maxTransactionTime = std::max(maxTransactionTime, (int64_t)it->get()->nTime);
        }
    }
    return maxTransactionTime;
}

void RegenerateCommitments(CBlock& block, ChainstateManager& chainman)
{
    CMutableTransaction tx{*block.vtx.at(0)};
    tx.vout.erase(tx.vout.begin() + GetWitnessCommitmentIndex(block));
    block.vtx.at(0) = MakeTransactionRef(tx);

    const CBlockIndex* prev_block = WITH_LOCK(::cs_main, return chainman.m_blockman.LookupBlockIndex(block.hashPrevBlock));
    chainman.GenerateCoinbaseCommitment(block, prev_block);

    block.hashMerkleRoot = BlockMerkleRoot(block);
}

static BlockAssembler::Options ClampOptions(BlockAssembler::Options options)
{
    Assert(options.coinbase_max_additional_weight <= DEFAULT_BLOCK_MAX_WEIGHT);
    Assert(options.coinbase_output_max_additional_sigops <= MAX_BLOCK_SIGOPS_COST);
    // Limit weight to between coinbase_max_additional_weight and DEFAULT_BLOCK_MAX_WEIGHT for sanity:
    // Coinbase (reserved) outputs can safely exceed -blockmaxweight, but the rest of the block template will be empty.
    options.nBlockMaxWeight = std::clamp<size_t>(options.nBlockMaxWeight, options.coinbase_max_additional_weight, DEFAULT_BLOCK_MAX_WEIGHT);
    return options;
}

BlockAssembler::BlockAssembler(Chainstate& chainstate, const CTxMemPool* mempool, const Options& options)
    : chainparams{chainstate.m_chainman.GetParams()},
      m_mempool{options.use_mempool ? mempool : nullptr},
      m_chainstate{chainstate},
      m_options{ClampOptions(options)}
{
}

void ApplyArgsManOptions(const ArgsManager& args, BlockAssembler::Options& options)
{
    // Block resource limits
    options.nBlockMaxWeight = args.GetIntArg("-blockmaxweight", options.nBlockMaxWeight);
    if (const auto blockmintxfee{args.GetArg("-blockmintxfee")}) {
        if (const auto parsed{ParseMoney(*blockmintxfee)}) options.blockMinFeeRate = CFeeRate{*parsed};
    }
    options.print_modified_fee = args.GetBoolArg("-printpriority", options.print_modified_fee);
}

void BlockAssembler::resetBlock()
{
    inBlock.clear();

    // Reserve space for coinbase tx
    nBlockWeight = m_options.coinbase_max_additional_weight;
    nBlockSigOpsCost = m_options.coinbase_output_max_additional_sigops;

    // These counters do not include coinbase tx
    nBlockTx = 0;
    nFees = 0;
}

std::unique_ptr<CBlockTemplate> BlockAssembler::CreateNewBlock(const CScript& scriptPubKeyIn, CWallet* pwallet, bool* pfPoSCancel, int64_t* pFees, CTxDestination destination)
{
    const auto time_start{SteadyClock::now()};

    resetBlock();

    pblocktemplate.reset(new CBlockTemplate());

    if (!pblocktemplate.get()) {
        return nullptr;
    }
    CBlock* const pblock = &pblocktemplate->block; // pointer for convenience

    // Add dummy coinbase tx as first transaction
    pblock->vtx.emplace_back();
    pblocktemplate->vTxFees.push_back(-1); // updated at end
    pblocktemplate->vTxSigOpsCost.push_back(-1); // updated at end

    LOCK(::cs_main);
    CBlockIndex* pindexPrev = m_chainstate.m_chain.Tip();
    assert(pindexPrev != nullptr);
    nHeight = pindexPrev->nHeight + 1;

    pblock->nVersion = m_chainstate.m_chainman.m_versionbitscache.ComputeBlockVersion(pindexPrev, chainparams.GetConsensus());
    // -regtest only: allow overriding block.nVersion with
    // -blockversion=N to test forking scenarios
    if (chainparams.MineBlocksOnDemand()) {
        pblock->nVersion = gArgs.GetIntArg("-blockversion", pblock->nVersion);
    }

    pblock->nTime = m_options.pos_block_time ? m_options.pos_block_time : GetAdjustedTimeSeconds();
    if (pwallet || m_options.pos_block_time) {
        // Mask PoS block time before selecting mempool txs so v1 txs with
        // nTime > masked block time cannot be included and fail CheckBlock (bad-tx-time).
        pblock->nTime &= ~chainparams.GetConsensus().nStakeTimestampMask;
        // Reserve extra block weight headroom for the coinstake tx added after addPackageTxs().
        nBlockWeight += 12000;
    }
    m_lock_time_cutoff = pindexPrev->GetMedianTimePast();

    int nPackagesSelected = 0;
    int nDescendantsUpdated = 0;
    if (m_mempool) {
        LOCK(m_mempool->cs);
        addPackageTxs(*m_mempool, nPackagesSelected, nDescendantsUpdated, pblock->nTime);
    }

    const auto time_1{SteadyClock::now()};

    m_last_block_num_txs = nBlockTx;
    m_last_block_weight = nBlockWeight;

    // Create coinbase transaction.
    CMutableTransaction coinbaseTx;
    coinbaseTx.vin.resize(1);
    coinbaseTx.vin[0].prevout.SetNull();
    coinbaseTx.vout.resize(1);

    // Proof-of-work block
    if (!pwallet && !m_options.pos_block_time) {
        pblock->nBits = GetNextTargetRequired(pindexPrev, chainparams.GetConsensus(), false);
        coinbaseTx.vout[0].scriptPubKey = scriptPubKeyIn;
        coinbaseTx.vout[0].nValue = nFees + GetBlockSubsidy(nHeight, chainparams.GetConsensus());
    } else if (!pwallet && m_options.pos_block_time) {
        // blackcoin: external PoS template (e.g. checkkernel): set PoS nBits, empty PoS
        // coinbase output, masked nTime, and BLOCK_PROOF_OF_STAKE flag so callers receive
        // a PoS-shaped template rather than a PoW coinbase/difficulty skeleton.
        pblock->nBits = GetNextTargetRequired(pindexPrev, chainparams.GetConsensus(), true);
        coinbaseTx.vout[0].SetEmpty();
        coinbaseTx.nTime = pblock->nTime;
        pblock->nFlags = CBlockIndex::BLOCK_PROOF_OF_STAKE;
    }

    // Proof-of-stake block
#ifdef ENABLE_WALLET
    if (pwallet) {
        // attempt to find a coinstake
        *pfPoSCancel = true;
        pblock->nBits = GetNextTargetRequired(pindexPrev, chainparams.GetConsensus(), true);
        CMutableTransaction txCoinStake;
        // Reuse the masked block timestamp passed to addPackageTxs() so
        // coinstake time cannot drift behind selected transactions.
        txCoinStake.nTime = pblock->nTime;

        // Ghost block: valid kernel found but timestamp <= MTP.
        // The timer guard and boundary-aligned sleeps in PoSMiner()
        // prevent this under normal operation. If this fires, it
        // indicates a bug in MsUntilNextWindow() or the timer guard logic.
        int64_t nSearchTime = txCoinStake.nTime;

        // Skip staking attempts if search time has not advanced past the current MTP.
        // This avoids wasting CPU on CreateCoinStake and prevents log warning spam.
        if (nSearchTime <= pindexPrev->GetMedianTimePast()) {
            if (pwallet->m_last_coin_stake_search_time > 0 && nSearchTime > pwallet->m_last_coin_stake_search_time) {
                pwallet->m_last_coin_stake_search_interval.store(nSearchTime - pwallet->m_last_coin_stake_search_time);
            }
            pwallet->m_last_coin_stake_search_time = nSearchTime;
            pwallet->m_last_coin_stake_search_tip = pindexPrev->GetBlockHash();
            *pfPoSCancel = true;
            return nullptr;
        }

        uint256 currentTipHash = pindexPrev->GetBlockHash();
        if (nSearchTime > pwallet->m_last_coin_stake_search_time ||
            (nSearchTime == pwallet->m_last_coin_stake_search_time &&
             currentTipHash != pwallet->m_last_coin_stake_search_tip)) {
            if (nSearchTime - pindexPrev->GetMedianTimePast() < 2) {
                LogPrint(BCLog::COINSTAKE, "[%s] WARNING: Close MTP collision detected (search: %d, MTP: %d, diff: %d)\n",
                         pwallet->GetName(), nSearchTime, pindexPrev->GetMedianTimePast(),
                         nSearchTime - pindexPrev->GetMedianTimePast());
            }

            if (wallet::CreateCoinStake(*pwallet, pblock->nBits, 1, txCoinStake, nFees, destination)) {
                if (txCoinStake.nTime >= pindexPrev->GetMedianTimePast()+1) {
                    // Make the coinbase tx empty in case of proof of stake
                    coinbaseTx.vout[0].SetEmpty();
                    pblock->nTime = coinbaseTx.nTime = txCoinStake.nTime;
                    pblock->vtx.insert(pblock->vtx.begin() + 1, MakeTransactionRef(CTransaction(txCoinStake)));
                    // blackcoin: keep vTxFees and vTxSigOpsCost aligned with pblock->vtx after inserting coinstake at index 1
                    pblocktemplate->vTxFees.insert(pblocktemplate->vTxFees.begin() + 1, CAmount{0});
                    pblocktemplate->vTxSigOpsCost.insert(
                        pblocktemplate->vTxSigOpsCost.begin() + 1,
                        static_cast<int64_t>(WITNESS_SCALE_FACTOR * GetLegacySigOpCount(*pblock->vtx[1])));
                    *pfPoSCancel = false;

                    pwallet->WalletLogPrintf("COINSTAKE CREATED: found kernel at timestamp %d, hash %s, search interval %ds\n",
                              txCoinStake.nTime,
                              txCoinStake.GetHash().GetHex().c_str(),
                              pwallet->m_last_coin_stake_search_interval.load());
                }
            }
            if (pwallet->m_last_coin_stake_search_time > 0 && nSearchTime > pwallet->m_last_coin_stake_search_time) {
                pwallet->m_last_coin_stake_search_interval.store(nSearchTime - pwallet->m_last_coin_stake_search_time);
            }
            pwallet->m_last_coin_stake_search_time = nSearchTime;
            pwallet->m_last_coin_stake_search_tip = currentTipHash;
            LogPrint(BCLog::COINSTAKE, "[%s] Wallet timer updated: interval=%d, last_search_time=%d (%s)\n",
                     pwallet->GetName(), pwallet->m_last_coin_stake_search_interval.load(), pwallet->m_last_coin_stake_search_time,
                     FormatISO8601DateTime(pwallet->m_last_coin_stake_search_time));
        }
        if (*pfPoSCancel) {
            return nullptr; // peercoin: there is no point to continue if we failed to create coinstake
        } // blackcoin: safety bump
        pblock->nFlags = CBlockIndex::BLOCK_PROOF_OF_STAKE;
    }
#endif

    coinbaseTx.vin[0].scriptSig = CScript() << nHeight << OP_0;
    pblock->vtx[0] = MakeTransactionRef(std::move(coinbaseTx));
    pblocktemplate->vchCoinbaseCommitment = m_chainstate.m_chainman.GenerateCoinbaseCommitment(*pblock, pindexPrev);
    pblocktemplate->vTxFees[0] = -nFees;

    LogPrintf("CreateNewBlock(): block weight: %u txs: %u fees: %ld sigops %d\n", GetBlockWeight(*pblock), nBlockTx, nFees, nBlockSigOpsCost);

    if (pFees)
        *pFees = nFees;

    // Fill in header
    pblock->hashPrevBlock  = pindexPrev->GetBlockHash();
    if (!pblock->IsProofOfStake() && !m_options.pos_block_time)
        pblock->nTime = std::max(pindexPrev->GetMedianTimePast()+1, GetMaxTransactionTime(pblock));
    if (!pblock->IsProofOfStake() && !m_options.pos_block_time)
        UpdateTime(pblock, chainparams.GetConsensus(), pindexPrev);
    pblock->nNonce         = 0;
    pblocktemplate->vTxSigOpsCost[0] = WITNESS_SCALE_FACTOR * GetLegacySigOpCount(*pblock->vtx[0]);

    BlockValidationState state;
    if (!pblock->IsProofOfStake() && m_options.test_block_validity && !TestBlockValidity(state, chainparams, m_chainstate, *pblock, pindexPrev,
                                                            /*fCheckPOW=*/false, /*fCheckMerkleRoot=*/false)) {
        throw std::runtime_error(strprintf("%s: TestBlockValidity failed: %s", __func__, state.ToString()));
    }
    const auto time_2{SteadyClock::now()};

    LogPrint(BCLog::BENCH, "CreateNewBlock() packages: %.2fms (%d packages, %d updated descendants), validity: %.2fms (total %.2fms)\n",
             Ticks<MillisecondsDouble>(time_1 - time_start), nPackagesSelected, nDescendantsUpdated,
             Ticks<MillisecondsDouble>(time_2 - time_1),
             Ticks<MillisecondsDouble>(time_2 - time_start));

    return std::move(pblocktemplate);
}

void BlockAssembler::onlyUnconfirmed(CTxMemPool::setEntries& testSet)
{
    for (CTxMemPool::setEntries::iterator iit = testSet.begin(); iit != testSet.end(); ) {
        // Only test txs not already in the block
        if (inBlock.count((*iit)->GetSharedTx()->GetHash())) {
            testSet.erase(iit++);
        } else {
            iit++;
        }
    }
}

bool BlockAssembler::TestPackage(uint64_t packageSize, int64_t packageSigOpsCost) const
{
    // TODO: switch to weight-based accounting for packages instead of vsize-based accounting.
    if (nBlockWeight + WITNESS_SCALE_FACTOR * packageSize >= m_options.nBlockMaxWeight) {
        return false;
    }
    if (nBlockSigOpsCost + packageSigOpsCost >= MAX_BLOCK_SIGOPS_COST) {
        return false;
    }
    return true;
}

// Perform transaction-level checks before adding to block:
// - transaction finality (locktime)
// - transaction timestamp limit
bool BlockAssembler::TestPackageTransactions(const CTxMemPool::setEntries& package, uint32_t nTime) const
{
    for (CTxMemPool::txiter it : package) {
        if (!IsFinalTx(it->GetTx(), nHeight, m_lock_time_cutoff)) {
            return false;
        }
        // peercoin: timestamp limit (v1 txs only; v2+ txs have no serialized nTime)
        if (static_cast<int32_t>(it->GetTx().version) < 2 &&
            (it->GetTx().nTime > GetAdjustedTimeSeconds() || (nTime && it->GetTx().nTime > nTime))) {
            return false;
        }
    }
    return true;
}

void BlockAssembler::AddToBlock(CTxMemPool::txiter iter)
{
    pblocktemplate->block.vtx.emplace_back(iter->GetSharedTx());
    pblocktemplate->vTxFees.push_back(iter->GetFee());
    pblocktemplate->vTxSigOpsCost.push_back(iter->GetSigOpCost());
    nBlockWeight += iter->GetTxWeight();
    ++nBlockTx;
    nBlockSigOpsCost += iter->GetSigOpCost();
    nFees += iter->GetFee();
    inBlock.insert(iter->GetSharedTx()->GetHash());

    if (m_options.print_modified_fee) {
        LogPrintf("fee rate %s txid %s\n",
                  CFeeRate(iter->GetModifiedFee(), iter->GetTxSize()).ToString(),
                  iter->GetTx().GetHash().ToString());
    }
}

/** Add descendants of given transactions to mapModifiedTx with ancestor
 * state updated assuming given transactions are inBlock. Returns number
 * of updated descendants. */
static int UpdatePackagesForAdded(const CTxMemPool& mempool,
                                  const CTxMemPool::setEntries& alreadyAdded,
                                  indexed_modified_transaction_set& mapModifiedTx) EXCLUSIVE_LOCKS_REQUIRED(mempool.cs)
{
    AssertLockHeld(mempool.cs);

    int nDescendantsUpdated = 0;
    for (CTxMemPool::txiter it : alreadyAdded) {
        CTxMemPool::setEntries descendants;
        mempool.CalculateDescendants(it, descendants);
        // Insert all descendants (not yet in block) into the modified set
        for (CTxMemPool::txiter desc : descendants) {
            if (alreadyAdded.count(desc)) {
                continue;
            }
            ++nDescendantsUpdated;
            modtxiter mit = mapModifiedTx.find(desc);
            if (mit == mapModifiedTx.end()) {
                CTxMemPoolModifiedEntry modEntry(desc);
                mit = mapModifiedTx.insert(modEntry).first;
            }
            mapModifiedTx.modify(mit, update_for_parent_inclusion(it));
        }
    }
    return nDescendantsUpdated;
}

void BlockAssembler::SortForBlock(const CTxMemPool::setEntries& package, std::vector<CTxMemPool::txiter>& sortedEntries)
{
    // Sort package by ancestor count
    // If a transaction A depends on transaction B, then A's ancestor count
    // must be greater than B's.  So this is sufficient to validly order the
    // transactions for block inclusion.
    sortedEntries.clear();
    sortedEntries.insert(sortedEntries.begin(), package.begin(), package.end());
    std::sort(sortedEntries.begin(), sortedEntries.end(), CompareTxIterByAncestorCount());
}

// This transaction selection algorithm orders the mempool based
// on feerate of a transaction including all unconfirmed ancestors.
// Since we don't remove transactions from the mempool as we select them
// for block inclusion, we need an alternate method of updating the feerate
// of a transaction with its not-yet-selected ancestors as we go.
// This is accomplished by walking the in-mempool descendants of selected
// transactions and storing a temporary modified state in mapModifiedTxs.
// Each time through the loop, we compare the best transaction in
// mapModifiedTxs with the next transaction in the mempool to decide what
// transaction package to work on next.
void BlockAssembler::addPackageTxs(const CTxMemPool& mempool, int& nPackagesSelected, int& nDescendantsUpdated, uint32_t nTime)
{
    AssertLockHeld(mempool.cs);

    // mapModifiedTx will store sorted packages after they are modified
    // because some of their txs are already in the block
    indexed_modified_transaction_set mapModifiedTx;
    // Keep track of entries that failed inclusion, to avoid duplicate work
    std::set<Txid> failedTx;

    CTxMemPool::indexed_transaction_set::index<ancestor_score>::type::iterator mi = mempool.mapTx.get<ancestor_score>().begin();
    CTxMemPool::txiter iter;

    // Limit the number of attempts to add transactions to the block when it is
    // close to full; this is just a simple heuristic to finish quickly if the
    // mempool has a lot of entries.
    const int64_t MAX_CONSECUTIVE_FAILURES = 1000;
    int64_t nConsecutiveFailed = 0;

    while (mi != mempool.mapTx.get<ancestor_score>().end() || !mapModifiedTx.empty()) {
        // First try to find a new transaction in mapTx to evaluate.
        //
        // Skip entries in mapTx that are already in a block or are present
        // in mapModifiedTx (which implies that the mapTx ancestor state is
        // stale due to ancestor inclusion in the block)
        // Also skip transactions that we've already failed to add. This can happen if
        // we consider a transaction in mapModifiedTx and it fails: we can then
        // potentially consider it again while walking mapTx.  It's currently
        // guaranteed to fail again, but as a belt-and-suspenders check we put it in
        // failedTx and avoid re-evaluation, since the re-evaluation would be using
        // cached size/sigops/fee values that are not actually correct.
        /** Return true if given transaction from mapTx has already been evaluated,
         * or if the transaction's cached data in mapTx is incorrect. */
        if (mi != mempool.mapTx.get<ancestor_score>().end()) {
            auto it = mempool.mapTx.project<0>(mi);
            assert(it != mempool.mapTx.end());
            if (mapModifiedTx.count(it) || inBlock.count(it->GetSharedTx()->GetHash()) || failedTx.count(it->GetSharedTx()->GetHash())) {
                ++mi;
                continue;
            }
        }

        // Now that mi is not stale, determine which transaction to evaluate:
        // the next entry from mapTx, or the best from mapModifiedTx?
        bool fUsingModified = false;

        modtxscoreiter modit = mapModifiedTx.get<ancestor_score>().begin();
        if (mi == mempool.mapTx.get<ancestor_score>().end()) {
            // We're out of entries in mapTx; use the entry from mapModifiedTx
            iter = modit->iter;
            fUsingModified = true;
        } else {
            // Try to compare the mapTx entry to the mapModifiedTx entry
            iter = mempool.mapTx.project<0>(mi);
            if (modit != mapModifiedTx.get<ancestor_score>().end() &&
                    CompareTxMemPoolEntryByAncestorFee()(*modit, CTxMemPoolModifiedEntry(iter))) {
                // The best entry in mapModifiedTx has higher score
                // than the one from mapTx.
                // Switch which transaction (package) to consider
                iter = modit->iter;
                fUsingModified = true;
            } else {
                // Either no entry in mapModifiedTx, or it's worse than mapTx.
                // Increment mi for the next loop iteration.
                ++mi;
            }
        }

        // We skip mapTx entries that are inBlock, and mapModifiedTx shouldn't
        // contain anything that is inBlock.
        assert(!inBlock.count(iter->GetSharedTx()->GetHash()));

        uint64_t packageSize = iter->GetSizeWithAncestors();
        CAmount packageFees = iter->GetModFeesWithAncestors();
        int64_t packageSigOpsCost = iter->GetSigOpCostWithAncestors();
        if (fUsingModified) {
            packageSize = modit->nSizeWithAncestors;
            packageFees = modit->nModFeesWithAncestors;
            packageSigOpsCost = modit->nSigOpCostWithAncestors;
        }

        if (packageFees < m_options.blockMinFeeRate.GetFee(packageSize)) {
            // Everything else we might consider has a lower fee rate
            return;
        }

        if (!TestPackage(packageSize, packageSigOpsCost)) {
            if (fUsingModified) {
                // Since we always look at the best entry in mapModifiedTx,
                // we must erase failed entries so that we can consider the
                // next best entry on the next loop iteration
                mapModifiedTx.get<ancestor_score>().erase(modit);
                failedTx.insert(iter->GetSharedTx()->GetHash());
            }

            ++nConsecutiveFailed;

            if (nConsecutiveFailed > MAX_CONSECUTIVE_FAILURES && nBlockWeight >
                    m_options.nBlockMaxWeight - m_options.coinbase_max_additional_weight) {
                // Give up if we're close to full and haven't succeeded in a while
                break;
            }
            continue;
        }

        auto ancestors{mempool.AssumeCalculateMemPoolAncestors(__func__, *iter, CTxMemPool::Limits::NoLimits(), /*fSearchForParents=*/false)};

        onlyUnconfirmed(ancestors);
        ancestors.insert(iter);

        // Test if all tx's are Final
        if (!TestPackageTransactions(ancestors, nTime)) {
            if (fUsingModified) {
                mapModifiedTx.get<ancestor_score>().erase(modit);
                failedTx.insert(iter->GetSharedTx()->GetHash());
            }
            continue;
        }

        // This transaction will make it in; reset the failed counter.
        nConsecutiveFailed = 0;

        // Package can be added. Sort the entries in a valid order.
        std::vector<CTxMemPool::txiter> sortedEntries;
        SortForBlock(ancestors, sortedEntries);

        for (size_t i = 0; i < sortedEntries.size(); ++i) {
            AddToBlock(sortedEntries[i]);
            // Erase from the modified set, if present
            mapModifiedTx.erase(sortedEntries[i]);
        }

        ++nPackagesSelected;

        // Update transactions that depend on each of these
        nDescendantsUpdated += UpdatePackagesForAdded(mempool, ancestors, mapModifiedTx);
    }
}

void IncrementExtraNonce(CBlock* pblock, const CBlockIndex* pindexPrev, unsigned int& nExtraNonce)
{
    // Update nExtraNonce
    static thread_local uint256 hashPrevBlock;
    if (hashPrevBlock != pblock->hashPrevBlock) {
        nExtraNonce = 0;
        hashPrevBlock = pblock->hashPrevBlock;
    }
    ++nExtraNonce;
    unsigned int nHeight = pindexPrev->nHeight + 1; // Height first in coinbase required for block.version=2
    CMutableTransaction txCoinbase(*pblock->vtx[0]);
    txCoinbase.vin[0].scriptSig = (CScript() << nHeight << CScriptNum(nExtraNonce));
    assert(txCoinbase.vin[0].scriptSig.size() <= 100);

    pblock->vtx[0] = MakeTransactionRef(std::move(txCoinbase));
    pblock->hashMerkleRoot = BlockMerkleRoot(*pblock);
}

// Peercoin/Blackcoin
static bool ProcessBlockFound(const CBlock* pblock, ChainstateManager& chainman)
{
    LogPrintf("%s", pblock->ToString());

    // Found a solution
    {
        LOCK(cs_main);
        BlockValidationState state;
        LogPrint(BCLog::COINSTAKE, "ProcessBlockFound: CheckProofOfStake called, kernel=%s:%d, tx=%s\n",
            pblock->vtx[1]->vin[0].prevout.hash.ToString(), pblock->vtx[1]->vin[0].prevout.n,
            pblock->vtx[1]->GetHash().ToString());
        if (!CheckProofOfStake(&chainman.BlockIndex()[pblock->hashPrevBlock], *pblock->vtx[1], pblock->nBits, state, chainman.ActiveChainstate().CoinsTip(), pblock->vtx[1]->nTime ? pblock->vtx[1]->nTime : pblock->nTime, chainman)) {
            LogError("%s: proof-of-stake checking failed\n", __func__);
            return false;
        }
        

    }

    // Process this block the same as if we had received it from another node
    std::shared_ptr<const CBlock> shared_pblock = std::make_shared<const CBlock>(*pblock);
    if (!chainman.ProcessNewBlock(shared_pblock, true, true, nullptr)) {
        LogError("%s: block not accepted\n", __func__);
        return false;
    }

    return true;
}

#ifdef ENABLE_WALLET
// Wake-on-block: condition variable replaces naive UninterruptibleSleep polling.
// New block arrivals (updatedBlockTip callback) signal cv_new_block to wake
// the staker instantly, eliminating ~0.9s average wasted sleep per block.
bool SleepStaker(CWallet *pwallet, uint64_t milliseconds) {
    std::unique_lock<std::mutex> lock(pwallet->cv_block_mutex);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);

    // Check closing first so StopStake() exits immediately even if a new-block
    // notification is pending, then check m_new_block_arrived before waiting.
    if (pwallet->IsStakeClosing()) {
        return false;
    }
    if (pwallet->m_new_block_arrived.exchange(false)) {
        return true;
    }

    while (std::chrono::steady_clock::now() < deadline) {
        if (pwallet->IsStakeClosing())
            return false;

        auto result = pwallet->cv_new_block.wait_until(lock, deadline);

        if (pwallet->IsStakeClosing())
            return false;

        if (result == std::cv_status::no_timeout) {
            if (pwallet->m_new_block_arrived.exchange(false)) {
                return true;
            }
        }
    }

    return !pwallet->IsStakeClosing();
}

// qtum
bool CanStake() {
    bool canStake = gArgs.GetBoolArg("-staking", DEFAULT_STAKE);

    if (canStake) {
        // Signet is for creating PoW blocks by an authorized signer
        canStake = !Params().GetConsensus().signet_blocks;
    }

    return canStake;
}

// peercoin: sign block
typedef std::vector<unsigned char> valtype;
bool SignBlock(CBlock& block, const CWallet& keystore)
{
    std::vector<valtype> vSolutions;
    const CTxOut& txout = block.IsProofOfStake() ? block.vtx[1]->vout[1] : block.vtx[0]->vout[0];
    TxoutType whichType = Solver(txout.scriptPubKey, vSolutions);

    CPubKey pubkey;
    if (whichType == TxoutType::PUBKEY) {
        pubkey = CPubKey(vSolutions[0]);
    } else if (whichType == TxoutType::NULL_DATA) {
        // OP_RETURN carrier: extract pubkey from first push after OP_RETURN
        const CScript& script = txout.scriptPubKey;
        CScript::const_iterator pc = script.begin();
        opcodetype opcode;
        std::vector<unsigned char> vchPushValue;
        if (!script.GetOp(pc, opcode, vchPushValue) || opcode != OP_RETURN) return false;
        if (!script.GetOp(pc, opcode, vchPushValue)) return false;
        if (!IsCompressedOrUncompressedPubKey(vchPushValue)) return false;
        pubkey = CPubKey(vchPushValue);
    } else {
        return false;
    }

    if (!pubkey.IsValid())
        return false;

    // Sign
    if (keystore.IsLegacy())
    {
        CKey key;
        if (!keystore.GetLegacyScriptPubKeyMan()->GetKey(CKeyID(Hash160(pubkey)), key))
            return false;
        if (key.GetPubKey() != pubkey)
            return false;
        return key.Sign(block.GetHash(), block.vchBlockSig, 0);
    }
    else
    {
        PKHash pkhash(pubkey);
        SigningResult res = keystore.SignBlockHash(block.GetHash(), pkhash, block.vchBlockSig);
        return res == SigningResult::OK;
    }
}

// peercoin

/** RAII guard that clears a wallet's m_staker_active flag when destroyed.
 *  Used so that every exit path from PoSMiner reports the staker as inactive. */
class StakerActiveGuard
{
public:
    explicit StakerActiveGuard(wallet::CWallet* wallet) : m_wallet(wallet) {}
    ~StakerActiveGuard() { m_wallet->m_staker_active.store(false); }
    StakerActiveGuard(const StakerActiveGuard&) = delete;
    StakerActiveGuard& operator=(const StakerActiveGuard&) = delete;
private:
    wallet::CWallet* const m_wallet;
};

void PoSMiner(CWallet *pwallet)
{
    pwallet->WalletLogPrintf("PoSMiner started for proof-of-stake\n");

    // Any exit from this function means the staker is no longer actively searching.
    StakerActiveGuard stakerActiveGuard(pwallet);

    unsigned int nExtraNonce = 0;

    CTxDestination dest;

    // Compute timeout for pos as sqrt(numUTXO)
    unsigned int pos_timio;
    {
        LOCK2(pwallet->cs_wallet, cs_main);
        // blackcoin: use shared SignKey lookup/creation helper (strictly legacy PKHash)
        auto signkey_res = wallet::GetOrCreateSignKey(*pwallet);
        if (!signkey_res) {
            pwallet->WalletLogPrintf("Error in PoSMiner: could not obtain SignKey (%s)\n", util::ErrorString(signkey_res).original);
            pwallet->m_enabled_staking = false;
            return;
        }
        dest = *signkey_res;

        std::vector<std::pair<const CWalletTx*, unsigned int> > vCoins;
        CCoinControl coincontrol;
        AvailableCoinsForStaking(*pwallet, vCoins, &coincontrol);
        pos_timio = gArgs.GetIntArg("-staketimio", DEFAULT_STAKETIMIO) + 30 * sqrt(vCoins.size());
        pwallet->WalletLogPrintf("Set proof-of-stake timeout: %ums for %u UTXOs\n", pos_timio, vCoins.size());
    }

    try {
        while (true)
        {
            // Only clear the active flag while actually waiting for the wallet
            // to become ready to stake; otherwise keep it true across the normal
            // active cycle so the UI/RPC do not flicker on brief wakes.
            while (pwallet->IsLocked() || !pwallet->m_enabled_staking || !pwallet->chain().chainman().m_blockman.m_blockfiles_indexed || pwallet->chain().chainman().m_blockman.m_importing || pwallet->IsScanning()) {
                pwallet->m_staker_active.store(false);
                pwallet->m_last_coin_stake_search_interval.store(0);
                if (!SleepStaker(pwallet, 5000))
                    return;
            }

            // Busy-wait for the network to come online so we don't waste time mining
            // on an obsolete chain. In regtest mode we expect to fly solo.
            if (!Params().MineBlocksOnDemand()) {
                while (pwallet->chain().getNodeCount(ConnectionDirection::Both) == 0 || pwallet->chain().isInitialBlockDownload()) {
                    pwallet->m_staker_active.store(false);
                    pwallet->m_last_coin_stake_search_interval.store(0);
                    if (!SleepStaker(pwallet, 10000))
                        return;
                }
            }

            while (GuessVerificationProgress(Params().TxData(), pwallet->chain().getTip()) < 0.996) {
                pwallet->m_staker_active.store(false);
                pwallet->m_last_coin_stake_search_interval.store(0);
                pwallet->WalletLogPrintf("Staker thread sleeps while sync at %f\n", GuessVerificationProgress(Params().TxData(), pwallet->chain().getTip()));
                if (!SleepStaker(pwallet, 10000))
                    return;
            }

            // From here the staker is enabled, connected, synced, and actively
            // cycling through PoS windows. Keep the flag true across the normal
            // boundary sleeps so the UI/RPC do not flicker on brief wakes.
            pwallet->m_staker_active.store(true);

            //
            // Create new block
            //
            CBlockIndex* pindexPrev{nullptr};
            bool fPoSCancel{false};
            int64_t pFees{0};
            CBlock *pblock;
            std::unique_ptr<CBlockTemplate> pblocktemplate;

            {
                LOCK2(pwallet->cs_wallet, cs_main);

                // Read tip under cs_main so pindexPrev matches the tip CreateNewBlock() builds on
                pindexPrev = pwallet->chain().getTip();

                // Clear stale wake-up flag under lock
                pwallet->m_new_block_arrived.store(false);

                try {
                    BlockAssembler::Options options;
                    ApplyArgsManOptions(gArgs, options);
                    pblocktemplate = BlockAssembler{pwallet->chain().chainman().ActiveChainstate(), &pwallet->chain().mempool(), options}.CreateNewBlock(GetScriptForDestination(dest), pwallet, &fPoSCancel, &pFees, dest);
                }
                catch (const std::runtime_error &e)
                {
                    pwallet->WalletLogPrintf("PoSMiner runtime error: %s\n", e.what());
                    continue;
                }
            }

            if (!pblocktemplate.get())
            {
                if (fPoSCancel == true)
                {
                    int64_t sleepTime = MsUntilNextWindow(Params().GetConsensus(), pindexPrev->GetMedianTimePast());

                    if (!SleepStaker(pwallet, sleepTime))
                        return;

                    continue;
                }
                pwallet->WalletLogPrintf("Error in PoSMiner: Keypool ran out, please call keypoolrefill before restarting the mining thread\n");
                pwallet->m_enabled_staking = false;
                if (!SleepStaker(pwallet, 10000))
                    return;

                return;
            }
            pblock = &pblocktemplate->block;
            IncrementExtraNonce(pblock, pindexPrev, nExtraNonce);

            // peercoin: if proof-of-stake block found then process block
            if (pblock->IsProofOfStake())
            {
                {
                    LOCK2(pwallet->cs_wallet, cs_main);
                    if (!SignBlock(*pblock, *pwallet))
                    {
                        pwallet->WalletLogPrintf("PoSMiner: failed to sign PoS block\n");
                        continue;
                    }
                }
                pwallet->WalletLogPrintf("PoSMiner: proof-of-stake block found %s\n", pblock->GetHash().ToString());
                ProcessBlockFound(pblock, pwallet->chain().chainman());
                // Rest after successful block
                const int64_t tipMtp = WITH_LOCK(cs_main, const CBlockIndex* tip = pwallet->chain().getTip(); return tip ? tip->GetMedianTimePast() : pblock->GetBlockTime());
                uint64_t stakerRestTime = MsUntilNextWindow(Params().GetConsensus(), tipMtp);
                if (!SleepStaker(pwallet, stakerRestTime))
                    return;
                continue;
            }
            if (!SleepStaker(pwallet, pos_timio))
                return;
        }
    }
    catch (const std::runtime_error &e)
    {
        pwallet->WalletLogPrintf("PoSMiner: runtime error: %s\n", e.what());
        return;
    }
}

// peercoin: stake miner thread
void static ThreadStakeMiner(CWallet *pwallet)
{
    pwallet->WalletLogPrintf("ThreadStakeMiner started\n");
    while (true) {
        try {
            PoSMiner(pwallet);
            break;
        }
        catch (std::exception& e) {
            PrintExceptionContinue(&e, "ThreadStakeMiner()");
        } catch (...) {
            PrintExceptionContinue(nullptr, "ThreadStakeMiner()");
        }
        // Back off and respect StopStake()/shutdown if PoSMiner exits via exception
        if (!SleepStaker(pwallet, 5000))
            break;
    }
    pwallet->WalletLogPrintf("ThreadStakeMiner stopped\n");
}

// qtum
void StakeCoins(bool fStake, CWallet *pwallet, std::unique_ptr<std::vector<std::thread>>& threadStakeMinerGroup)
{
    // If threadStakeMinerGroup is initialized join all threads and clear the vector
    if (threadStakeMinerGroup) {
        for (std::thread& thread : *threadStakeMinerGroup)
            if (thread.joinable()) thread.join();
        threadStakeMinerGroup->clear();
    }

    if (fStake) {
        threadStakeMinerGroup = std::make_unique<std::vector<std::thread>>();
        threadStakeMinerGroup->emplace_back(std::thread(
            &util::TraceThread,
            strprintf("stake-%s", pwallet->GetName()),
            [pwallet] { ThreadStakeMiner(pwallet); }));
    }
}
#endif

} // namespace node
