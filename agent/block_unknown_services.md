# Optional P2P Service-Bit Filtering (`-blockunknownservices`)

> **Status:** **IMPLEMENTED** in Blackcoin More `28.4.x` (commit `1077d714ad`, off by default).  
> **Test coverage:** **Pending** — no unit or functional tests exist yet in `src/test/` or `test/functional/`.

## Context

During live monitoring of the Blackcoin mainnet, incompatible fork clients were observed advertising a non-standard service bit (`UNKNOWN[2^24]`, e.g. `services: 0000000001000809` / `0000000001000c0d`) while participating in P2P address gossip.

Official Blackcoin More `28.4.x` nodes already enforce **consensus-level** and **chain-selection** defenses:
- `ContextualCheckBlock` (`src/validation.cpp`) rejects any Protocol V3.2 block containing an output with an unknown witness program version (`bad-unknown-witness-version`, version > 1).
- Hardened checkpoints in `AcceptBlockHeader` disconnect and discourage peers on incompatible pre-V3.2 forks during header sync.

`-blockunknownservices` provides an **optional, opt-in P2P hygiene layer** that drops peers advertising reserved experimental service bits at the `VERSION` handshake and prevents their addresses from polluting `addrman` or being relayed in `addr`/`addrv2` gossip.

## Goals

1. Provide an opt-in startup flag `-blockunknownservices` (off by default) for node operators who want stricter peer hygiene.
2. Disconnect inbound and outbound peers that advertise any service bit in the reserved **bits 24–31** range during `VERSION` processing (exempting `NoBan` peers).
3. Drop `addr`/`addrv2` records carrying bits 24–31 before storing them in `addrman` or relaying them to other peers.
4. Avoid breaking future honest protocol upgrades by keeping the flag disabled by default.
5. Keep the implementation minimal and isolated to P2P message handling.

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

## Implemented Changes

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

## Planned Test Coverage (Not Yet Implemented)

Unit or functional tests should be added to verify:
1. With `-blockunknownservices=1`, a peer advertising bit 24 (or any bit in 24–31) is disconnected during the `VERSION` handshake (both inbound and outbound).
2. With `-blockunknownservices=1`, an `addr`/`addrv2` record carrying bit 24 from an honest peer is excluded from `getnodeaddresses` (`addrman`) and is not relayed.
3. With `-blockunknownservices=1`, a `noban`/whitelisted peer advertising bit 24 is **not** disconnected.
4. With default settings (flag omitted), a peer advertising bit 24 is **not** disconnected.
5. Boundary check: bits `0–23` are permitted; bits `24–31` are rejected.

## Risks and Mitigations

| Risk | Mitigation |
|---|---|
| Future honest nodes using bits 24–31 get disconnected | Off by default; flag help text explicitly warns operators. |
| Incompatible peers clear bits 24–31 to bypass the filter | Expected; this is a P2P hygiene filter, not a consensus defense. Consensus enforcement remains `bad-unknown-witness-version` and checkpoints. |
| Pre-existing `peers.dat` still serves old bit-24 records on `GETADDR` | Delete `peers.dat` once when first enabling `-blockunknownservices=1` if immediate cleanup is desired. |

## Relationship to Existing Defenses

- **`bad-unknown-witness-version`** in `ContextualCheckBlock` (`src/validation.cpp`): primary consensus-level defense (Protocol V3.2).
- **Hardened checkpoints** in `AcceptBlockHeader` (`src/validation.cpp`): disconnects and discourages pre-V3.2 forked peers during header sync.
- **Mandatory script flags** in mempool policy: prevents relay of non-standard scripts.
- **`-blockunknownservices`**: optional P2P hygiene filter that avoids wasted handshakes and keeps `addrman` and `addr`/`addrv2` gossip clean.

## Design Decisions

| Decision | Resolution |
|---|---|
| Where to define `FORBIDDEN_SERVICE_BITS` | Local to `src/net_processing.cpp` (not `src/protocol.h`) |
| Connection types filtered | All types — inbound, outbound, full-relay, and block-relay (exempting `NoBan`) |
| `getpeerinfo` disconnect reason | Not needed; `-debug=net` log is sufficient |
| Evict existing `addrman` entries on startup | No — only filter new `VERSION` handshakes and `addr`/`addrv2` messages |
| Log level | `LogPrint(BCLog::NET, ...)` — gated behind `-debug=net` |
| Forbidden bit range | Hardcoded to bits 24–31 (`0xFF000000`) |
