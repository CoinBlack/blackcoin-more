# P2P Service-Bit Filtering (`-blockunknownservices`)

> **Status:** **IMPLEMENTED & VERIFIED (v2)** on both Blackcoin More `28.4.2` (commit `652198e65a` + cleanup `27a6d189f3`; `denialofservice_tests` `6/6`, `addrman_tests` `23/23`, `p2p_addr_relay.py`, and `rpc_net.py` v1+v2 all passed) and `26.2.2` (backport commit `3ee19313f6` + harness fix `0f40f781fa`; unit tests passed, `p2p_addr_relay.py` and `rpc_net.py` passed, Test Framework Modules `17/17` passed).  
> **DNS seeds:** Already handled — `blackcoin-seeder` verifies peers via Protocol V3.2 `getheaders` checkpoints and marks incompatible fork nodes `good=0`.  
> **Test coverage:** Full unit test coverage in `src/test/denialofservice_tests.cpp` (`block_unknown_services` + `stale_tip_peer_management` fix) and `addrman_tests` + functional harness fixes on both `28.4.2` and `26.2.2` (verified on both).

## Context

During live monitoring of the Blackcoin mainnet, incompatible fork clients were observed advertising a non-standard service bit (`UNKNOWN[2^24]`, e.g. `services: 0000000001000809` / `0000000001000c0d`) while participating in P2P address gossip.

Official Blackcoin More `28.4.x` nodes already enforce **consensus-level** and **chain-selection** defenses:
- `ContextualCheckBlock` (`src/validation.cpp`) rejects any Protocol V3.2 block containing an output with an unknown witness program version (`bad-unknown-witness-version`, version > 1).
- Hardened checkpoints in `AcceptBlockHeader` disconnect and discourage peers on incompatible pre-V3.2 forks during header sync.

`-blockunknownservices` provides a **configurable P2P hygiene layer** (opt-in in v1; **enabled by default in v2**, disable with `-blockunknownservices=0`) that discourages and disconnects peers advertising reserved experimental service bits at the `VERSION` handshake and prevents their addresses from polluting `addrman`, being relayed in `addr`/`addrv2` or `GETADDR`, or being selected for outbound/feeler connections.

## Goals

1. Provide a startup flag `-blockunknownservices` (**default `1` in v2**, opt-out via `-blockunknownservices=0`) so everyday stakers, nodes, and exchanges are protected out of the box without custom config.
2. Disconnect and soft-discourage (`BanMan::Discourage()`) inbound and outbound peers advertising reserved experimental **bits 24–31** during `VERSION` processing (after outbound `SetServices()`, exempting `NoBan` and manual `addnode` connections).
3. Drop `addr`/`addrv2` records carrying bits 24–31 before storing/relaying them, exclude them from `GETADDR` P2P replies, and skip pre-existing polluted `peers.dat`/`anchors.dat` entries during outbound and feeler selection.
4. Keep official BIP service bits (`0–23`) unaffected and retain `-blockunknownservices=0`, `-addnode`, and `NoBan` escape hatches.
5. Share an identical, minimal P2P implementation across both `28.4.2` and `26.2.2`.

## Non-Goals

1. **Not a consensus change.** It does not alter block or transaction validation.
2. Does not remove or invalidate blocks already accepted.
3. Does not guarantee incompatible peers cannot connect — service bits are unauthenticated advertisements and any peer can clear bits 24–31.
4. Does not purge pre-existing `peers.dat` entries on startup.

## Known Service Bits in Blackcoin More 28.4.x

Defined in `src/protocol.h`:

| Bit | Symbol | Description |
|---|---|---|
| 0 | `NODE_NETWORK` | Full block chain available |
| 2 | `NODE_BLOOM` | Bloom filter support |
| 3 | `NODE_WITNESS` | SegWit witness data support |
| 6 | `NODE_COMPACT_FILTERS` | BIP157/158 block filters |
| 10 | `NODE_NETWORK_LIMITED` | Last 2,700 blocks (~2 days, BIP159) |
| 11 | `NODE_P2P_V2` | BIP324 v2 transport |

## Target Service-Bit Range

Bits **24–31** are reserved in Bitcoin for temporary experiments and are unused by honest Blackcoin More nodes:

```cpp
static constexpr ServiceFlags FORBIDDEN_SERVICE_BITS = ServiceFlags(
    (1ULL << 24) | (1ULL << 25) | (1ULL << 26) | (1ULL << 27) |
    (1ULL << 28) | (1ULL << 29) | (1ULL << 30) | (1ULL << 31));

static bool HasForbiddenServiceBits(ServiceFlags services)
{
    return (services & FORBIDDEN_SERVICE_BITS) != 0;
}
```

## Implemented Changes (v1 — commit `1ab5f9bf4a`)

| File | Implementation |
|---|---|
| `src/init.cpp` | Registers `-blockunknownservices` under `OptionsCategory::CONNECTION` (`ArgsManager::ALLOW_ANY`, default off) |
| `src/node/peerman_args.cpp` | Plumbs `-blockunknownservices` into `PeerManager::Options::block_unknown_services` in `ApplyArgsManOptions()` |
| `src/net_processing.h` | Adds `bool block_unknown_services{false};` to `PeerManager::Options` |
| `src/net_processing.cpp` | Defines `FORBIDDEN_SERVICE_BITS` / `HasForbiddenServiceBits()`, disconnects in `VERSION` handler, and drops matching records in `ADDR`/`ADDRV2` handler |

### 1. Command-line option (`src/init.cpp`)

```cpp
argsman.AddArg("-blockunknownservices",
    "Disconnect inbound and outbound peers that advertise reserved experimental service bits (bits 24-31). "
    "Also drop address records from addr/addrv2 messages that carry those bits. "
    "This is an opt-in hygiene measure and is off by default. "
    "Warning: enabling this may cause disconnection from future honest nodes that advertise bits 24-31 before this node is upgraded.",
    ArgsManager::ALLOW_ANY, OptionsCategory::CONNECTION);
```

### 2. Option plumbing (`src/node/peerman_args.cpp`, `src/net_processing.h`)

`ApplyArgsManOptions()` maps the CLI flag into `PeerManager::Options`:

```cpp
if (auto value{argsman.GetBoolArg("-blockunknownservices")}) options.block_unknown_services = *value;
```

### 3. `VERSION` handshake check (`src/net_processing.cpp`)

Runs for both inbound and outbound peers **before** `m_addrman.SetServices()`, preventing forbidden service bits from being recorded in `addrman`, while exempting `NetPermissionFlags::NoBan` peers:

```cpp
// Must check before SetServices below to avoid recording forbidden service bits in addrman.
if (m_opts.block_unknown_services && !pfrom.HasPermission(NetPermissionFlags::NoBan) && HasForbiddenServiceBits(nServices))
{
    LogPrint(BCLog::NET, "peer=%d advertised forbidden service bits (%08x); disconnecting\n", pfrom.GetId(), nServices);
    pfrom.fDisconnect = true;
    return;
}
```

- Does **not** gate on `pfrom.ExpectServicesFromConn()` (which is `false` for inbound connections), so both inbound and outbound peers are filtered.
- Only disconnects (`pfrom.fDisconnect = true`); does not call `Discourage()`.
- Because `-blockunknownservices` is startup-only, toggling it restarts the node and re-evaluates all peers on reconnect.

### 4. `ADDR`/`ADDRV2` filtering (`src/net_processing.cpp`)

Inside the `ADDR`/`ADDRV2` loop, after rate-limiting and **before** `AddAddressKnown()`, `RelayAddress()`, and `m_addrman.Add()`:

```cpp
if (m_opts.block_unknown_services && HasForbiddenServiceBits(addr.nServices)) {
    LogPrint(BCLog::NET, "ignoring address %s from peer=%d: contains forbidden service bits (%08x)\n", addr.ToStringAddrPort(), pfrom.GetId(), addr.nServices);
    continue;
}
```

This prevents matching records from being stored in `addrman`, gossiped to other peers, or selected for future outbound connections.

> **Note on existing `peers.dat`:** Pre-existing entries in `addrman` are not purged on startup. If `-blockunknownservices=1` is enabled on a node with an already-polluted `peers.dat`, outbound attempts to those addresses will disconnect at `VERSION`, but `GETADDR` responses can still serve legacy entries until they age out or `peers.dat` is cleared.

## Live Mainnet Verification

Observed across synced mainnet nodes (`getpeerinfo`, `getnodeaddresses 0`, and `getrawaddrman`):

- **Zero false positives:** Across all inspected connected peers and `17,000+` raw `addrman` records, no honest Blackcoin More node advertised bits 24–31 (or any other unknown service bit). All honest nodes advertised subsets of known bits `{0, 2, 3, 6, 10, 11}`.
- **AddrMan hygiene impact:**
  - Nodes running with `-blockunknownservices=1` maintained **0** bit-24 entries in `addrman` (`0 / 1,387` and `0 / 14,190` raw `addrman` records).
  - A synced node without `-blockunknownservices` accumulated **694 / 1,688 (41.1%)** bit-24 entries in raw `addrman` — including **64 / 83 (77.1%)** of its `tried` table — even though hardened checkpoint enforcement already prevented those peers from staying connected.
- **Observed bit-24 masks on mainnet:** `0x01000809` (bits `0, 3, 11, 24`) and `0x01000c0d` (bits `0, 2, 3, 10, 11, 24`).

## v2 Improvement Plan (`28.4.2`) & Backport Plan (`26.2.2`)

Reviewing commit `1ab5f9bf4a` against both `blackcoin-more-284` and `blackcoin-more-262` identified five concrete improvements to ship in `28.4.2` and backport cleanly into `26.2.2`:

### Shared Architecture (Works Identically on `28.4.2` and `26.2.2`)

- **Why move the helper to `src/protocol.h`:** In `28.4.2`, `HasAllDesirableServiceFlags()` is a virtual method on `PeerManagerImpl` (`m_msgproc->HasAllDesirableServiceFlags()`), whereas in `26.2.2` it is a free function in `src/protocol.h` called directly by `src/net.cpp`. Defining `FORBIDDEN_SERVICE_BITS` and `HasForbiddenServiceBits(ServiceFlags)` in `src/protocol.h` and plumbing `bool block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES};` (`true` in v2) into both `PeerManager::Options` and `CConnman::Options` — **without** modifying `HasAllDesirableServiceFlags()` — avoids breaking `NoBan` outbound exemptions and gives `28.4.2` and `26.2.2` a genuinely identical patch structure.

### Concrete Improvements

0. **Enable by default (`DEFAULT_BLOCK_UNKNOWN_SERVICES = true`, disable with `-blockunknownservices=0`):**
   - **Why in v2:** Most stakers, users, and exchanges never add custom flags to `blackmore.conf`. In a mixed network (`26.2.1`, `28.4.1`, `26.2.2`, `28.4.2`, and `30.1.7`), turning the filter **on by default** protects upgraders immediately and starves `30.1.7` out of `peers.dat` and `GETADDR` network-wide.
   - **Safety:** Official Bitcoin/Blackcoin BIPs allocate service bits in `0–23` (e.g., `NODE_P2P_V2` = bit `11`); bits `24–31` are reserved for temporary private experiments and are used by **0 / 17,000+** observed honest Blackcoin nodes. Operators can always opt out with `-blockunknownservices=0`, and `-addnode` / `NoBan` peers are exempted.

1. **Skip forbidden service bits in outbound & feeler `addrman` selection (`src/net.cpp`) + record `SetServices()` before disconnect (`src/net_processing.cpp`):**
   - **Problem in v1:** Pre-existing polluted `peers.dat` entries (and `anchors.dat` entries) with bit 24 set still pass `HasAllDesirableServiceFlags()`, so `ThreadOpenConnections()` keeps opening TCP + BIP324 v2 connections to them only to drop them at `VERSION`. Likewise, returning *before* `m_addrman.SetServices()` prevents `addrman` from ever learning that an outbound address advertises forbidden bits.
   - **Fix:**
     - In `CConnman::ThreadOpenConnections()` (`28.4`: `src/net.cpp:2681, 2700, 2729`; `26.2`: `src/net.cpp:2647, 2666, 2713`), skip any `addr` where `m_block_unknown_services && HasForbiddenServiceBits(addr.nServices)` for anchors, full-relay, block-relay, and feeler connections.
     - **Feeler tried-table collision safety (`CConnman::SelectFeelerAddress()`):** Extracted into a private helper (`28.4`: `src/net.cpp:3434-3461`) so unit tests can exercise it directly. When `addrman.SelectTriedCollision()` returns a forbidden tried-table incumbent, check `m_block_unknown_services && HasForbiddenServiceBits(addr.nServices)` **before** `AlreadyConnectedToAddress(addr)` — do **not** call `addrman.Good(addr)` (even if an exempt manual/`NoBan` connection shares that IP) and do **not** `continue` (which would leave `m_tried_collisions` unresolved and dead-loop up to `nTries == 100`). Instead fall back immediately to `addrman.Select(true)` so the feeler probes a new-table address while `ResolveCollisions_()` (`src/addrman.cpp:904-965`) evicts the untested forbidden incumbent.
     - **Do NOT modify `HasAllDesirableServiceFlags()`:** `ExpectServicesFromConn() && !HasAllDesirableServiceFlags(nServices)` runs in `VERSION` even for `NoBan` outbound peers, so overloading `HasAllDesirableServiceFlags()` would break the `NoBan` exemption.
     - In `VERSION` handling (`28.4`: `src/net_processing.cpp:4084-4094`; `26.2`: `src/net_processing.cpp:3713-3723`), call `m_addrman.SetServices(pfrom.addr, nServices)` for outbound peers **before** disconnecting so `addrman` records the forbidden bits (when the address is present in `addrman`) and stops re-selecting that address.

2. **Filter `GETADDR` P2P responses pre-quota inside `AddrManImpl::GetAddr_()` (`src/addrman.*`, `src/net.*`, `src/net_processing.cpp`):**
   - **Problem in v1 / post-sampling filtering:** A node enabling `-blockunknownservices=1` on a polluted `peers.dat` keeps serving legacy bit-24 entries in `GETADDR`, and filtering *after* `AddrManImpl::GetAddr_()` lets forbidden entries consume the 23% reply quota (`nNodes`) and poison the 21–27h `CConnman::GetAddresses(CNode&)` cache.
   - **Fix:** Add an optional `const bool exclude_forbidden_services = false` parameter to `AddrMan::GetAddr()` / `AddrManImpl::GetAddr_()` and both `CConnman::GetAddresses()` overloads (also including `exclude_forbidden_services` in the cached overload's `cache_id`). Skip forbidden entries inside `AddrManImpl::GetAddr_()` **before** `addresses.push_back(ai)`. Both P2P `GETADDR` call sites in `src/net_processing.cpp` pass `m_opts.block_unknown_services` (keeping the loop check as defense-in-depth), while `getnodeaddresses` RPC (`src/rpc/net.cpp:943`) keeps the default `false` so operator diagnostics stay unfiltered.

3. **Exempt manual `-addnode` connections (`src/net_processing.cpp`):**
   - **Problem in v1:** Only `NetPermissionFlags::NoBan` is exempted in `VERSION`; explicit operator `-addnode` / `addnode` RPC connections (`pfrom.IsManualConn()`) are not automatically `NoBan` and would be disconnected.
   - **Fix:** Guard the `VERSION` disconnect with `!pfrom.HasPermission(NetPermissionFlags::NoBan) && !pfrom.IsManualConn()`.

4. **Soft `Discourage()` + disconnect on forbidden `VERSION` (`src/net_processing.cpp`):**
   - **Problem in v1:** Inbound fork peers only get `pfrom.fDisconnect = true` and can immediately reconnect to repeat TCP/BIP-324 handshakes. In a mixed network where `26.2.1` and unconfigured `28.4.1` nodes still relay `30.1.7` IPs (sometimes without bit 24), `disconnect-only` also cannot suppress re-gossip of that IP.
   - **Fix (recommended for v2):** Call `if (m_banman) m_banman->Discourage(pfrom.addr);` before `pfrom.fDisconnect = true` (when `!pfrom.HasPermission(NetPermissionFlags::NoBan) && !pfrom.IsManualConn()`). This matches what `BLOCK_CHECKPOINT` already does later in header sync, while staying **in-memory only** (never written to `banlist.json`, clears on restart, auto-evicts over time). Even behind shared NAT, honest `26.2.1`/`28.4.1` peers can still connect inbound whenever free slots exist, and `-addnode` / `NoBan` always bypasses it.

5. **Respect `-logips=0` and stop per-record `ADDR` log spam (`src/net_processing.cpp`):**
   - **Problem in v1:** `LogPrint(BCLog::NET, "ignoring address %s ...", addr.ToStringAddrPort(), ...)` leaks peer IPs when `-logips=0` and can emit up to 1,000 log lines per `ADDR` message.
   - **Fix:** Count dropped records in `uint64_t num_forbidden_services = 0;` inside the loop and report the total once in the `Received addr:` summary line (`28.4`: `src/net_processing.cpp:4560`; `26.2`: `src/net_processing.cpp:4170`).

### File-by-File Backport Map (`28.4.2` & `26.2.2`)

| File | `28.4.2` | `26.2.2` Backport |
|---|---|---|
| `src/protocol.h` | Move `FORBIDDEN_SERVICE_BITS` & `HasForbiddenServiceBits()` here + add `DEFAULT_BLOCK_UNKNOWN_SERVICES{true}` | Add `DEFAULT_BLOCK_UNKNOWN_SERVICES{true}`, `FORBIDDEN_SERVICE_BITS`, & `HasForbiddenServiceBits()` |
| `src/init.cpp` | Update `-blockunknownservices` default to `true` (`DEFAULT_BLOCK_UNKNOWN_SERVICES`) + help text; pass into `connOptions.block_unknown_services` | Register `-blockunknownservices` CLI arg (default `true`) and pass into `connOptions.block_unknown_services` |
| `src/addrman.h` / `src/addrman_impl.h` / `src/addrman.cpp` | Add optional `exclude_forbidden_services = false` to `GetAddr()` / `GetAddr_()` and skip forbidden entries before `addresses.push_back()` | Same |
| `src/net.h` / `src/net.cpp` | Add `block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES}` to `CConnman::Options` / `CConnman`; extract `SelectFeelerAddress()` helper (feeler collision fallback); skip forbidden bits in `ThreadOpenConnections()`; forward `exclude_forbidden_services` through both `GetAddresses()` overloads (and include in `cache_id`) | Same |
| `src/node/peerman_args.cpp` / `src/net_processing.h` | Update `PeerManager::Options::block_unknown_services` default to `DEFAULT_BLOCK_UNKNOWN_SERVICES` (`true`) | Backport `PeerManager::Options::block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES}` plumbing |
| `src/net_processing.cpp` | Update `VERSION` (`:4088` — after `SetServices`, `!IsManualConn()`, `Discourage()`), `ADDR` summary counter (`:4501-4551`), `GETADDR` passing `m_opts.block_unknown_services` to both `GetAddresses()` paths (`:5459-5468`) — **do not** alter `HasAllDesirableServiceFlags()` | Identical: `VERSION` (`:3718`), `ADDR` filter + summary counter (`:4136-4185`), `GETADDR` (`:5083-5095`) |

### Exact Code Placement (Implemented on Both `28.4.2` & `26.2.2`)

Below is the exact line-by-line placement for every change across both branches:

#### Step 1 — `src/protocol.h` (Identical on `28.4.2` & `26.2.2`)
- **Where:** Immediately after `MayHaveUsefulAddressDB()` (`28.4.2`: `:363`; `26.2.2`: `:359`).
- **What to add:**
  ```cpp
  static constexpr bool DEFAULT_BLOCK_UNKNOWN_SERVICES{true};

  // Bits 24-31 are reserved in Bitcoin for temporary experiments and are unused by Blackcoin More.
  static constexpr ServiceFlags FORBIDDEN_SERVICE_BITS = ServiceFlags(
      (1ULL << 24) | (1ULL << 25) | (1ULL << 26) | (1ULL << 27) |
      (1ULL << 28) | (1ULL << 29) | (1ULL << 30) | (1ULL << 31));

  static inline bool HasForbiddenServiceBits(ServiceFlags services)
  {
      return (services & FORBIDDEN_SERVICE_BITS) != 0;
  }
  ```
- **Cleanup (`28.4.2` only):** Remove the old anonymous-namespace `FORBIDDEN_SERVICE_BITS` / `HasForbiddenServiceBits()` from `src/net_processing.cpp:200-209`.

#### Step 2 — `src/init.cpp` (CLI Arg + `CConnman::Options` Wiring)
- **CLI arg registration:**
  - `28.4.2`: Update existing `argsman.AddArg("-blockunknownservices", ...)` at `:555-560`.
  - `26.2.2`: Insert right after `-txreconciliation` at `:529`.
  ```cpp
  argsman.AddArg("-blockunknownservices", strprintf(
      "Disconnect and discourage inbound and outbound peers that advertise reserved experimental service bits (bits 24-31). "
      "Also drop matching records from addr/addrv2 gossip, GETADDR replies, and outbound selection (default: %u). "
      "Warning: disable with -blockunknownservices=0 if connecting to experimental nodes advertising bits 24-31.",
      DEFAULT_BLOCK_UNKNOWN_SERVICES), ArgsManager::ALLOW_ANY, OptionsCategory::CONNECTION);
  ```
- **`CConnman::Options` wiring:**
  - `28.4.2`: Right after `connOptions.whitelist_relay = ...;` at `:1843`.
  - `26.2.2`: Right after `connOptions.m_peer_connect_timeout = peer_connect_timeout;` at `:1787`.
  ```cpp
  connOptions.block_unknown_services = args.GetBoolArg("-blockunknownservices", DEFAULT_BLOCK_UNKNOWN_SERVICES);
  ```

#### Step 3 — `src/net.h` (`CConnman::Options` & Member Field)
- **In `struct Options`:**
  - `28.4.2`: After `bool whitelist_relay = DEFAULT_WHITELISTRELAY;` (`:1061`).
  - `26.2.2`: After `bool m_i2p_accept_incoming;` (`:1069`).
  ```cpp
  bool block_unknown_services = DEFAULT_BLOCK_UNKNOWN_SERVICES;
  ```
- **In `CConnman::Init(const Options& connOptions)`:**
  - `28.4.2`: After `whitelist_relay = connOptions.whitelist_relay;` (`:1098`).
  - `26.2.2`: After `m_onion_binds = connOptions.onion_binds;` (`:1104`).
  ```cpp
  m_block_unknown_services = connOptions.block_unknown_services;
  ```
- **In `CConnman` private members:**
  - `28.4.2`: Next to `bool m_use_addrman_outgoing;` (`:1502`).
  - `26.2.2`: Next to `bool m_use_addrman_outgoing;` (`:1481`).
  ```cpp
  bool m_block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES};
  ```

#### Step 4 — `src/addrman.*`, `src/net.h`, & `src/net.cpp` (Outbound/Feeler Selection & Pre-Quota `GETADDR` Filtering)
- **Pre-quota `GETADDR` filtering (`src/addrman.h`, `src/addrman_impl.h`, `src/addrman.cpp`, `src/net.h`, `src/net.cpp`):**
  - Add `const bool exclude_forbidden_services = false` to `AddrMan::GetAddr()`, `AddrManImpl::GetAddr()`, `AddrManImpl::GetAddr_()`, and both `CConnman::GetAddresses()` overloads (default `false` preserves unfiltered `getnodeaddresses` RPC diagnostics).
  - Inside `AddrManImpl::GetAddr_()` (`28.4.2`: `src/addrman.cpp:840`), skip before `addresses.push_back(ai)`:
    ```cpp
    // blackcoin: filter forbidden experimental service bits before counting toward the reply quota
    if (exclude_forbidden_services && HasForbiddenServiceBits(ai.nServices)) continue;
    ```
  - In `CConnman::GetAddresses(CNode&, ...)` (`28.4.2`: `src/net.cpp:3483`), include `.Write(static_cast<uint64_t>(exclude_forbidden_services))` in `cache_id` and forward `exclude_forbidden_services` when populating `cache_entry.m_addrs_response_cache`.
- **Anchor selection in `CConnman::ThreadOpenConnections()`:**
  - `28.4.2`: `:2680-2682` (add alongside `!m_msgproc->HasAllDesirableServiceFlags(addr.nServices)`).
  - `26.2.2`: `:2646-2648` (add alongside `!HasAllDesirableServiceFlags(addr.nServices)`).
  ```cpp
  if (!addr.IsValid() || IsLocal(addr) || !g_reachable_nets.Contains(addr) ||
      (m_block_unknown_services && HasForbiddenServiceBits(addr.nServices)) || // blackcoin: -blockunknownservices
      ...
  ```
- **Feeler tried-table collision fallback (`CConnman::SelectFeelerAddress()`):**
  - Extract the `if (fFeeler)` selection block (`28.4.2`: `src/net.cpp:2700`, helper at `:3434-3461`; `26.2.2`: `src/net.cpp:2666-2682`) into private `CConnman::SelectFeelerAddress()` (accessible to `ConnmanTestMsg` in `src/test/util/net.h`).
  - Place the forbidden-bits check **before** `AlreadyConnectedToAddress(addr)` so an existing manual/`NoBan` connection on a polluted tried incumbent cannot refresh it via `addrman.Good(addr)`:
  ```cpp
  if (!addr.IsValid()) {
      return addrman.Select(true);
  } else if (m_block_unknown_services && HasForbiddenServiceBits(addr.nServices)) {
      // blackcoin: check forbidden service bits before AlreadyConnectedToAddress() so an
      // existing manual/NoBan connection to a polluted incumbent cannot refresh it
      // via addrman.Good(). Leave the collision unresolved for ResolveCollisions_()
      // to evict and fall back to a new-table address for this feeler.
      return addrman.Select(true);
  } else if (AlreadyConnectedToAddress(addr)) {
      addrman.Good(addr);
      return addrman.Select(true);
  }
  return {addr, addr_last_try};
  ```
- **Outbound (full-relay, block-relay) & new-table feeler selection in `CConnman::ThreadOpenConnections()`:**
  - `28.4.2`: Immediately before `if (!fFeeler && !m_msgproc->HasAllDesirableServiceFlags(addr.nServices))` (`:2729`).
  - `26.2.2`: Immediately before `if (!fFeeler && !HasAllDesirableServiceFlags(addr.nServices))` (`:2713`).
  ```cpp
  // blackcoin: skip addresses advertising forbidden service bits (both non-feelers and feelers).
  if (m_block_unknown_services && HasForbiddenServiceBits(addr.nServices)) {
      continue;
  }
  ```

#### Step 5 — `src/net_processing.h` & `src/node/peerman_args.cpp`
- **`src/net_processing.h`** (`PeerManager::Options`):
  - `28.4.2`: Change `:93` from `bool block_unknown_services{false};` to `bool block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES};`.
  - `26.2.2`: Add after `bool capture_messages{false};` (`:75`):
    ```cpp
    //! Whether to reject peers advertising reserved experimental service bits (bits 24-31).
    bool block_unknown_services{DEFAULT_BLOCK_UNKNOWN_SERVICES};
    ```
- **`src/node/peerman_args.cpp`** (`ApplyArgsManOptions()`):
  - `28.4.2`: Already present at `:27` (`GetBoolArg()` returns `std::optional<bool>`, so `-blockunknownservices=0` overrides `true` cleanly).
  - `26.2.2`: Add after `-blocksonly` (`:25`):
    ```cpp
    if (auto value{argsman.GetBoolArg("-blockunknownservices")}) options.block_unknown_services = *value;
    ```

#### Step 6 — `src/net_processing.cpp` (3 Identical Spots on `28.4.2` & `26.2.2`)
*(Do **not** modify `HasAllDesirableServiceFlags()` — `ExpectServicesFromConn() && !HasAllDesirableServiceFlags(nServices)` runs even for `NoBan` outbound peers and would contradict the `NoBan` exemption.)*

1. **`VERSION` handler (`28.4.2`: remove v1 block at `:4090-4096`, insert right after `m_addrman.SetServices()` at `:4106`; `26.2.2`: insert right after `m_addrman.SetServices()` at `:3716`):**
   ```cpp
   if (m_opts.block_unknown_services && !pfrom.HasPermission(NetPermissionFlags::NoBan) && !pfrom.IsManualConn() && HasForbiddenServiceBits(nServices))
   {
       LogPrint(BCLog::NET, "peer=%d advertised forbidden service bits (%016x); discouraging and disconnecting\n", pfrom.GetId(), static_cast<uint64_t>(nServices));
       if (m_banman) m_banman->Discourage(pfrom.addr);
       pfrom.fDisconnect = true;
       return;
   }
   ```
   *(Runs **after** outbound `m_addrman.SetServices()` so `addrman` records the forbidden bits when the address is already present in `addrman`, and **before** `PushNodeVersion()`, `VERACK`, `GETADDR`, `AddTimeData()`, and `m_addrman.Good()`.)*
2. **`ADDR` / `ADDRV2` handler (`28.4.2`: `:4511-4562`; `26.2.2`: `:4126-4172`):**
   - Declare `uint64_t num_forbidden_services = 0;` next to `num_proc` and `num_rate_limit`.
   - Inside the loop (after rate-limiting, before `MayHaveUsefulAddressDB`):
     ```cpp
     if (m_opts.block_unknown_services && HasForbiddenServiceBits(addr.nServices)) {
         ++num_forbidden_services;
         continue;
     }
     ```
   - Update the single summary log line (`28.4.2`: `:4560`; `26.2.2`: `:4170`):
     ```cpp
     LogPrint(BCLog::NET, "Received addr: %u addresses (%u processed, %u rate-limited, %u forbidden-services) from peer=%d\n",
              vAddr.size(), num_proc, num_rate_limit, num_forbidden_services, pfrom.GetId());
     ```
3. **`GETADDR` handler (`28.4.2`: `:5458-5470`; `26.2.2`: `:5071-5077`):**
   ```cpp
   // blackcoin: pass block_unknown_services into GetAddresses() to filter before 23% quota
   if (pfrom.HasPermission(NetPermissionFlags::Addr)) {
       vAddr = m_connman.GetAddresses(MAX_ADDR_TO_SEND, MAX_PCT_ADDR_TO_SEND, /*network=*/std::nullopt, /*filtered=*/true, m_opts.block_unknown_services);
   } else {
       vAddr = m_connman.GetAddresses(pfrom, MAX_ADDR_TO_SEND, MAX_PCT_ADDR_TO_SEND, m_opts.block_unknown_services);
   }
   for (const CAddress &addr : vAddr) {
       // blackcoin: defense-in-depth for -blockunknownservices
       if (m_opts.block_unknown_services && HasForbiddenServiceBits(addr.nServices)) {
           continue;
       }
       PushAddress(*peer, addr);
   }
   ```

#### Step 7 — Pre-Implementation Test Audit
- Before flipping `DEFAULT_BLOCK_UNKNOWN_SERVICES` to `true`, audit existing tests in `src/test/` and `test/functional/` (e.g., `p2p_addr_relay.py`, `net_tests.cpp`, `addrman_tests.cpp`) to verify no upstream test fixture injects arbitrary service bits in `24–31` expecting them to be accepted under default settings.

## Key Comparisons & Architectural Notes

### 1. `disconnect-only` vs. `Discourage()` vs. `Ban`

| Action | What the Node Does | Saved to Disk? | Trade-Off |
|---|---|---|---|
| **`disconnect-only`** (`pfrom.fDisconnect = true`) | Closes **this** connection right after `VERSION`. Outbound `addrman` still remembers the bad bits via `SetServices()`, so your node won't re-dial that `IP:port`. Inbound peers can reconnect immediately and get dropped again at `VERSION`. | No | Narrowest scope (per `IP:port`); zero side effects behind shared NAT. |
| **`Discourage()` + disconnect** (`m_banman->Discourage(pfrom.addr)`) | Closes this connection **and** places the IP in an in-memory rolling bloom filter. Drops inbound reconnects before handshake when slots are nearly full (`nInbound + 1 >= m_max_inbound`), refuses outbound dials, and strips the IP from `ADDR` and `GETADDR` even if a gossip record omits bit 24. Clears on restart. | No (never in `banlist.json`) | IP-wide scope (affects another honest node sharing the same NAT IP until evicted or restarted). |
| **`Ban` (`setban`)** | Hard-blocks the IP at TCP accept regardless of free inbound slots. | Yes (`banlist.json`) | Too heavy for unauthenticated service-bit hygiene. |

### 2. `26.2.2` vs. `28.4.2` P2P Differences

| Area | `26.2.2` | `28.4.2` | Impact on `-blockunknownservices` |
|---|---|---|---|
| **`Misbehaving()`** | 0–100 DoS score system (`Misbehaving(peer, 100, ...)` triggers `Discourage()` at 100). | Immediate boolean flag (no score — any `Misbehaving()` triggers `Discourage()`). | **None** — calling `m_banman->Discourage(pfrom.addr)` directly (or `disconnect-only`) bypasses `Misbehaving()` completely. |
| **`m_banman->Discourage()`** | In-memory `CRollingBloomFilter` (`src/banman.cpp:82-86`), checked in inbound accept (`net.cpp:1778`), outbound dial (`net.cpp:2876`), `GetAddresses()` (`net.cpp:3395`), and `ADDR` (`net_processing.cpp:4153`). | Identical (`src/banman.cpp:83-87`; `net.cpp:1774, 2914, 3449`; `net_processing.cpp:4543`). | **100% identical** behavior across both branches. |
| **`HasAllDesirableServiceFlags()`** | Standalone free function in `src/protocol.h`. | Method on `PeerManagerImpl` (`m_msgproc->HasAllDesirableServiceFlags()`). | **Not modified on either branch** — `ThreadOpenConnections()` checks `HasForbiddenServiceBits()` directly via `src/protocol.h` + `CConnman::Options`, preserving `NoBan` outbound exemptions and keeping both patches identical. |

### 3. Transport Compatibility: v1 vs. v2 (BIP-324)

Both `26.2.2` (`src/net.h:97`) and `28.4.2` (`src/net.h:95`) ship with `DEFAULT_V2_TRANSPORT{true}`, and `-blockunknownservices` works **100% identically** on both v1 (plaintext) and v2 (BIP-324 encrypted) connections:

- **Why:** v1 vs. v2 only wraps the transport layer underneath P2P messaging. Once connected, both transports deliver identical `VERSION`, `ADDR`/`ADDRV2`, and `GETADDR` messages into `PeerManagerImpl::ProcessMessage()`.
- **If a fork node runs v1 (`-v2transport=0`):**
  - Its bit `11` (`NODE_P2P_V2`) clears (`0x01000809` → `0x01000009`), but bit `24` (`0x01000000`) remains set — so `-blockunknownservices` still catches it immediately.
  - Inbound v1 peers automatically fall back to v1 in `CConnman::AcceptConnection()` (`src/net.cpp:1793`) and get dropped right on `VERSION` (skipping even the BIP-324 key exchange).
  - If `Discourage()` is used and inbound slots are nearly full, the TCP socket drops before either v1 or v2 transport even starts.

### 4. Manual Connections (`addnode <ip> add` and `addnode <ip> onetry`)

Both `addnode <ip> add` and `addnode <ip> onetry` create a `ConnectionType::MANUAL` connection (`src/rpc/net.cpp:343-346`, `src/net.cpp:2886`) with a non-null `pszDest`, bypassing `IsDiscouraged()` (`src/net.cpp:2913-2919`). When `-blockunknownservices=1` (default in v2) is active and `!pfrom.IsManualConn()` is exempted in `VERSION`:

- **Handshake (`VERSION`/`VERACK`):** Allowed through so operators/developers can intentionally connect to a bit-24 peer (e.g., `addnode <ip> onetry` to inspect `getpeerinfo` or debug) without disabling `-blockunknownservices=0`.
- **`addrman` & `GETADDR` hygiene:** `AddrManImpl::SetServices_()` (`src/addrman.cpp:888-902`) updates the peer's bit-24 `nServices` **if the address is already present in `addrman`**, and is a safe no-op if absent (`addnode` does not insert into `addrman` and `Good_()` also no-ops when absent). Either way, the address will not be auto-selected for outbound connections or served in `GETADDR` replies.
- **`ADDR`/`ADDRV2` gossip:** Manual connections are **not** exempted in the `ADDR` loop — any bit-24 Sybil records sent by the manual peer are still dropped and never enter `peers.dat`.
- **Chain validation:** Hardened checkpoints (`6,132,000`) and Protocol V3.2 rules remain fully enforced. Because `MANUAL` does not automatically grant `NoBan`, a forked peer is still disconnected on `BLOCK_CHECKPOINT` / invalid blocks (`onetry` stops after disconnect; `add` retries periodically until `addnode <ip> remove`).

### 5. Mixed-Network Takeaway (`26.2.1` + `28.4.1` + `26.2.2` + `28.4.2` + `30.1.7`)

- **Default `true` + `Discourage()` + disconnect** is the recommended v2 configuration for both `26.2.2` and `28.4.2`:
  - Immediately protects everyday stakers, users, and exchanges who never customize `blackmore.conf`.
  - Starves `30.1.7` address gossip across the network even while older `26.2.1` and unconfigured `28.4.1` peers are still relaying `30.1.7` IPs.
  - Preserves inbound slots for honest `26.2.1` / `28.4.1` / `26.2.2` / `28.4.2` peers under Sybil pressure without writing permanent bans to `banlist.json`.
  - Safe forward-compatibility posture: official BIPs allocate bits `0–23`, bits `24–31` are strictly private/experimental, and operators retain `-blockunknownservices=0`, `-addnode`, and `NoBan` escape hatches.

## Test Coverage & Verification Results (`28.4.2` & `26.2.2`)

### Pre-Implementation Audit
- Audited `src/test/` and `test/functional/` in `28.4.2`: **zero** existing tests inject service bits in `24–31` expecting acceptance under defaults (`test/functional/rpc_net.py:275` tests bits `4` and `63`, both outside `24–31`).

### Unit Test Coverage (`./src/test/test_blackmore -t denialofservice_tests -l test_suite`)
All **6/6** cases in `denialofservice_tests` passed (`*** No errors detected`) on `28.4.2`:

- [x] **Bit `0–63` boundary check:** `DEFAULT_BLOCK_UNKNOWN_SERVICES == true`; bits `0–23` and `32–63` permitted, bits `24–31` rejected (`HasForbiddenServiceBits()`).
- [x] **Inbound & outbound `VERSION` enforcement:** Bit-24 peers are disconnected (`fDisconnect == true`, `fSuccessfullyConnected == false`) and discouraged (`banman->IsDiscouraged()`), and outbound peers already in `addrman` have their `nServices` updated via `SetServices()` prior to disconnect.
- [x] **Inbound & outbound `NoBan` exemptions:** Both stay connected and are not discouraged (verifies no `HasAllDesirableServiceFlags()` regression on outbound `NoBan` peers).
- [x] **Manual `addnode` (`ConnectionType::MANUAL`) exemptions:** Verified both when absent from `addrman` (stays absent, not inserted) and when already present in `addrman` (`SetServices()` updates `nServices` to include bit 24); stays connected and not discouraged in both cases.
- [x] **`ADDR` gossip filtering:** Bit-24 records from an honest peer are dropped while clean records are stored in `addrman`.
- [x] **Opt-out (`-blockunknownservices=0`):** Bit-24 peers complete handshake cleanly without disconnect or discouragement.
- [x] **Pre-quota & cached `GETADDR` filtering (mixed 8 forbidden + 2 clean):**
  - 10 forbidden / 0 clean → queues no `ADDR` reply.
  - Mixed 8 forbidden + 2 clean (`23%` quota = `2`): `GetAddr(..., exclude_forbidden_services=true)` returns both clean entries without forbidden entries consuming quota; default `exclude_forbidden_services=false` returns all 10 entries (protecting `getnodeaddresses` diagnostics); both direct (`NetPermissionFlags::Addr`) and cached (`GetAddresses(CNode&)`) P2P `GETADDR` paths populate/queue strictly the 2 clean entries.
- [x] **Feeler tried-table collision fallback (`CConnman::SelectFeelerAddress()`):** With a forbidden tried-table incumbent (including when an active manual connection shares that IP so `AlreadyConnectedToAddress()` is true) and a clean `new`-table collision candidate, `SelectFeelerAddress()` checks forbidden bits *before* `AlreadyConnectedToAddress()`, returns the clean `new`-table entry without calling `addrman.Good(incumbent)`, leaves the collision pending, and advancing time + `ResolveCollisions()` evicts the forbidden incumbent from `tried` and promotes the clean candidate.
- [x] **`addrman_tests` (`28.4.2`):** **23/23 passed** (`*** No errors detected`) after removing the dev-only `g_relax_network_mask` toggle from `src/netgroup.{h,cpp}` and updating the 2 stale port-`8333` bucket IDs (`40` → `120`, `236` → `53`) for Blackcoin port `15714` in `src/test/addrman_tests.cpp`.
- [x] **Functional tests (`p2p_addr_relay.py`, `rpc_net.py --v1transport`, `rpc_net.py --v2transport`):** **3/3 passed** on the final revision (with port-`15714` vectors, `CTransaction._has_legacy_time()`, Blackcoin-only HRPs in `address.py`, and updated `DecodeTxDoc()` `"time"` doc).
- [x] **Rebase annotations (`28.4.2` & `26.2.2`):** All `-blockunknownservices` changes across `src/` on both branches are tagged with `// blackcoin:` comments.
- [x] **`26.2.2` Backport Verification (verified):**
  - Core v2 implementation applied in commit `3ee19313f6` across `src/protocol.h:361`, `src/init.cpp:530,1794`, `src/addrman.h`, `src/addrman_impl.h`, `src/addrman.cpp:836` (3-arg `GetAddr` + `exclude_forbidden_services = false`), `src/net.h`, `src/net.cpp:2647,2666,2695,3380,3429`, `src/net_processing.h`, `src/node/peerman_args.cpp`, `src/net_processing.cpp:3718,4136-4185,5083-5095`.
  - Unit tests & helpers applied: `src/test/util/net.h` (`AlreadyConnectedPublic` + `SelectFeelerAddressPublic`), `src/test/denialofservice_tests.cpp` (`stale_tip_peer_management` fix + full `block_unknown_services` suite using `CNetMsgMaker`, with `<addrman.h>` included), and `src/test/addrman_tests.cpp:446,574` (port-`15714` bucket IDs `120` / `53`).
  - Incidental & functional harness fixes applied: `src/rpc/rawtransaction.cpp:105` (`DecodeTxDoc()` optional `"time"`), `test/functional/test_framework/p2p.py` (`P2P_SERVICES = NODE_NETWORK | NODE_WITNESS` + mainnet magic typo `0x70 0x32` → `0x70 0x35`), `test/functional/test_framework/address.py` (Blackcoin HRPs `['blk', 'tblk', 'blrt']` + `hrp = "tblk"`), `test/functional/test_framework/test_framework.py` (re-enabled Taproot `MiniWallet` coinbase in cache), `test/functional/test_framework/test_node.py` / `test_framework.py` (`v2transport` parameter initialization + pass-through in `0f40f781fa`), and `test/functional/rpc_net.py` (`-minrelaytxfee=0.00200000` / `0.00150000` above `FeeFilterRounder`'s `0.00107179` ceiling + `port: 15714` in `test_getrawaddrman`).
  - Verification: `test_blackmore` reported `*** No errors detected`; `test_runner.py` passed `rpc_net.py` and `p2p_addr_relay.py` (ALL Passed, 25 s); Test Framework Modules passed 17/17.

### Incidental Findings Fixed During Verification (`28.4.2` & `26.2.2`)
- **`denialofservice_tests/stale_tip_peer_management` (`28.4.2` `:154`; `26.2.2` `:156`):** Failed pre-existing because `time_later` advanced by `3 * nTargetSpacing + 1s` (`193s`), which is less than `STALE_CHECK_INTERVAL` (`10min` = `600s`, restored in `1bf443bbb0`), causing `CheckForStaleTipAndEvictPeers()` to return early. Fixed to `std::max(3 * nTargetSpacing, 10min) + 1s` (`601s`) on both branches.
- **`g_relax_network_mask` (`28.4.2` `src/netgroup.{h,cpp}` only):** Removed the unused dev-only `/32` & `/128` subnet toggle completely, restoring upstream `/16` & `/32` grouping and fixing 6 bucketing/collision/eviction tests in `addrman_tests`. (`26.2.2` never had this toggle.)
- **`addrman_tests` port-`15714` bucket IDs (`28.4.2` `:465, 593`; `26.2.2` `:446, 574`):** Updated the 2 stale Bitcoin port-`8333` bucket IDs (`40` → `120`, `236` → `53`) for Blackcoin port `15714` on both branches.
- **`DecodeTxDoc()` optional `"time"` (`28.4.2` `src/rpc/rawtransaction.cpp:106`; `26.2.2` `:105`):** Marked `"time"` as `/*optional=*/true` (`"The transaction time (for legacy transactions with signed version < 2) or the block time (for confirmed transactions)"`) so `decoderawtransaction` passes `-rpcdoccheck=1` on v2 transactions while accurately documenting `getrawtransaction` confirmed v2 results.
- **Regtest functional test harness (`test/functional/`):** Fixed `MAGIC_BYTES` (including `26.2.2`'s `0x70 0x32` mainnet typo), `CTransaction._has_legacy_time()` on `28.4.2` (`26.2.2` already unpacked `<i`), `P2P_SERVICES`, Blackcoin bech32 HRPs, cached Taproot `MiniWallet` coinbases, and `rpc_net.py` (`minfeefilter` & port-`15714` assertions) on both branches.
- **`TestNode` `v2transport` initialization (`26.2.2` commit `0f40f781fa`):** Added the missing `v2transport=False` parameter to `TestNode.__init__()`, passed `v2transport=self.options.v2transport` when creating test nodes, and ignored the option for pre-26 binaries to match 28.4 behavior; this fixes the functional-runner `NameError` during cache setup.

## Risks and Mitigations

| Risk | Mitigation |
|---|---|
| Future honest nodes using bits 24–31 get disconnected | Official BIPs use bits `0–23` (bits `24–31` are private/experimental); flag help text warns operators and `-blockunknownservices=0` / `-addnode` / `NoBan` disable or bypass it. |
| Incompatible peers clear bits 24–31 to bypass the filter | Expected; this is a P2P hygiene filter, not a consensus defense. Consensus enforcement remains `bad-unknown-witness-version` and checkpoints. |
| Pre-existing `peers.dat` still serves old bit-24 records on `GETADDR` | Resolved in v2 by skipping forbidden service bits in `GETADDR` replies and outbound/feeler selection (or delete `peers.dat` once for immediate disk cleanup). |

## Relationship to Existing Defenses

- **`bad-unknown-witness-version`** in `ContextualCheckBlock` (`src/validation.cpp`): primary consensus-level defense (Protocol V3.2).
- **Hardened checkpoints** in `AcceptBlockHeader` (`src/validation.cpp`): disconnects and discourages pre-V3.2 forked peers during header sync.
- **Mandatory script flags** in mempool policy: prevents relay of non-standard scripts.
- **`-blockunknownservices`**: default-on (opt-out via `-blockunknownservices=0`) P2P hygiene filter that avoids wasted handshakes and keeps `addrman`, `addr`/`addrv2`, and `GETADDR` gossip clean.

## Design Decisions

| Decision | Resolution |
|---|---|
| Default value | `true` in v2 (`DEFAULT_BLOCK_UNKNOWN_SERVICES = true`, disable with `-blockunknownservices=0`); v1 was `false` |
| Enforcement action | `m_banman->Discourage(pfrom.addr)` + `pfrom.fDisconnect = true` (in-memory, never persisted to `banlist.json`; v1 was disconnect-only) |
| Where to define `FORBIDDEN_SERVICE_BITS` | `src/protocol.h` (v2 — shared cleanly by `src/net.cpp` and `src/net_processing.cpp` across both `28.4.2` and `26.2.2`; v1 had it local to `src/net_processing.cpp`) |
| Connection types filtered | All automatic types — inbound, outbound full-relay, block-relay, anchors, and feelers (exempting `NoBan` and manual `-addnode`) |
| `getpeerinfo` disconnect reason | Not needed; `-debug=net` log is sufficient |
| Evict existing `addrman` entries on startup | No — skip them during outbound/feeler selection and `GETADDR` replies instead (keeps `getrawaddrman` diagnostics intact) |
| Log level | `LogPrint(BCLog::NET, ...)` — gated behind `-debug=net`, using a single per-message `ADDR` summary count (no raw IP logging when `-logips=0`) |
| Forbidden bit range | Hardcoded to bits 24–31 (`0xFF000000`) |
