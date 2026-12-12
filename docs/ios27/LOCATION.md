# Location on iOS 27 (Galaxy S9): what runs, what fails, and what a real position needs

Status (12 Dec 2026): **no GNSS position; nothing here has been run on a phone.** This page records why `gpsd` restarts
every minute, where `locationd` crashes at boot, how iOS 27 expects to reach a GNSS receiver, and which routes to a
position are open on this phone. The chip side (the BCM4775, what was tried on it and what it answered) is
[gnss.md](../gnss.md); the iOS 16.5 line's daemon is [gnssd.md](../gnssd.md).

Privacy rule for everything below and for every test: counts and status codes only. No position, no access-point
address and no network name goes into a note, a log that leaves the phone, or a pull request.

## gpsd: an exit every minute, not a crash

Every boot log has `exec gpsd` once every 60 to 61 s for as long as the phone is up (224 launches in 3 h 45 min in one
log). With exit tracing on, every one of its 795 recorded exits is the same line:

    SWEET EXIT: gpsd[N] signal 0 exit -1 reason ns -1 code 0x0: -

No signal: the process calls `exit(-1)` itself. Read in the 24B156 binary (behaviour, in our words):

- gpsd is a shell around a vendor "device library", chosen from the product type (`MGIsDeviceOfType`, that is the
  identity the root gives the phone, iPhone12,1, and not anything the kernel publishes). For the iPhone 11 it is the
  library for the GNSS receiver inside the Intel baseband, reached over PCIe through Apple's PCI transport library.
- The binary calls `exit` in two places, both in that PCIe transport: with -1 when the transport reports "error" or "not
  ready" and no exit callback is registered, and with -2 after a write error. Opening the transport has a timeout.
- There is no baseband here. The open times out after about a minute, the status block runs, gpsd exits -1.
- Its launchd job has `KeepAlive` with `SuccessfulExit = false`: a failed exit is answered with a relaunch.

So this is Apple's handling of a dead baseband, repeated for ever. Nothing the kernel could publish changes it: the
choice is made from the identity. The cost is one process launch a minute (each one also un-nests a 32 MB range of the
shared region, by the kernel's log) and a gpsd that is always there, waiting.

**The switch (on by default since 12 Dec 2026; `SCION_GPSD_OFF=0` turns it off): `SCION_GPSD_OFF=1`** in the root build (`steps.d/edit-prefs.py`, step `40-prefs.sh`) sets
`ForceDisableGpsd` in the `com.apple.coregps` preference domain, which gpsd reads at launch beside its own domain. With
it set, gpsd logs that it is disabled and returns from `main` with 0, which `SuccessfulExit = false` does not relaunch.
It is Apple's own switch; the job, the binary and the service name stay in place.

What is not known until a phone has run it: whether `locationd`, finding its GNSS service gone, asks launchd for it
again and again. Then gpsd would be started on demand, exit 0 at once, and be throttled by launchd (10 s), which is no
better than today. The phone test below decides. If it loops, the second candidate is gpsd in `lists/daemons-hw.list`
(the job out of `launchd.plist`, as Apple's baseband daemons are: it is the daemon of a receiver this phone does not
have), which can be tried on a running phone with `launchctl bootout system/com.apple.gpsd` before any root is built.
The lasting answer is a provider of our own behind the same service name (below).

### Phone test (silent, no owner needed)

On a running phone, as root, without a new root:

1. Count the baseline: `exec gpsd` lines on the console over 10 minutes (expect 10, one a minute; with
   `sweettracename=gpsd` on the boot line, a `STARBITE EXIT` line with `exit -1` for each).
2. Write the preference: a binary plist `{ForceDisableGpsd = true}` at
   `/private/var/preferences/com.apple.coregps.plist` (root:wheel, 0644) and at
   `/private/var/db/gpsd/Library/Preferences/com.apple.coregps.plist` (owner 267:267, 0600, the two directories above it
   267:267 as well). Then `killall cfprefsd` once, so that the next gpsd reads the file.
3. Watch 30 minutes. Pass: after at most one more minute-long run, gpsd's exits are `exit 0` within a second of launch
   and there are no more than 3 further launches in the 30 minutes; `locationd` keeps one pid; no new crash report.
4. Fail (a): gpsd still exits -1 after a minute: the preference is not read from those files. Say which.
   Fail (b): gpsd exits 0 but is launched again every 10 to 20 s: locationd keeps asking. Note the rate, remove both
   files, `killall cfprefsd`, and try `launchctl bootout system/com.apple.gpsd` for 30 minutes with the same counts.
5. Safety stop: `locationd` restarting more than twice, or SpringBoard restarting. Remove the files, reboot.

Only after a pass does `SCION_GPSD_OFF=1` become the build's default.

**Result (phone 1, 12 Dec 2026, boot XPU, root-d4, the files written by hand as in step 2): PASS, now the default.**
- Baseline: `exec gpsd` 10, 9 and 8 times in the three 10-minute windows before (each run waiting its minute, exit -1).
- With the files (written 17:26:21Z, `killall cfprefsd`): gpsd started at 17:26:49, 17:35:51 and 17:44:32, then not again to
  17:56. That is 3 launches in 30 minutes, about 9 minutes apart. launchd's `last exit code = 0` (it was -1), and gpsd is not
  resident between launches.
- locationd kept one pid (231) for the whole run; no new crash report; SpringBoard did not restart. Fail (b) did not happen:
  locationd does not keep asking.
- Not measured: how soon after launch each exit came (no `sweettracename=gpsd` on that line).
- The next boot, with the files still there, still had locationd's boot crash twice (below): gpsd is not its trigger.

### The disabled gpsd's first-launch crash, and `SCION_GPSD_JOBOFF`

With `ForceDisableGpsd` set, the first gpsd of each boot dies with SIGSEGV (1 or 2 a boot: phone 1 L2c, WL2, WL3a-e;
phone 2 C1 on 12 Dec). Then it is started twice more within a minute and goes quiet. The fault is a load through a null `GpsdDaemonManager` in
`GpsdDaemonManager::clientsCountUpdate`, reached from the XPC listener's accept path (`shouldAcceptNewConnection` ->
`GpsdClientManager.add(client:)` -> `refreshClients` -> the clients-count callback). The order inside gpsd's `main`:

1. the daemon proxy is made; with `ForceDisableGpsd` it makes no daemon manager (the pointer stays null);
2. unless `UseLegacyLibXpc` is set, the new-style client manager is made, which opens the `com.apple.gpsd` listener;
3. only then is "enabled?" asked, and a disabled gpsd logs "Disabled,exiting" and returns.

A launch on demand has a client waiting already (its message is what launched gpsd), so at boot, when step 3 is slow,
the client is accepted between 2 and 3 and gpsd calls the manager it never made. Nothing about the missing GNSS chip is
involved.

What does not work (phone 2, 12 Dec, boot S1): `UseLegacyLibXpc = YES` in gpsd's own `gpsd` domain skips step 2, and
gpsd no longer crashes. But then nothing in gpsd ever receives the waiting message. launchd sees it still queued on the
service and starts gpsd again every 10 s (17 launches in 4 minutes, each exit 0). That is fail (b) above, so it is not offered.

**`SCION_GPSD_JOBOFF`** (on by default since the long run below passed; step `20-launchd.sh`, `edit-launchd.py --gpsd-off`) disables
`com.apple.gpsd` in launchd's `/private/var/db/com.apple.xpc.launchd/disabled.plist`, as `launchctl disable` would. The
job stays in `launchd.plist` untouched. launchd neither starts gpsd nor publishes its service, so a client's lookup of
`com.apple.gpsd` fails: there is no receiver, and none is faked. It goes with `SCION_GPSD_OFF` (the default):
`SCION_GPSD_JOBOFF=0` leaves launchd's entry alone, and so does `SCION_GPSD_OFF=0` (gpsd as Apple ships it) unless
`SCION_GPSD_JOBOFF=1` is said as well. A build with it off takes the entry out again.

Phone 2, 12 Dec (root B1 with main's sbca and main's gpsd preferences, boot line with `wlinner=3 sbwarm=2`):
- S1, `launchctl bootout` + `launchctl disable system/com.apple.gpsd` at 20:19Z on the running phone: the 10 s launches
  stopped at once (last 20:19:13), and there were 0 more to 20:27. locationd kept its pid (68), and no crash.
- S2 and S3, booted with the override in place: 0 `exec gpsd` (5 and 4 minutes watched), 0 gpsd crashes, 0 locationd
  crashes, locationd one pid; `launchctl print system/com.apple.gpsd` says the service is not found.
- C1, the same root without the override: `CRASH gpsd[276] sig 11` 2 s after its first launch, 3 launches.
- S3 left running for 2 h 01 min (20:33Z to 22:34Z): 0 `exec gpsd`, 0 gpsd crashes, no console line naming gpsd;
  `launchctl print system/com.apple.gpsd` says the service is not found at +1 h 28 and at +2 h 01. locationd kept one pid
  (68) for the whole run, 46 MB at the end, 0 crashes; no crash of any process; no lookup or retry storm on the console.
- Settings > Privacy & Security > Location Services opens (the switch, Location Alerts, Share My Location), no crash.
- Six more boots with the override (3 to 12 minutes each): 0 gpsd launches and 0 gpsd crashes on every one. On one of
  them locationd aborted once, 78 s after its start: the abort described under "locationd: the crash at boot", seen
  before this switch existed, and not a gpsd lookup.

On that result it is the default (12 Dec). Not checked: turning Location Services on in Settings (left as found).

## locationd: the crash at boot

`locationd` dies 0 to 3 times in the first 30 to 60 s after its first start of a boot and then runs for hours (348
crashes over the saved logs: 200 SIGBUS, 148 SIGSEGV; a restart later in the same boot does not crash). One report with
registers is saved (12 Dec, 15 s after launch):

- SIGBUS, and the fault is the program counter: an alignment fault at an odd address inside CoreFoundation's text,
  reached by an indirect call from libdispatch on the queue named `Cohort:0`, the queue that locationd's "silos" (its
  per-service serial contexts) share.
- The item libdispatch took from the queue began with a pointer into CoreFoundation's data, as an Objective-C or
  CoreFoundation object does. libdispatch read "its" function from that and jumped to bytes of a string.
- So a work item on locationd's main queue was run after its memory had been freed and reused, or a queue link was read
  that was never completed. The hang seen once in the same boot as a SIGBUS (a thread spinning in libdispatch, waiting
  for an enqueuer that never finishes) is the same damage seen from the other side.

It is not a missing device node, not a shared-memory map, not a MobileGestalt or registry answer, and not an unaligned
data access in emulated code. What was checked and found right: the kernel's emulation of the atomic instructions the
M3 cores lack (compare-and-swap on the containing 8 bytes with exclusive load and store, and barriers), and the rewrite
of the shared cache's atomics (exclusive pairs with the same or stronger ordering, scratch registers saved, the red zone
kept). No fault of ours was found by reading. Not excluded: a race in locationd's start that real hardware never loses
and this phone does, with daemons competing for eight unequal cores at boot.

`locationd` itself is outside the shared cache: its 2713 atomic instructions are not rewritten and each one traps into
the kernel on an M3 core (14.7 % of all such traps, 30 % during gestures). The root step that rewrites the hottest of
them (`96`, `ENABLE_MACHO_LSE=1`) has not been run on a phone.

### Phone test (silent, observational)

Three boots each, same image, and the count of locationd crash reports and `SWEET EXIT: locationd` lines in the first
120 s (`sweettracename=locationd` on the boot line; `jobmv log locationd` gives its own boot log):

1. as it is (baseline: 0 to 3 a boot);
2. with root step 96 applied (`ENABLE_MACHO_LSE=1` and the hot list): fewer traps in locationd's start;
3. with gpsd off as above: one fewer client conversation during locationd's start.

A configuration with 0 crashes in 3 boots where the baseline had any is a lead, not a proof; six boots settle it.
Report the counts, the signal and the faulting image of each report, nothing else from the reports.

## How iOS 27 expects to reach a GNSS receiver

- `locationd` (runs as root) picks its GNSS device class from the hardware model alone. For this identity it is the one
  backed by gpsd. It talks to the Mach service `com.apple.gpsd`, through the CoreGPS framework's client by default, or,
  with its `UseLegacyLibXpc` preference, through the older XPC client: protobuf requests, responses and indications
  (start, stop, status, fixes, assistance, an NMEA handler), the family [gnssd.md](../gnssd.md) describes for 16.5.
- `gpsd` (user `_gpsd`) loads one vendor library and gives it a transport: PCIe to an Intel baseband, a UART
  (`/dev/cu.gps`), or SPI bytes passed through Apple's always-on processor by a plug-in. The Broadcom library in the
  cache drives Apple's own Broadcom receivers through that last one.
- None of these fits the S9. Its BCM4775 is not a bare receiver on a bus: it runs Samsung's sensor-hub firmware, and the
  GNSS measurement engine is reached through that firmware's RPCs with a position engine expected on the host
  ([gnss.md](../gnss.md)). A `ForceGnssDeviceLibraryName` preference exists in gpsd; writing a device library to
  Apple's undocumented C++ interface is larger and more fragile than answering the service ourselves, and was not
  pursued.
- `locationd` also knows accessory GPS as a source of fixes and fuses it; that is the second way in (an NMEA stream).

## The routes to a position on this phone

**(b) Wi-Fi positioning: likely, small, and the first thing to measure.** locationd's network provider is running (its
thread is in every report). It sends the access points the phone hears to Apple's location service and gets their
surveyed positions back. That request carries no Apple account: it is how an iPad without GNSS positions itself,
signed in or not. What it needs here is what already works or nearly does: Wi-Fi scans reaching locationd through wifid,
a route to the internet, a correct clock, and Location Services on. Accuracy is tens of metres where access points are
dense, and nothing where they are not. Not measured on this build. Size: S if it works as it is, M if the scan results
do not reach locationd. Nothing of account, device identity or attestation is involved, and none of that is to be
touched to make it work. First stage: the owner-present test at the end of this page.

**(a) The GNSS chip: possible on the iOS side, blocked on the radio.** Three parts:

1. Kernel (S, exists): the hub driver powers the chip, loads its firmware and carries its RPCs (`/dev/hakios-gnss`).
   `shub_gnss_probe=1` (scion-kernel #657, default off) asks the engine for its state and nothing else.
2. A provider for iOS (M to L): a Scion daemon that owns `com.apple.gpsd` in place of Apple's (as `bluetoothd` is
   replaced), speaks the legacy protocol to locationd, and reports honestly: no receiver ready, searching, or a fix. It
   is the 16.5 line's `gnssd` (1936 lines) brought to the 27 message set, which has to be read again from locationd 27.
   With no fix to give, it is also the clean end of the gpsd loop: location services see a GNSS that is present and
   has nothing, instead of a service that dies.
3. Measurements and a position (XL, uncertain): on 13 Nov the engine loaded and went through RESET, configuration,
   IDLE and ON, and found **no satellite** in any run, indoors or under open sky. What is left is on the radio side:
   the LNA and antenna switch, the oscillator's configuration, the reference the modem gives the chip on Android. And
   after measurements come, a position engine on the host (Android's is Broadcom's own), or the chip's own low-rate
   engine. Every step of this needs the phone outdoors for minutes at a time.

Order: measure (b); build (a) part 2 with "no fix" answers, because it fixes gpsd for good and is needed by any later
source of fixes, a Wi-Fi-derived or an accessory one included; keep (a) part 3 as research with the owner outdoors.
Stage 1 of (a) is the probe and its host test. It sends no assistance data and takes none from third parties.

## Owner-present tests (not for an agent alone)

- Wi-Fi positioning: Wi-Fi joined, Settings > Privacy > Location Services on, open Maps (or Weather) and allow
  location when asked. Report only: was a position shown (yes/no), how long it took, and the accuracy circle's rough
  size (street, district, city). Never the place.
- Any GNSS run of [gnss.md](../gnss.md): outdoors, several minutes; satellite counts and signal levels only.
