# The Pixel 10's modem: what is where, what is written, and the first runs

The Pixel 10 (`frankel`, Tensor G5) has a Samsung **S5400** modem: a chip of its own with its own processor, memory and signed
firmware, behind the first of the phone's two PCIe ports. It starts from nothing at every boot: the phone gives it power, its ROM asks
for a boot loader over the link, that one takes the rest. After that the two talk through a piece of the phone's memory and a doorbell.
The GPS chip's firmware goes the same way ([pixel10-gnss.md](pixel10-gnss.md)). **Nothing on this page has been run on a Pixel 10.**
Off unless asked for: `s5400=N`, and from step 3 on `s5400_power=1`.

**No emergency call can be made with this.** Calls and texts are not the kernel's: with `s5400_user=1` a program has the telephone
(`scion-phoned`, `docs/pixel10-cellular.md`), without it there are none.

## The rules it keeps

- **Nothing of the phone's is written.** The modem and EFS partitions and `/vendor` are only read, through one function
  (`partition()` in `hakios.s5400_files.c`) that has no writing half, by two file-system readers that have none either
  (`hakios.ext4ro.h`, `hakios.f2fsro.h`). An EFS that Android did not close is refused, not guessed at.
- **What the modem writes stays in memory** (`hakios.modem_store.h`) and is gone at power-off. It is kept across the modem's own
  crashes, so it sees its files as it left them. The brief for this driver allowed a copy on Scion's own disk; there is none, on purpose.
  What it means: every start of this kernel is, for the modem, a start from the state Android last left. What it learned here (the last
  networks, its own statistics) it learns again. Back in Android it finds Android's state, as if this kernel had never run.
- **The phone's own numbers are passed on and never looked at.** The boot loader puts two 16-byte fields and a 64-byte signature into
  its device tree; Android copies them into the block the modem is handed, and so does this, unchanged. They are not parsed, printed, summed,
  kept elsewhere or shown to user space, and the block is wiped when the modem is off. If one is missing **the modem is not started**:
  Android goes on with zeros there, which would show the modem a blank identity. No argument can set or change them.
- **The firmware is the phone's own and goes in as it is.** The ROM and the boot loader check it themselves. Android asks its secure world
  (the GSA) for nothing on this way, so there is nothing to ask here either.
- **The log says what was found, never what is in it.** The host test runs the driver on two made-up phones that differ in all of
  the owner's data and wants the same log from both.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| The chip | S5400, PCIe `144d:a5a5` in its ROM, port 0 of two (subsystem HSIO_N) | the stock device tree; a Pixel 10 Pro and a Pixel 10a, on the phones | strong |
| Its lines | HSIO_S pads 6 CP_PWR_ON, 2 NRESET, 7 CP_WRST_N, 5 PM_WRST_N, 4 AP_ACTIVE, 3 DUMP_NOTI; LSIO_E pad 14 PARTIAL_RST_N; LSIO_S pad 38 AP2CP_WAKEUP; from it, CPM pads 25 CP2AP_WAKEUP, 11 PHONE_ACTIVE, 26 CP2AP_CP_WRST_N | the stock device tree (its overlay for this board) | certain |
| Their order and waits | `hakios.s5400_plan.h` | Google's published driver | strong |
| Its power chip and clock buffer | not talked to | a Pixel 10a's modem started without; Google's driver writes to them only after some resets | good; not seen on this phone |
| Memory it shares | `0xea400000` 12 MiB (queues, control words; its last 4 MiB, at 8 MiB, the GPS chip's firmware), `0xe8000000` 32 MiB (packets), `0xf6200000` 4 KiB (its boot words and its interrupts) | the stock device tree; the same places on a Pixel 10a | certain |
| Its ROM's link | generation 1, one lane; full speed after the boot loader | Google's published driver; a Pixel 10a | strong |
| Its interrupts | have to be switched on or its ROM never writes a boot stage; one vector, up to 200 ms late | a Pixel 10a | strong; this driver switches them on and looks at the memory instead of taking them |
| The boot loader | `0xb400` bytes, stage `0x3fff`; the rest of `BOOT`, stage `0xffff` | the phone's own `cbd`; Google's published driver | strong |
| The rest | parts 1 to 10 of `modem.bin`'s table, 0xc000 bytes at a time, each answered | the phone's own `cbd` and `modem.bin` | strong |
| The radio's configuration | a row of `hardware_config.json` for the board's hardware number, one `RF_CFG_….gz` | the phone's own `cbd`, `hardware_config.json` | strong; which row this phone has is the phone's to say |
| The NV files | `nv_normal.bin`, `nv_protected.bin`, 512 KiB each, in the root of `efs` (f2fs) | the phone's own `cbd`, `rfsd`, `fstab` | strong |
| The hand-over block | 161 bytes at `0x82c` of the shared memory | the phone's own `cbd`; Google's published driver | strong |
| Its frames | `0xABCD`, 12 bytes in front, two pairs of byte queues; packets through rings of their own | Google's published driver | strong |
| Its files, telephony, GPS messages | `hakios.s5400_rfs.h`, `_ril.h`, `_gnss.h` | the phone's own `rfsd`, `gnssd` and radio library | good; not seen on a wire |

"The phone's own …" facts were read by a **separate reader**, who described layouts and orders in his own words; this driver was written from that
description. (The author of the driver had, before that rule, looked at `cbd`, at part of `rfsd` and at the modem partition's list of files himself.)
Where Google's published modules (GPL-2.0) are named, facts were read there and no code was taken. The Pixel 10a's are from
[omamobile](https://github.com/omamobile)'s notes on its own phone, the first S5400 known to have run with an open system around it.
Images read: factory `CP4A.261205.008.B3`.

## What is written

| File | What |
|---|---|
| [`drivers/modem/sipc/`](../drivers/modem/sipc/hakios.sipc_mem.h) | what the S9's modem and this one share: byte queues, control words, the image's table, `pdp_ip0`, `kern.hakios.cp`; and for this one frames (`hakios.sit.h`), packet rings (`hakios.pktproc.h`), files in memory (`hakios.modem_store.h`) |
| [`drivers/modem/s5400/hakios.s5400.c`](../drivers/modem/s5400/hakios.s5400.c) | the steps, the thread, what happens after a crash (three more starts, then off) |
| `hakios.s5400_files.c` | everything read from the phone |
| `hakios.s5400_hw.c` | the lines, the memory, the link and its doorbell |
| `hakios.s5400_start.c` | off, on, boot loader, download, ready |
| `hakios.s5400_link.c` | frames in and out, commands, files, the link's sleep |
| `hakios.s5400_radio.c` | the radio, the SIM, registration, one data context as `pdp_ip0` |
| `hakios.cell_dev.c`, `hakios.cell_talk.h` (`drivers/modem/sipc`), `hakios.s5400_user.h` | `/dev/scion-modem`: the telephony for one program of root's, and what it may ask |
| `hakios.s5400_gnss.c` | the GPS chip's firmware handed over |
| `hakios.s5400_*.h` | the same as plain C without a kernel |

User space sees it through `kern.hakios.cp`, as on the S9: `scion-celld` ([cellular.md](cellular.md)) needs no change for state, signal, operator and data.

## The arguments

All need `lga_cpm=3 lga_gpio=2` and the phone's storage (`ufs=`).

| Argument | What |
|---|---|
| `s5400=1` | **a look.** The power states of the parts its lines are in, and the three lines it drives. Nothing switched, no storage read |
| `s5400=2` | ... everything a start needs is read and checked; the shared memory is free. Nothing switched |
| `s5400=3` | ... **its power**, its ROM on the link. Then off |
| `s5400=4` | ... its boot loader runs. Then off |
| `s5400=5` | ... all of its image, "ready for messages". Then off |
| `s5400=6` | ... and kept: messages, its files, started again after a crash. The radio is told to stay off |
| `s5400=7` | ... the GPS chip's firmware handed over |
| `s5400=8` | ... the telephone |
| `s5400_power=1` | without it steps 3 to 8 end where 2 does |
| `s5400_radio=1` | without it step 8 is step 7: **the radio transmits** |
| `s5400_sim=2` | the second half's SIM (an eSIM), not the tray's |
| `s5400_apn=NAME` | a data context, at home only; without it none is asked for |
| `s5400_kb=N` | kilobytes both ways for this boot, 2048 without it |
| `s5400_route=1` | a default route through it if there is none |
| `s5400_user=1` | with `s5400=8`: the telephone is a program's, through `/dev/scion-modem`. `s5400_apn=` is then not used, and until that program says so the radio is not switched on |
| `s5400_sleep=1` | the link sleeps when the modem lets go of it, as on Android. Off: a Pixel 10a hung twice in this |
| `s5400_hwid=0x…` | the board's hardware number (`getprop ro.boot.cdt_hwid` in Android), only for a boot loader's tree without it. It says which parts the phone has, not which phone it is |

## A program has the telephone (`s5400_user=1`)

`/dev/scion-modem` is for root and for one program at a time. One read or write is one whole telephony message; `poll()` works.

- **Whether there is a modem** comes in line with its messages, as one of 8 bytes that no modem says: `ff 01 00 00 08 00 00 00` it talks,
  `ff 00 …` it is gone. It is the first thing read. "It talks" a second time means that it started over: all that was asked is void. The
  modem's own three words for that (ready, reset, restarted) are not given on beside it.
- **What may be asked is a list** of 32 numbers (`hakios.s5400_user.h`), checked with the message's length and head before the driver's thread sees
  it; anything else gets `EPERM`. No order that writes the modem's memory, its identity or a SIM lock is on it.
  "Radio on" is refused without `s5400_radio=1`, and in its form for emergency calls always.
- **The driver asks nothing beside it** but the version, and says "radio off" itself where the radio has no leave, before anything of
  the program's. It hears every answer too, so `kern.hakios.cp` and `pdp_ip0` follow the program's SIM, network and data context (number 1).
  Questions have numbers of their own: the program's begin at `0x40000000`.
- **A program that does not read** for 64 KiB loses what waits, and is told so by "it talks" once more.
- Messages are never logged, and are wiped once they were read or sent.

## The first runs

Before each: **switch the phone off from Android** (not by a reset: an EFS that was not closed is refused), keep it on the charger, and keep
the console's log. One step per boot. Each line below is what the log has to say before the next is tried.

1. `s5400=1`. The four subsystems with a state each; the three lines low. A line that is high means the boot loader left the modem on: stop, and say so.
2. `s5400=2`. `the phone's own fields present, its signature present`; a board of platform 7, product 3; `modem.bin of modem_a` or `_b`,
   10 parts; a radio configuration; both NV files `present`; `is over at step 2: nothing of it has power`. *Missing fields:* stop
   there; it cannot be started and nothing should be put in. *No hardware number:* `s5400_hwid=`. *Memory in use:* the loader (below).
3. `s5400=3 s5400_power=1`. The lines as the boot loader left them, `THE MODEM HAS POWER`, `the link is up: generation 1, 1 lane(s)`, `the modem is off`.
   *Nothing behind the port:* the lines or the port's own power. This is the step that shows whether the power chip needs a word after all.
4. `s5400=4 s5400_power=1`. Boot stages `3fff` and `ffff`, the link a second time, faster. *Stage 0:* its ROM does not see the
   memory (the interrupts, or addresses that do not go through as they are); the boot words are in the log.
5. `s5400=5 s5400_power=1`. `the download is over`, `its main image runs`, `READY FOR MESSAGES`. A Pixel 10a took about 2 s for all of it.
6. `s5400=6 s5400_power=1`, ten minutes. `it talks, version g5400…`, `radio off`; the counts once a minute; no `THE MODEM IS GONE`. Its file
   requests should not all be refused.
7. `s5400=7 s5400_power=1`, then `lga_gnss=2 lga_spi=3` with it. `THE GPS CHIP RUNS`; then the daemon's own log ([pixel10-gnss.md](pixel10-gnss.md)).
8. `s5400=8 s5400_power=1 s5400_radio=1`, **with the owner's word, for it transmits on a real network**: SIM ready, `at home`. Then
   `s5400_apn=…` with a small `s5400_kb=`, and one ping over `pdp_ip0`. Only then `s5400_sleep=1`, in a run of its own.

A stop is always the same: the lines off, the block wiped. If the phone hangs in 3 or 4, hold the power key: nothing was written, and Android
starts its modem from nothing.

## What is likely to stop data

- **The maker's own channels** (`0x81` to `0x88`) are counted and dropped. Android has a closed program there that gives the modem the operators'
  files and the radio's abilities. A Pixel 10a's modem registered but passed no data until that program ran. If this phone shows the
  same, somebody has to describe those messages first.
- **eSIM.** A phone sold without a tray card has its SIM on the second half: `s5400_sim=2`.
- **The simplest form of the context request** is sent, IPv4 only and not while roaming.

## Tested, and what that does not show

On a computer, with sanitizers, every planted mistake caught:

| Test | What |
|---|---|
| `tools/modem/s5400-test.sh` | the whole driver, its seven files and `/dev/scion-modem` as they stand, on a made-up phone (pads, port, storage with real file systems) with a made-up modem: every step, every refusal, crashes, a modem that writes anything anywhere; writes to partitions, the owner's data in the log, blank or altered fields, power or radio without leave are among its mistakes. With a made-up program too: woken for every message, told of every crash, refused what is not on the list |
| `tools/modem/s5400-codec-test.sh` | the plain-C parts |
| `tools/modem/f2fsro-test.sh`, `ext4ro-test.sh` | the readers, on images their file systems' own tools made, whole and damaged |
| `tools/modem/sipc-test.sh`, `shannon-codec-test.sh`, `shannon-test.sh` | the shared part, and the S9's driver on it |

The made-up modem was written from the same descriptions as the driver. **What both have wrong, no test here can show**, and it says nothing about
timing, the link's quality or the radio.

## What the loader has to do

Keep XNU and the kernel out of `0xe8000000`+32 MiB, `0xea400000`+12 MiB and `0xf6200000`+4 KiB (scion-frankel). The driver checks that itself and stops
at step 2 when it is not so. The boot loader's tree has to be kept, as Wi-Fi and Bluetooth need it too.

## What only a phone can answer

- Are the two fields and the signature in the boot loader's tree where Android looks, and is the hardware number?
- Does the modem start without a word to its power chip, as the 10a's does?
- Does it see the packets' memory at the `0x20000000` it is told (the same number as on the 10a), and does the port let its addresses through as they are?
- Which radio configuration is this board's?
- What does the modem do when its backup is answered with "failed", and with files that are never kept?
- Is `kepler.bin` as it is enough for the GPS chip? Android changes some settings in the chip afterwards (left out here).
- Does the link go to sleep and come back cleanly?

## Not done

- **The voice path** (it goes through the always-on core), and so calls that can be heard, and emergency calls. Without a program a text the modem
  announces is not acknowledged, so the network keeps it.
- **Apple's CommCenter.** It speaks QMI to its own modem; a translator would be needed. Until then the state is `scion-celld`'s.
- **The modem off before the phone restarts.** The kernel's restart cuts it off as it is; Android always starts it from nothing.
- **Interrupts.** Everything is looked at, every 10 ms when idle: costs battery.
- **IPv6, roaming, a PIN.** A locked SIM stays locked: a wrong PIN counts.
- **The GPS chip started again** after a crash of its own (after one of the modem's it is).
- **A crash's dump.**

## Sources

The stock device tree and files of `CP4A.261205.008.B3` and `CP3A.261005.005`, Google's published kernel modules (GPL-2.0, facts), f2fs's and ext4's
published disk formats, [omamobile](https://github.com/omamobile) (facts), Anders Madsen's port to the Pixel 10 Pro (MIT). [`NOTICE`](../NOTICE) has the credits.
