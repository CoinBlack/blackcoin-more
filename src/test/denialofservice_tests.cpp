// Copyright (c) 2011-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Unit tests for denial-of-service detection/prevention code

#include <addrman.h>
#include <banman.h>
#include <chainparams.h>
#include <common/args.h>
#include <net.h>
#include <net_processing.h>
#include <netmessagemaker.h>
#include <pubkey.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <serialize.h>
#include <test/util/net.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <timedata.h>
#include <util/string.h>
#include <util/time.h>
#include <validation.h>

#include <array>
#include <stdint.h>

#include <boost/test/unit_test.hpp>

static CService ip(uint32_t i)
{
    struct in_addr s;
    s.s_addr = i;
    return CService(CNetAddr(s), Params().GetDefaultPort());
}

BOOST_FIXTURE_TEST_SUITE(denialofservice_tests, TestingSetup)

// Test eviction of an outbound peer whose chain never advances
// Mock a node connection, and use mocktime to simulate a peer
// which never sends any headers messages.  PeerLogic should
// decide to evict that outbound peer, after the appropriate timeouts.
// Note that we protect 4 outbound nodes from being subject to
// this logic; this test takes advantage of that protection only
// being applied to nodes which send headers with sufficient
// work.
BOOST_AUTO_TEST_CASE(outbound_slow_chain_eviction)
{
    LOCK(NetEventsInterface::g_msgproc_mutex);

    ConnmanTestMsg& connman = static_cast<ConnmanTestMsg&>(*m_node.connman);
    // Disable inactivity checks for this test to avoid interference
    connman.SetPeerConnectTimeout(99999s);
    PeerManager& peerman = *m_node.peerman;

    // Mock an outbound peer
    CAddress addr1(ip(0xa0b0c001), NODE_NONE);
    NodeId id{0};
    CNode dummyNode1{id++,
                     /*sock=*/nullptr,
                     addr1,
                     /*nKeyedNetGroupIn=*/0,
                     /*nLocalHostNonceIn=*/0,
                     CAddress(),
                     /*addrNameIn=*/"",
                     ConnectionType::OUTBOUND_FULL_RELAY,
                     /*inbound_onion=*/false};

    connman.Handshake(
        /*node=*/dummyNode1,
        /*successfully_connected=*/true,
        /*remote_services=*/ServiceFlags(NODE_NETWORK | NODE_WITNESS),
        /*local_services=*/ServiceFlags(NODE_NETWORK | NODE_WITNESS),
        /*version=*/PROTOCOL_VERSION,
        /*relay_txs=*/true);
    TestOnlyResetTimeData();

    // This test requires that we have a chain with non-zero work.
    {
        LOCK(cs_main);
        BOOST_CHECK(m_node.chainman->ActiveChain().Tip() != nullptr);
        BOOST_CHECK(m_node.chainman->ActiveChain().Tip()->nChainWork > 0);
    }

    // Test starts here
    BOOST_CHECK(peerman.SendMessages(&dummyNode1)); // should result in getheaders

    {
        LOCK(dummyNode1.cs_vSend);
        const auto& [to_send, _more, _msg_type] = dummyNode1.m_transport->GetBytesToSend(false);
        BOOST_CHECK(!to_send.empty());
    }
    connman.FlushSendBuffer(dummyNode1);

    int64_t nStartTime = GetTime();
    // Wait 21 minutes
    SetMockTime(nStartTime+21*60);
    BOOST_CHECK(peerman.SendMessages(&dummyNode1)); // should result in getheaders
    {
        LOCK(dummyNode1.cs_vSend);
        const auto& [to_send, _more, _msg_type] = dummyNode1.m_transport->GetBytesToSend(false);
        BOOST_CHECK(!to_send.empty());
    }
    // Wait 3 more minutes
    SetMockTime(nStartTime+24*60);
    BOOST_CHECK(peerman.SendMessages(&dummyNode1)); // should result in disconnect
    BOOST_CHECK(dummyNode1.fDisconnect == true);

    peerman.FinalizeNode(dummyNode1);
}

static void AddRandomOutboundPeer(NodeId& id, std::vector<CNode*>& vNodes, PeerManager& peerLogic, ConnmanTestMsg& connman, ConnectionType connType, bool onion_peer = false)
{
    CAddress addr;

    if (onion_peer) {
        auto tor_addr{g_insecure_rand_ctx.randbytes(ADDR_TORV3_SIZE)};
        BOOST_REQUIRE(addr.SetSpecial(OnionToString(tor_addr)));
    }

    while (!addr.IsRoutable()) {
        addr = CAddress(ip(g_insecure_rand_ctx.randbits(32)), NODE_NONE);
    }

    vNodes.emplace_back(new CNode{id++,
                                  /*sock=*/nullptr,
                                  addr,
                                  /*nKeyedNetGroupIn=*/0,
                                  /*nLocalHostNonceIn=*/0,
                                  CAddress(),
                                  /*addrNameIn=*/"",
                                  connType,
                                  /*inbound_onion=*/false});
    CNode &node = *vNodes.back();
    node.SetCommonVersion(PROTOCOL_VERSION);

    peerLogic.InitializeNode(node, ServiceFlags(NODE_NETWORK | NODE_WITNESS));
    node.fSuccessfullyConnected = true;

    connman.AddTestNode(node);
}

BOOST_AUTO_TEST_CASE(stale_tip_peer_management)
{
    NodeId id{0};
    auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerLogic = PeerManager::make(*connman, *m_node.addrman, nullptr, *m_node.chainman, *m_node.mempool, {});

    constexpr int max_outbound_full_relay = MAX_OUTBOUND_FULL_RELAY_CONNECTIONS;
    CConnman::Options options;
    options.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
    options.m_max_outbound_full_relay = max_outbound_full_relay;
    options.nMaxFeeler = MAX_FEELER_CONNECTIONS;

    const auto time_init{GetTime<std::chrono::seconds>()};
    SetMockTime(time_init);
    const auto time_later{time_init + std::max(3 * std::chrono::seconds{m_node.chainman->GetConsensus().nTargetSpacing}, std::chrono::seconds{10min}) + 1s}; // blackcoin: must exceed STALE_CHECK_INTERVAL (10min)
    connman->Init(options);
    std::vector<CNode *> vNodes;

    // Mock some outbound peers
    for (int i = 0; i < max_outbound_full_relay; ++i) {
        AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::OUTBOUND_FULL_RELAY);
    }

    peerLogic->CheckForStaleTipAndEvictPeers();

    // No nodes should be marked for disconnection while we have no extra peers
    for (const CNode *node : vNodes) {
        BOOST_CHECK(node->fDisconnect == false);
    }

    SetMockTime(time_later);

    // Now tip should definitely be stale, and we should look for an extra
    // outbound peer
    peerLogic->CheckForStaleTipAndEvictPeers();
    BOOST_CHECK(connman->GetTryNewOutboundPeer());

    // Still no peers should be marked for disconnection
    for (const CNode *node : vNodes) {
        BOOST_CHECK(node->fDisconnect == false);
    }

    // If we add one more peer, something should get marked for eviction
    // on the next check (since we're mocking the time to be in the future, the
    // required time connected check should be satisfied).
    SetMockTime(time_init);
    AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::OUTBOUND_FULL_RELAY);
    SetMockTime(time_later);

    peerLogic->CheckForStaleTipAndEvictPeers();
    for (int i = 0; i < max_outbound_full_relay; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    // Last added node should get marked for eviction
    BOOST_CHECK(vNodes.back()->fDisconnect == true);

    vNodes.back()->fDisconnect = false;

    // Update the last announced block time for the last
    // peer, and check that the next newest node gets evicted.
    peerLogic->UpdateLastBlockAnnounceTime(vNodes.back()->GetId(), GetTime());

    peerLogic->CheckForStaleTipAndEvictPeers();
    for (int i = 0; i < max_outbound_full_relay - 1; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    BOOST_CHECK(vNodes[max_outbound_full_relay-1]->fDisconnect == true);
    BOOST_CHECK(vNodes.back()->fDisconnect == false);

    vNodes[max_outbound_full_relay - 1]->fDisconnect = false;

    // Add an onion peer, that will be protected because it is the only one for
    // its network, so another peer gets disconnected instead.
    SetMockTime(time_init);
    AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::OUTBOUND_FULL_RELAY, /*onion_peer=*/true);
    SetMockTime(time_later);
    peerLogic->CheckForStaleTipAndEvictPeers();

    for (int i = 0; i < max_outbound_full_relay - 2; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    BOOST_CHECK(vNodes[max_outbound_full_relay - 2]->fDisconnect == false);
    BOOST_CHECK(vNodes[max_outbound_full_relay - 1]->fDisconnect == true);
    BOOST_CHECK(vNodes[max_outbound_full_relay]->fDisconnect == false);

    // Add a second onion peer which won't be protected
    SetMockTime(time_init);
    AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::OUTBOUND_FULL_RELAY, /*onion_peer=*/true);
    SetMockTime(time_later);
    peerLogic->CheckForStaleTipAndEvictPeers();

    BOOST_CHECK(vNodes.back()->fDisconnect == true);

    for (const CNode *node : vNodes) {
        peerLogic->FinalizeNode(*node);
    }

    connman->ClearTestNodes();
}

BOOST_AUTO_TEST_CASE(block_relay_only_eviction)
{
    NodeId id{0};
    auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerLogic = PeerManager::make(*connman, *m_node.addrman, nullptr, *m_node.chainman, *m_node.mempool, {});

    constexpr int max_outbound_block_relay{MAX_BLOCK_RELAY_ONLY_CONNECTIONS};
    constexpr int64_t MINIMUM_CONNECT_TIME{30};
    CConnman::Options options;
    options.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
    options.m_max_outbound_full_relay = MAX_OUTBOUND_FULL_RELAY_CONNECTIONS;
    options.m_max_outbound_block_relay = max_outbound_block_relay;

    connman->Init(options);
    std::vector<CNode*> vNodes;

    // Add block-relay-only peers up to the limit
    for (int i = 0; i < max_outbound_block_relay; ++i) {
        AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::BLOCK_RELAY);
    }
    peerLogic->CheckForStaleTipAndEvictPeers();

    for (int i = 0; i < max_outbound_block_relay; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }

    // Add an extra block-relay-only peer breaking the limit (mocks logic in ThreadOpenConnections)
    AddRandomOutboundPeer(id, vNodes, *peerLogic, *connman, ConnectionType::BLOCK_RELAY);
    peerLogic->CheckForStaleTipAndEvictPeers();

    // The extra peer should only get marked for eviction after MINIMUM_CONNECT_TIME
    for (int i = 0; i < max_outbound_block_relay; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    BOOST_CHECK(vNodes.back()->fDisconnect == false);

    SetMockTime(GetTime() + MINIMUM_CONNECT_TIME + 1);
    peerLogic->CheckForStaleTipAndEvictPeers();
    for (int i = 0; i < max_outbound_block_relay; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    BOOST_CHECK(vNodes.back()->fDisconnect == true);

    // Update the last block time for the extra peer,
    // and check that the next youngest peer gets evicted.
    vNodes.back()->fDisconnect = false;
    vNodes.back()->m_last_block_time = GetTime<std::chrono::seconds>();

    peerLogic->CheckForStaleTipAndEvictPeers();
    for (int i = 0; i < max_outbound_block_relay - 1; ++i) {
        BOOST_CHECK(vNodes[i]->fDisconnect == false);
    }
    BOOST_CHECK(vNodes[max_outbound_block_relay - 1]->fDisconnect == true);
    BOOST_CHECK(vNodes.back()->fDisconnect == false);

    for (const CNode* node : vNodes) {
        peerLogic->FinalizeNode(*node);
    }
    connman->ClearTestNodes();
}

BOOST_AUTO_TEST_CASE(peer_discouragement)
{
    LOCK(NetEventsInterface::g_msgproc_mutex);

    auto banman = std::make_unique<BanMan>(m_args.GetDataDirBase() / "banlist", nullptr, DEFAULT_MISBEHAVING_BANTIME);
    auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerLogic = PeerManager::make(*connman, *m_node.addrman, banman.get(), *m_node.chainman, *m_node.mempool, {});

    CNetAddr tor_netaddr;
    BOOST_REQUIRE(
        tor_netaddr.SetSpecial("pg6mmjiyjmcrsslvykfwnntlaru7p5svn6y2ymmju6nubxndf4pscryd.onion"));
    const CService tor_service{tor_netaddr, Params().GetDefaultPort()};

    const std::array<CAddress, 3> addr{CAddress{ip(0xa0b0c001), NODE_NONE},
                                       CAddress{ip(0xa0b0c002), NODE_NONE},
                                       CAddress{tor_service, NODE_NONE}};

    const CNetAddr other_addr{ip(0xa0b0ff01)}; // Not any of addr[].

    std::array<CNode*, 3> nodes;

    banman->ClearBanned();
    NodeId id{0};
    nodes[0] = new CNode{id++,
                         /*sock=*/nullptr,
                         addr[0],
                         /*nKeyedNetGroupIn=*/0,
                         /*nLocalHostNonceIn=*/0,
                         CAddress(),
                         /*addrNameIn=*/"",
                         ConnectionType::INBOUND,
                         /*inbound_onion=*/false};
    nodes[0]->SetCommonVersion(PROTOCOL_VERSION);
    peerLogic->InitializeNode(*nodes[0], NODE_NETWORK);
    nodes[0]->fSuccessfullyConnected = true;
    connman->AddTestNode(*nodes[0]);
    peerLogic->UnitTestMisbehaving(nodes[0]->GetId(), DISCOURAGEMENT_THRESHOLD); // Should be discouraged
    BOOST_CHECK(peerLogic->SendMessages(nodes[0]));

    BOOST_CHECK(banman->IsDiscouraged(addr[0]));
    BOOST_CHECK(nodes[0]->fDisconnect);
    BOOST_CHECK(!banman->IsDiscouraged(other_addr)); // Different address, not discouraged

    nodes[1] = new CNode{id++,
                         /*sock=*/nullptr,
                         addr[1],
                         /*nKeyedNetGroupIn=*/1,
                         /*nLocalHostNonceIn=*/1,
                         CAddress(),
                         /*addrNameIn=*/"",
                         ConnectionType::INBOUND,
                         /*inbound_onion=*/false};
    nodes[1]->SetCommonVersion(PROTOCOL_VERSION);
    peerLogic->InitializeNode(*nodes[1], NODE_NETWORK);
    nodes[1]->fSuccessfullyConnected = true;
    connman->AddTestNode(*nodes[1]);
    peerLogic->UnitTestMisbehaving(nodes[1]->GetId(), DISCOURAGEMENT_THRESHOLD - 1);
    BOOST_CHECK(peerLogic->SendMessages(nodes[1]));
    // [0] is still discouraged/disconnected.
    BOOST_CHECK(banman->IsDiscouraged(addr[0]));
    BOOST_CHECK(nodes[0]->fDisconnect);
    // [1] is not discouraged/disconnected yet.
    BOOST_CHECK(!banman->IsDiscouraged(addr[1]));
    BOOST_CHECK(!nodes[1]->fDisconnect);
    peerLogic->UnitTestMisbehaving(nodes[1]->GetId(), 1); // [1] reaches discouragement threshold
    BOOST_CHECK(peerLogic->SendMessages(nodes[1]));
    // Expect both [0] and [1] to be discouraged/disconnected now.
    BOOST_CHECK(banman->IsDiscouraged(addr[0]));
    BOOST_CHECK(nodes[0]->fDisconnect);
    BOOST_CHECK(banman->IsDiscouraged(addr[1]));
    BOOST_CHECK(nodes[1]->fDisconnect);

    // Make sure non-IP peers are discouraged and disconnected properly.

    nodes[2] = new CNode{id++,
                         /*sock=*/nullptr,
                         addr[2],
                         /*nKeyedNetGroupIn=*/1,
                         /*nLocalHostNonceIn=*/1,
                         CAddress(),
                         /*addrNameIn=*/"",
                         ConnectionType::OUTBOUND_FULL_RELAY,
                         /*inbound_onion=*/false};
    nodes[2]->SetCommonVersion(PROTOCOL_VERSION);
    peerLogic->InitializeNode(*nodes[2], NODE_NETWORK);
    nodes[2]->fSuccessfullyConnected = true;
    connman->AddTestNode(*nodes[2]);
    peerLogic->UnitTestMisbehaving(nodes[2]->GetId(), DISCOURAGEMENT_THRESHOLD);
    BOOST_CHECK(peerLogic->SendMessages(nodes[2]));
    BOOST_CHECK(banman->IsDiscouraged(addr[0]));
    BOOST_CHECK(banman->IsDiscouraged(addr[1]));
    BOOST_CHECK(banman->IsDiscouraged(addr[2]));
    BOOST_CHECK(nodes[0]->fDisconnect);
    BOOST_CHECK(nodes[1]->fDisconnect);
    BOOST_CHECK(nodes[2]->fDisconnect);

    for (CNode* node : nodes) {
        peerLogic->FinalizeNode(*node);
    }
    connman->ClearTestNodes();
}

BOOST_AUTO_TEST_CASE(DoS_bantime)
{
    LOCK(NetEventsInterface::g_msgproc_mutex);

    auto banman = std::make_unique<BanMan>(m_args.GetDataDirBase() / "banlist", nullptr, DEFAULT_MISBEHAVING_BANTIME);
    auto connman = std::make_unique<CConnman>(0x1337, 0x1337, *m_node.addrman, *m_node.netgroupman, Params());
    auto peerLogic = PeerManager::make(*connman, *m_node.addrman, banman.get(), *m_node.chainman, *m_node.mempool, {});

    banman->ClearBanned();
    int64_t nStartTime = GetTime();
    SetMockTime(nStartTime); // Overrides future calls to GetTime()

    CAddress addr(ip(0xa0b0c001), NODE_NONE);
    NodeId id{0};
    CNode dummyNode{id++,
                    /*sock=*/nullptr,
                    addr,
                    /*nKeyedNetGroupIn=*/4,
                    /*nLocalHostNonceIn=*/4,
                    CAddress(),
                    /*addrNameIn=*/"",
                    ConnectionType::INBOUND,
                    /*inbound_onion=*/false};
    dummyNode.SetCommonVersion(PROTOCOL_VERSION);
    peerLogic->InitializeNode(dummyNode, NODE_NETWORK);
    dummyNode.fSuccessfullyConnected = true;

    peerLogic->UnitTestMisbehaving(dummyNode.GetId(), DISCOURAGEMENT_THRESHOLD);
    BOOST_CHECK(peerLogic->SendMessages(&dummyNode));
    BOOST_CHECK(banman->IsDiscouraged(addr));

    peerLogic->FinalizeNode(dummyNode);
}

// blackcoin: -blockunknownservices
BOOST_AUTO_TEST_CASE(block_unknown_services)
{
    LOCK(NetEventsInterface::g_msgproc_mutex);

    // 1. Default and boundary check: bits 0-23 and 32-63 allowed; bits 24-31 forbidden.
    BOOST_CHECK(DEFAULT_BLOCK_UNKNOWN_SERVICES);
    for (int bit = 0; bit < 64; ++bit) {
        const ServiceFlags flag = ServiceFlags(1ULL << bit);
        const bool expected_forbidden = (bit >= 24 && bit <= 31);
        BOOST_CHECK_EQUAL(HasForbiddenServiceBits(flag), expected_forbidden);
    }

    SetMockTime(1700000000);
    const ServiceFlags clean_services = ServiceFlags(NODE_NETWORK | NODE_WITNESS);
    const ServiceFlags forbidden_services = ServiceFlags(NODE_NETWORK | NODE_WITNESS | (1ULL << 24));
    const CNetMsgMaker msg_maker{PROTOCOL_VERSION};

    auto has_queued_msg = [](CNode& node, const std::string& type) {
        LOCK(node.cs_vSend);
        const auto& [to_send, _more, msg_type] = node.m_transport->GetBytesToSend(false);
        if (!to_send.empty() && msg_type == type) return true;
        for (const auto& msg : node.vSendMsg) {
            if (msg.m_type == type) return true;
        }
        return false;
    };

    auto find_in_addrman = [](const AddrMan& am, const CService& target) -> std::optional<CAddress> {
        for (const CAddress& entry : am.GetAddr(0, 0, std::nullopt)) {
            if (static_cast<CService>(entry) == target) return entry;
        }
        return std::nullopt;
    };

    // 2. Default settings (block_unknown_services == true)
    {
        AddrMan addrman{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
        auto banman = std::make_unique<BanMan>(m_args.GetDataDirBase() / "banlist_bus_on", nullptr, DEFAULT_MISBEHAVING_BANTIME);
        auto connman = std::make_unique<ConnmanTestMsg>(0x1337, 0x1337, addrman, *m_node.netgroupman, Params());
        PeerManager::Options pm_opts;
        BOOST_CHECK(pm_opts.block_unknown_services);
        auto peerLogic = PeerManager::make(*connman, addrman, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);

        CConnman::Options conn_opts;
        conn_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
        conn_opts.m_msgproc = peerLogic.get();
        conn_opts.m_banman = banman.get();
        connman->Init(conn_opts);
        connman->SetPeerConnectTimeout(99999s);

        NodeId id{0};
        const CNetAddr source{ip(0x01010109)};

        // 2a. Inbound bit-24 peer is disconnected and discouraged.
        {
            const CAddress addr{ip(0x01010101), NODE_NONE};
            CNode node{id++, nullptr, addr, 0, 0, CAddress(), "", ConnectionType::INBOUND, false};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(node.fDisconnect);
            BOOST_CHECK(!node.fSuccessfullyConnected);
            BOOST_CHECK(banman->IsDiscouraged(addr));
            peerLogic->FinalizeNode(node);
        }

        // 2b. Outbound bit-24 peer already in addrman updates SetServices(), then disconnects and discourages.
        {
            const CService svc{ip(0x02020202)};
            BOOST_REQUIRE(addrman.Add({CAddress{svc, clean_services, Now<NodeSeconds>()}}, source));
            CNode node{id++, nullptr, CAddress{svc, clean_services}, 0, 0, CAddress(), "", ConnectionType::OUTBOUND_FULL_RELAY, false};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(node.fDisconnect);
            BOOST_CHECK(!node.fSuccessfullyConnected);
            BOOST_CHECK(banman->IsDiscouraged(svc));
            const auto entry = find_in_addrman(addrman, svc);
            BOOST_REQUIRE(entry.has_value());
            BOOST_CHECK(HasForbiddenServiceBits(entry->nServices));
            peerLogic->FinalizeNode(node);
        }

        // 2c. Inbound NoBan peer with bit 24 stays connected and is not discouraged.
        {
            const CAddress addr{ip(0x03030303), NODE_NONE};
            CNodeOptions opts;
            opts.permission_flags = NetPermissionFlags::NoBan;
            CNode node{id++, nullptr, addr, 0, 0, CAddress(), "", ConnectionType::INBOUND, false, std::move(opts)};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(!node.fDisconnect);
            BOOST_CHECK(node.fSuccessfullyConnected);
            BOOST_CHECK(!banman->IsDiscouraged(addr));
            peerLogic->FinalizeNode(node);
        }

        // 2d. Outbound NoBan peer with bit 24 stays connected (catches HasAllDesirableServiceFlags regressions).
        {
            const CAddress addr{ip(0x04040404), clean_services};
            CNodeOptions opts;
            opts.permission_flags = NetPermissionFlags::NoBan;
            CNode node{id++, nullptr, addr, 0, 0, CAddress(), "", ConnectionType::OUTBOUND_FULL_RELAY, false, std::move(opts)};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(!node.fDisconnect);
            BOOST_CHECK(node.fSuccessfullyConnected);
            BOOST_CHECK(!banman->IsDiscouraged(addr));
            peerLogic->FinalizeNode(node);
        }

        // 2e. Manual (addnode) bit-24 peer absent from addrman stays connected and is not inserted.
        {
            const CService svc{ip(0x05050505)};
            CNode node{id++, nullptr, CAddress{svc, NODE_NONE}, 0, 0, CAddress(), "", ConnectionType::MANUAL, false};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(!node.fDisconnect);
            BOOST_CHECK(node.fSuccessfullyConnected);
            BOOST_CHECK(!banman->IsDiscouraged(svc));
            BOOST_CHECK(!find_in_addrman(addrman, svc).has_value());
            peerLogic->FinalizeNode(node);
        }

        // 2f. Manual (addnode) bit-24 peer already present in addrman stays connected and updates SetServices().
        {
            const CService svc{ip(0x06060606)};
            BOOST_REQUIRE(addrman.Add({CAddress{svc, clean_services, Now<NodeSeconds>()}}, source));
            CNode node{id++, nullptr, CAddress{svc, clean_services}, 0, 0, CAddress(), "", ConnectionType::MANUAL, false};
            connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
            BOOST_CHECK(!node.fDisconnect);
            BOOST_CHECK(node.fSuccessfullyConnected);
            BOOST_CHECK(!banman->IsDiscouraged(svc));
            const auto entry = find_in_addrman(addrman, svc);
            BOOST_REQUIRE(entry.has_value());
            BOOST_CHECK(HasForbiddenServiceBits(entry->nServices));
            peerLogic->FinalizeNode(node);
        }

        // 2g. ADDR gossip drops bit-24 records while keeping clean records.
        {
            const CService clean_gossip{ip(0x07070707)};
            const CService bad_gossip{ip(0x08080808)};
            CNodeOptions opts;
            opts.permission_flags = NetPermissionFlags::Addr;
            CNode honest{id++, nullptr, CAddress{ip(0x09090909), clean_services}, 0, 0, CAddress(), "", ConnectionType::INBOUND, false, std::move(opts)};
            connman->Handshake(honest, true, clean_services, clean_services, PROTOCOL_VERSION, true);
            connman->FlushSendBuffer(honest);
            const std::vector<CAddress> addrs{
                CAddress{clean_gossip, clean_services, Now<NodeSeconds>()},
                CAddress{bad_gossip, forbidden_services, Now<NodeSeconds>()},
            };
            connman->ReceiveMsgFrom(honest, msg_maker.Make(NetMsgType::ADDR, CAddress::V1_NETWORK(addrs)));
            honest.fPauseSend = false;
            connman->ProcessMessagesOnce(honest);
            BOOST_CHECK(find_in_addrman(addrman, clean_gossip).has_value());
            BOOST_CHECK(!find_in_addrman(addrman, bad_gossip).has_value());
            peerLogic->FinalizeNode(honest);
        }

        // 2h. GETADDR skips pre-existing polluted addrman entries while still serving clean ones.
        // Note: MAX_PCT_ADDR_TO_SEND is 23%, so at least 5 entries are needed for GetAddr() to return >= 1 entry.
        {
            // Only forbidden entries exist -> GetAddr() returns them, GETADDR filter skips them all.
            AddrMan bad_am{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
            auto bad_connman = std::make_unique<ConnmanTestMsg>(0x1338, 0x1338, bad_am, *m_node.netgroupman, Params());
            auto bad_peerman = PeerManager::make(*bad_connman, bad_am, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);
            CConnman::Options ga_opts;
            ga_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
            ga_opts.m_msgproc = bad_peerman.get();
            ga_opts.m_banman = banman.get();
            bad_connman->Init(ga_opts);
            bad_connman->SetPeerConnectTimeout(99999s);

            for (uint32_t i = 1; i <= 10; ++i) {
                const CAddress legacy_bad{ip(0x11110000 | (i << 8) | 1), forbidden_services, Now<NodeSeconds>()};
                BOOST_REQUIRE(bad_am.Add({legacy_bad}, source));
                bad_am.Good(legacy_bad, Now<NodeSeconds>());
            }
            BOOST_REQUIRE(!bad_am.GetAddr(1000, 23, std::nullopt).empty());

            CNodeOptions opts_a;
            opts_a.permission_flags = NetPermissionFlags::Addr;
            CNode peer_a{id++, nullptr, CAddress{ip(0x12121201), clean_services}, 0, 0, CAddress(), "", ConnectionType::INBOUND, false, std::move(opts_a)};
            bad_connman->Handshake(peer_a, true, clean_services, clean_services, PROTOCOL_VERSION, true);
            bad_connman->FlushSendBuffer(peer_a);
            bad_connman->ReceiveMsgFrom(peer_a, msg_maker.Make(NetMsgType::GETADDR));
            peer_a.fPauseSend = false;
            bad_connman->ProcessMessagesOnce(peer_a);
            SetMockTime(GetTime() + 3600);
            BOOST_CHECK(bad_peerman->SendMessages(&peer_a));
            BOOST_CHECK(!has_queued_msg(peer_a, NetMsgType::ADDR));
            bad_peerman->FinalizeNode(peer_a);

            // Mixed clean + polluted addrman (8 forbidden + 2 clean = 10 total, 23% quota = 2):
            // verify GetAddr(exclude_forbidden_services=true) returns both clean entries without
            // polluted entries consuming the quota, while exclude_forbidden_services=false stays
            // unfiltered for RPC diagnostics (getnodeaddresses).
            auto populate_mixed = [&](AddrMan& am, uint32_t base) {
                for (uint32_t i = 1; i <= 8; ++i) {
                    const CAddress bad_entry{ip(base | (i << 8) | 1), forbidden_services, Now<NodeSeconds>()};
                    BOOST_REQUIRE(am.Add({bad_entry}, source));
                    am.Good(bad_entry, Now<NodeSeconds>());
                }
                for (uint32_t i = 9; i <= 10; ++i) {
                    const CAddress clean_entry{ip(base | (i << 8) | 1), clean_services, Now<NodeSeconds>()};
                    BOOST_REQUIRE(am.Add({clean_entry}, source));
                    am.Good(clean_entry, Now<NodeSeconds>());
                }
            };

            // 2h-i. Direct GETADDR path (with NetPermissionFlags::Addr) on mixed addrman.
            {
                AddrMan mixed_direct_am{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
                auto md_connman = std::make_unique<ConnmanTestMsg>(0x133a, 0x133a, mixed_direct_am, *m_node.netgroupman, Params());
                auto md_peerman = PeerManager::make(*md_connman, mixed_direct_am, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);
                CConnman::Options md_opts;
                md_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
                md_opts.m_msgproc = md_peerman.get();
                md_opts.m_banman = banman.get();
                md_connman->Init(md_opts);
                md_connman->SetPeerConnectTimeout(99999s);

                populate_mixed(mixed_direct_am, 0x13130000);

                // Unfiltered GetAddr (RPC diagnostic default) returns all 10 entries.
                const auto unfiltered = mixed_direct_am.GetAddr(0, 0, std::nullopt, /*exclude_forbidden_services=*/false);
                BOOST_CHECK_EQUAL(unfiltered.size(), 10U);

                // Filtered GetAddr with 23% quota (= 2) returns both clean entries, none forbidden.
                const auto filtered_res = mixed_direct_am.GetAddr(1000, 23, std::nullopt, /*exclude_forbidden_services=*/true);
                BOOST_CHECK_EQUAL(filtered_res.size(), 2U);
                for (const CAddress& entry : filtered_res) {
                    BOOST_CHECK(!HasForbiddenServiceBits(entry.nServices));
                }

                CNodeOptions opts_b;
                opts_b.permission_flags = NetPermissionFlags::Addr;
                CNode peer_b{id++, nullptr, CAddress{ip(0x14141401), clean_services}, 0, 0, CAddress(), "", ConnectionType::INBOUND, false, std::move(opts_b)};
                md_connman->Handshake(peer_b, true, clean_services, clean_services, PROTOCOL_VERSION, true);
                md_connman->FlushSendBuffer(peer_b);
                md_connman->ReceiveMsgFrom(peer_b, msg_maker.Make(NetMsgType::GETADDR));
                peer_b.fPauseSend = false;
                md_connman->ProcessMessagesOnce(peer_b);
                SetMockTime(GetTime() + 3600);
                BOOST_CHECK(md_peerman->SendMessages(&peer_b));
                BOOST_CHECK(has_queued_msg(peer_b, NetMsgType::ADDR));
                md_peerman->FinalizeNode(peer_b);
            }

            // 2h-ii. Cached GETADDR path (without NetPermissionFlags::Addr) on mixed addrman.
            {
                AddrMan mixed_cached_am{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
                auto mc_connman = std::make_unique<ConnmanTestMsg>(0x133b, 0x133b, mixed_cached_am, *m_node.netgroupman, Params());
                auto mc_peerman = PeerManager::make(*mc_connman, mixed_cached_am, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);
                CConnman::Options mc_opts;
                mc_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
                mc_opts.m_msgproc = mc_peerman.get();
                mc_opts.m_banman = banman.get();
                mc_connman->Init(mc_opts);
                mc_connman->SetPeerConnectTimeout(99999s);

                populate_mixed(mixed_cached_am, 0x15150000);

                CNode peer_c{id++, nullptr, CAddress{ip(0x16161601), clean_services}, 0, 0, CAddress(), "", ConnectionType::INBOUND, false};
                mc_connman->Handshake(peer_c, true, clean_services, clean_services, PROTOCOL_VERSION, true);
                mc_connman->FlushSendBuffer(peer_c);
                mc_connman->ReceiveMsgFrom(peer_c, msg_maker.Make(NetMsgType::GETADDR));
                peer_c.fPauseSend = false;
                mc_connman->ProcessMessagesOnce(peer_c);
                // Verify the cached response built for peer_c contains both clean entries and zero forbidden entries.
                const auto cached_filtered = mc_connman->GetAddresses(peer_c, 1000, 23, /*exclude_forbidden_services=*/true);
                BOOST_CHECK_EQUAL(cached_filtered.size(), 2U);
                for (const CAddress& entry : cached_filtered) {
                    BOOST_CHECK(!HasForbiddenServiceBits(entry.nServices));
                }
                SetMockTime(GetTime() + 3600);
                BOOST_CHECK(mc_peerman->SendMessages(&peer_c));
                BOOST_CHECK(has_queued_msg(peer_c, NetMsgType::ADDR));
                mc_peerman->FinalizeNode(peer_c);
            }
        }

        // 2i. Feeler tried-table collision fallback: forbidden incumbent is skipped (never marked Good),
        // feeler falls back to new-table clean candidate, and ResolveCollisions() evicts the incumbent.
        {
            AddrMan feeler_am{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
            auto feeler_connman = std::make_unique<ConnmanTestMsg>(0x133c, 0x133c, feeler_am, *m_node.netgroupman, Params());
            auto feeler_peerman = PeerManager::make(*feeler_connman, feeler_am, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);
            CConnman::Options f_opts;
            f_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
            f_opts.m_msgproc = feeler_peerman.get();
            f_opts.m_banman = banman.get();
            f_opts.block_unknown_services = true;
            feeler_connman->Init(f_opts);

            const NodeSeconds t_old{Now<NodeSeconds>()};
            CService colliding_clean;
            bool found_collision{false};
            for (uint32_t i = 1; i < 4000; ++i) {
                const uint32_t octet2 = (i / 250) + 1;
                const uint32_t octet3 = (i % 250) + 1;
                const CService svc{ip((0x16U << 24) | (octet3 << 16) | (octet2 << 8) | 0x05U)};
                BOOST_REQUIRE(feeler_am.Add({CAddress{svc, clean_services, t_old}}, source));
                if (feeler_am.Good(svc, t_old)) {
                    // Simulate legacy polluted tried incumbent carrying bit 24.
                    feeler_am.SetServices(svc, forbidden_services);
                } else {
                    // First tried-table collision: svc stays in `new` with clean_services
                    // colliding against a forbidden tried incumbent.
                    colliding_clean = svc;
                    found_collision = true;
                    break;
                }
            }
            BOOST_REQUIRE(found_collision);

            const CAddress incumbent = feeler_am.SelectTriedCollision().first;
            BOOST_REQUIRE(incumbent.IsValid());
            BOOST_REQUIRE(HasForbiddenServiceBits(incumbent.nServices));

            // Also simulate an existing manual connection to the forbidden incumbent IP:
            // SelectFeelerAddress() must check forbidden bits BEFORE AlreadyConnectedToAddress()
            // so it does not refresh the polluted incumbent via addrman.Good().
            CNode* connected_incumbent = new CNode{id++, nullptr, incumbent, 0, 0, CAddress(), "", ConnectionType::MANUAL, false};
            feeler_connman->AddTestNode(*connected_incumbent);
            BOOST_REQUIRE(feeler_connman->AlreadyConnectedPublic(incumbent));

            // SelectFeelerAddress() must skip the forbidden incumbent and return the clean new-table entry.
            const auto [selected, _last_try] = feeler_connman->SelectFeelerAddressPublic();
            BOOST_CHECK(selected.IsValid());
            BOOST_CHECK(!HasForbiddenServiceBits(selected.nServices));
            BOOST_CHECK(static_cast<CService>(selected) == colliding_clean);
            feeler_connman->ClearTestNodes();

            // Collision must still be pending (incumbent was NOT marked Good).
            const CAddress still_pending = feeler_am.SelectTriedCollision().first;
            BOOST_CHECK(still_pending.IsValid());
            BOOST_CHECK(static_cast<CService>(still_pending) == static_cast<CService>(incumbent));

            // Advance past ADDRMAN_REPLACEMENT (4h) and ADDRMAN_TEST_WINDOW (40min):
            // ResolveCollisions() evicts the forbidden incumbent and promotes colliding_clean into tried.
            SetMockTime(GetTime() + 5 * 3600);
            feeler_am.ResolveCollisions();
            BOOST_CHECK(!feeler_am.SelectTriedCollision().first.IsValid());

            const auto clean_pos = feeler_am.FindAddressEntry(CAddress{colliding_clean, clean_services});
            BOOST_REQUIRE(clean_pos.has_value());
            BOOST_CHECK(clean_pos->tried);

            const auto old_pos = feeler_am.FindAddressEntry(incumbent);
            BOOST_CHECK(!old_pos.has_value() || !old_pos->tried);
        }
    }

    // 3. Opt-out (-blockunknownservices=0): bit-24 peers are permitted.
    {
        AddrMan addrman{*m_node.netgroupman, /*deterministic=*/true, /*consistency_check_ratio=*/0};
        auto banman = std::make_unique<BanMan>(m_args.GetDataDirBase() / "banlist_bus_off", nullptr, DEFAULT_MISBEHAVING_BANTIME);
        auto connman = std::make_unique<ConnmanTestMsg>(0x1339, 0x1339, addrman, *m_node.netgroupman, Params());
        PeerManager::Options pm_opts;
        pm_opts.block_unknown_services = false;
        auto peerLogic = PeerManager::make(*connman, addrman, banman.get(), *m_node.chainman, *m_node.mempool, pm_opts);

        CConnman::Options conn_opts;
        conn_opts.nMaxConnections = DEFAULT_MAX_PEER_CONNECTIONS;
        conn_opts.m_msgproc = peerLogic.get();
        conn_opts.m_banman = banman.get();
        conn_opts.block_unknown_services = false;
        connman->Init(conn_opts);
        connman->SetPeerConnectTimeout(99999s);

        NodeId id{0};
        const CAddress addr{ip(0x17171701), clean_services};
        CNode node{id++, nullptr, addr, 0, 0, CAddress(), "", ConnectionType::INBOUND, false};
        connman->Handshake(node, true, forbidden_services, clean_services, PROTOCOL_VERSION, true);
        BOOST_CHECK(!node.fDisconnect);
        BOOST_CHECK(node.fSuccessfullyConnected);
        BOOST_CHECK(!banman->IsDiscouraged(addr));
        peerLogic->FinalizeNode(node);
    }

    SetMockTime(0);
}

BOOST_AUTO_TEST_SUITE_END()
