# locationd and com.apple.gpsd on iOS 27 (24B156)

What our provider, `tools/ios27/gnss/scion-gnssd`, has to say to locationd so that a GNSS fix reaches Location Services.
Everything below was read from the phone's own `/usr/libexec/locationd` (iOS 27.2.1, 24B156, arm64e) by disassembly
on the mini; it is written down as facts in our own words. Apple's gpsd is not used and stays off
(LOCATION.md: `SCION_GPSD_OFF`, `SCION_GPSD_JOBOFF`). The iOS 16.5 line's `userland/src/gnssd.m` was a reference only.

## Which client locationd uses

locationd has two GNSS clients:

- **CoreGPS:** `CLCoreGPSClient`, the CoreGPS framework.
- **Legacy:** an XPC client of the mach service `com.apple.gpsd`.

Which one it uses is decided once, at start, from the `UseLegacyLibXpc` key in its settings (the `com.apple.locationd` domain). When the key is absent, the choice falls to a check of whether the CoreGPS shim class is present, and on iOS 27 that check picks CoreGPS. With `UseLegacyLibXpc = YES` it picks the legacy client.

What the legacy client does:

- It calls `xpc_connection_create_mach_service("com.apple.gpsd")` and makes no entitlement or audit check of the peer.
- Its first message carries `connection_ns` (u64). No answer is needed.
- Requests arrive as protobuf bytes under the dictionary key `gpsdRequest`.
- The service answers with `gpsdResponse` and `gpsdIndication` (protobuf bytes as well), sent as plain messages on the same connection.

The root step sets the key for every user and for mobile (`provider-root.py`). `scion-gnssd` sets it for mobile as well. It takes effect at locationd's next start.

## Encoding

The encoding is protobuf-lite (proto2). Field numbers come from each message class's serializer, found through its vtable: `SerializeWithCachedSizes`, two slots after `ByteSize`. Wire types are varint (enums, bools, integers), 64-bit (doubles), 32-bit (floats) and length-delimited (sub-messages, bytes).

### Request (locationd → service)

| field | type | meaning |
|---|---|---|
| 1 | u64 | mach continuous time, ns |
| 2 | u32 | transaction number |
| 3 | enum | type (below) |
| 4–33, 50, 60, 62–67, 71, 76, 77 | messages | one per request type's parameters |
| 34, 74 | bool | |
| 51 | bytes | |
| 61, 70, 72, 73, 75 | u32 | |

The type names come from the name switch:

| value | type |
|---|---|
| 0 | default |
| 1 | START |
| 2 | STOP |
| 3 | RESET |
| 4 | CLEAR |
| 5 | DELETE_GNSS_DATA |
| 6 | SET_PVTM_REPORT |
| 7 | SET_NMEA_HANDLER |
| 8 | INJECT_ASSISTANCE_POSITION |
| 9 | INJECT_ASSISTANCE_TIME |
| 10 | INJECT_ASSISTANCE_FILE |
| 11 | INJECT_RTI_FILE |
| 12 | INJECT_SVID_BLOCKLIST |
| 13–22 | SET_ASSISTANCE_* (pressure, accel, gyro, DEM, map vector, motion context, mount state, signal environment, speed constraint, along-track velocity) |
| 23 | SET_POWER_REPORT |
| 24 | SET_CONFIG_SIMULATOR_MODE |
| 25 | SET_CONFIG_ENABLE_GNSS_CONSTELLATIONS |
| 26 | SET_CONFIG_DUTY_CYCLING |
| 27 | SET_TIME_TRANSFER_PULSE |
| 28 | CLEAN_TIME_TRANSFER_PULSE |
| 29 | INJECT_XOCAL_INFO |
| 31 | SET_THERMAL_RISK_STATE |
| 32 | PING |
| 34 | BUILD_DEVICE |
| 35 | TERMINATION_IMMINENT |
| 36 | EXIT |
| 37 | FORCE_CLEAR_ALL_NV |
| 38 | SET_CONFIG_RF_BAND_ENABLE |
| 39 | INJECT_RAVEN_ORBIT_FILE |
| 51–76 | emergency, network assistance and SUPL |

The transaction check on the client is internal bookkeeping: the response does not carry the number.

### Response (service → locationd)

| field | type | meaning |
|---|---|---|
| 1 | enum | the request's type |
| 2 | u64 | time, ns |
| 3 | enum | result: SUCCESS = 1 (the value the 16.5 line used; not read again on 27) |

### Indication (service → locationd)

| field | type | meaning |
|---|---|---|
| 1 | enum | type |
| 2 | enum | the request it answers |
| 3 | u64 | time, ns |
| 4 | Fix | |
| 5 | | measurements |
| 9 | Status | |
| 20 | enum | stop status |
| 22 | enum | start status |
| 6, 10, 16–19, 23, 25, 28, 30, 40–44, 50, 51, 55 | messages | |
| 31 | bytes | |
| 52, 54 | u32 | |
| 53 | enum | |

How the client's dispatcher handles each type:

| type | handling |
|---|---|
| 1 (PVTM) | the fix handler |
| 2 (STATUS) | reads field 9 |
| 20 | stop completed |
| 22 | start completed |
| 4, 6, 7, 8, 21, 24 | logged as unhandled |

- **Status:** 1 u64 service uptime (ms), 2 u64 device uptime (ms), 3 bool initialized, 4 bool busy, 5 bool active. Without a status now and then, locationd takes the service for dead and sends EXIT, so the provider sends one on connect and every 5 s.
- **Fix:** 1 Time, 2 Position, 3 Velocity, 4 u64 (not used by us), 5 enum estimation technology (1–4 accepted; 3 = filtered).
- **Time:**
  - 1 u64 GPS time, ns (leap seconds included)
  - 2 float, uncertainty
  - 3 bool, valid
  - 4 int32, leap seconds
  - 5 u64, received (mach continuous, ns)
  - 6 and 7 double
  - 8 and 9 u64
- **Position:**
  - 1 latitude, 2 longitude, 3 height above the WGS84 ellipsoid, 4 undulation (doubles)
  - 5 vertical 1-sigma, 6 horizontal major, 7 horizontal minor, 8 orientation (doubles)
  - 9 u32
  - 10 enum reliability (accepted: 1, 10, 25, 50, 75)
  - 11 u64
  - 12 enum content (accepted: 1–5; 2D = 4, 3D = 5)
- **Velocity:** fields 1–6, doubles (speed and its uncertainty, vertical, course and its uncertainty).

## What locationd accepts as a fix

PVTM is taken only with `fix.position` and `fix.time`, or with measurements (field 5). Otherwise it logs "missing expected fields".

A fix counts as precise only when:

- the vertical uncertainty (position field 5) is greater than 0 and finite, and
- √(major² + minor²) is greater than 0 and no more than 400 m.

locationd also tests for 0,0, maps reliability and content, and logs every fix as `#gpsd,pvtm,yield,…`; the latitude and longitude in that line are marked sensitive. `gpsd_wire.c` refuses to send anything that would fail these tests (`gw_fix_ok`).

## What scion-gnssd does with each request

| request | what it does |
|---|---|
| any | answers with a Response (SUCCESS) |
| BUILD_DEVICE, PING | sends a status |
| START | brings the receiver up on first use (ESW, engine ON) and starts a search; START_COMPLETED follows once the search runs |
| STOP | stops the search; STOP_COMPLETED follows |
| EXIT | stops, exits after a few seconds |
| assistance and configuration requests | acknowledged, not used (yet) |

While a search runs, each NMEA epoch with a valid RMC becomes one PVTM (`nmea_fix.c`):

- GPS time is UTC + 18 s.
- Horizontal 1-sigma is HDOP × 5 m.
- Vertical 1-sigma is VDOP × 5 m (HDOP × 1.5 × 5 m without a GSA).
- The ellipsoid height is the altitude above MSL plus the geoid.
- An RMC with no GGA of the same second is sent as 2D with a 50 m circle.

Satellite information (measurements, field 5) is not sent. The provider's log holds counts only.

## Seen on a phone (18 Dec 2026, phone 1, main-951c8da)

The provider was started as a test launchd job that vends `com.apple.gpsd`, with `UseLegacyLibXpc` set in mobile's `com.apple.locationd` domain, and then locationd was restarted.

- **First start:** locationd connected within 11 s and sent START. The receiver's bring-up began; the hub's GNSS side was wedged by an earlier test, so it failed. About a second later locationd sent EXIT.
- **Second start:** with one log line per request, the sequence was:
  1. INJECT_ASSISTANCE_FILE, twice
  2. INJECT_RTI_FILE, twice
  3. CLEAR
  4. EXIT

  locationd delivers its cached assistance as soon as it connects, and it sends EXIT when no client wants GNSS. That is its idle shutdown, not an error. launchd starts the provider again at the next connection.
- Every request carried transaction 0.
- No START came without a client that wanted a location.

## Location Services' switch

locationd reads `LocationServicesEnabledIn8.0` once, at its start, with `CFPreferencesCopyValue` in the `com.apple.locationd` domain for the user `mobile`. A boolean true, or a non-zero integer, means on; when the key is missing, Location Services is off. The phone's root came with it off. `provider-root.py` turns it on next to `UseLegacyLibXpc`, and `--undo` puts back whatever value was there before.

## Seen on a phone (18 Dec 2026, phone 1, main-0925971, Location Services on)

**Made-up fixes** (`scion-gnssd -T`, 0.5° N 0.5° E):

- locationd connected and sent assistance (files, time, constellations), then START.
- The provider answered START_COMPLETED and sent one PVTM a second: 17 in all, none refused by `gw_fix_ok`.
- While the fixes ran, locationd sent SET_ASSISTANCE_DEM (16) about once a second, plus INJECT_ASSISTANCE_POSITION, SET_ASSISTANCE_MOTION_CONTEXT (18) and SET_ASSISTANCE_MOUNT_STATE (19).
- STOP was answered with STOP_COMPLETED.
- Not seen: a CoreLocation client receiving the test fix. `cl-probe` was never authorized by locationd, and locationd's cached location stayed elsewhere.

**The real receiver** (indoors, no fix expected):

- locationd sent START by itself at its own start.
- The provider's bring-up took 23 s: ESW written and checked, the engine searching. locationd's STOP arrived during the bring-up; it was held until the bring-up ended, then answered.
- At the next START, the receiver was searching again within 1.5 s, without a second bring-up.
