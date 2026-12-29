# Galaxy S9: mobile data under iOS 16.5

December 2026. Seen on one SM-G960F (starlte) with a Play SIM (260-06, Poland), LTE: `pdp_ip0` gets an IPv4 address,
scion-celld publishes it to configd, and Safari and applications use it. Off by default. Other networks, a SIM with a PIN, IPv6
and roaming have not been tried. No SMS. Calls are not part of this.

This branch was run on that phone on 26 December: registered, the data context active, Safari on mobile data, 4.4 MB down with no
packet dropped. The data context was up about 6 s after the attach profile was sent, by the log's one-second lines. The log lines at the end are from one of those.

Run again on 29 December from `main` (67bda38e), kernel, small root and system image all built from it:

| boot arguments | seen |
|---|---|
| those below, with `cp_iaa=2` | registered on LTE, the context active, `pdp_ip0` up, web pages in Safari over mobile data; no panic |
| the same without `cp_iaa` | registered; the context defined about 5 s later (the wait there is without `cp_iaa`), then the activation refused with 0x8005, as before: this network wants the attach profile. The modem goes back to low power; iOS runs on |
| no modem arguments (the configuration's defaults) | iOS starts, the modem registers, no data context (no `cp_apn`) |

## What iOS shows

- The signal bars are drawn from `kern.hakios.cellular_*` by `userland/src/inject_sb.c`. They stayed empty until its calls into the status
  bar were corrected: on 16.5 the setters take the value alone, not the data and the value. With that, 4 bars at -87 dBm.
- The network's name beside them, and Settings > Mobile Data: `telephonyd` describes one subscription while the modem has a SIM
  ([telephonyd.md](../telephonyd.md)), and `baseband=1` has the loader tell iOS that there is a modem. Before that iOS said "No SIM" with the SIM in use.
  Seen on the phone with this repository's kernel, small root and loader: the name, the bars, the menu. The Mobile Data switch was tried with Wi-Fi off: a page loads, does not with it off,
  loads again. With the radio put in low power (`kern.hakios.cp.go=2`) the menu and the SIM stay, and the status bar shows neither bars nor a name.
  The use shown is all of `pdp_ip0`'s as one entry: the kernel does not count by application. It goes on
  counting after a restart (19.3 MB before, 19.6 and then 23.0 MB after).
- The modem looks for the SIM once, at the start: after putting one in, restart the phone. In the log `SIM status: 82` or `83` is ready, `80` is no card.
- No calls, no texts, no choice of the network by hand.

## Two things were missing

**1. The secure world refused the modem's image behind the UEFI.** The check (SMC 0x82000700, mode 0) answered 0x82001010 from
XNU, and 0 when the same steps ran straight after S-Boot, before the UEFI and Carbon. So a pre-stage
(`tools/starlte-modem-prestage/cppre.c`) runs first, in the S-Boot loader: it wipes the modem's memory, powers its domain, copies
BOOT, MAIN and VSS from RADIO and nv_data.bin from EFS (both read only), and has them checked. It does not start the modem.
XNU's driver does, told by `cp_pre=1`. The UEFI's payload normally lands at 0xF0000000, which is that memory, so
the image is built with the landing place moved to 0xE4000000.

**2. The LTE attach had no access point name.** Every activation was refused with 0x8005 until the initial attach profile
(0x0D14) was set, as Android's RIL does. With `cp_iaa=2` it is set before the radio is on.

A smaller one: Samsung's EFS has ext4's "encrypt" feature flag on the whole file system although nv_data.bin is not
encrypted. The reader now refuses an encrypted inode, not the file system.

## Boot arguments

`cp=7 cp_nv=2 cp_rfs=1 cp_if=1 cp_apn=NAME cp_act=2 cp_iaa=2`, with NAME your operator's access point name.

| argument | what it does |
|---|---|
| `cp_iaa=1`, `2` | the LTE attach profile after the registration (the modem attaches again, about 10 s), or before normal mode |
| `cp_act=2` | the activation in the layout the phone's own RIL sends (105 bytes) |
| `cp_cid=N` | the data context's number, 1 to 8 (1) |
| `cp_gq=1` | the modem's contexts and packet state asked for and the first bytes of the answers logged |
| `cp_if_kb=N` | the limit through `pdp_ip0` in a boot, 2048 KB unless set: raise it to browse, mind your plan |
| `baseband=1` | the loader: the iPhone's `/baseband` node, by its type alone, so that Settings has Mobile Data |
| `tel_sim=0` | `telephonyd` says "no SIM" whatever the modem says |
| `cp_pre=N` | written by the pre-stage: 1 accepted, 2 refused, 3 RADIO, 4 power, 5 a copy's CRC, 6 EFS. Not set by hand |

`kern.hakios.cellular_data_on=0` takes the address and the route off `pdp_ip0` (the Mobile Data switch); 1 brings them back.
`kern.hakios.cellular_{up,registered,bars,dbm,data,radio,bytes,operator,plmn}` are for the status bar, `cellular_{sim,roaming}` for `telephonyd`: a phone
that loses its service keeps its SIM, and one away from home is said to roam (roaming has not been tried).

## Building

```sh
tools/starlte-modem-prestage/build.sh twrp.img out.img cp=7 cp_nv=2 cp_rfs=1 cp_if=1 cp_apn=internet cp_act=2 cp_iaa=2 baseband=1
```

The boot line holds 607 characters, and the loader cuts a longer one at its end. `cp_pre` is put near the start of the line for that reason: with it cut
off, the driver leaves the modem alone. Look at the end of `boot-args =` in the log if an argument seems to do nothing.

`twrp.img` is your own copy of this phone's TWRP or BOOT image. Nothing is flashed by it. **Back up EFS first**: it holds the
phone's IMEI. The pre-stage and the driver only read RADIO and EFS; what the modem writes to its NV stays in RAM.

## In the log

```
cp: cp_pre=1: the S-Boot pre-stage loaded the image and the secure world ACCEPTED it before the UEFI (RESET_SEQUENCER_STATUS 5); ...
cp: STAGE 5: the LTE attach profile (0x0D14, 194 bytes) before normal mode (cp_iaa=2): the first attach carries it
cp:   REGISTERED 1398 ms after normal mode was asked for
cp: STAGE 6: THE ACTIVATION IS ACCEPTED 6 ms after it was asked; watching it
cp: pdp_ip0: the context's IPv4 address (first octet 10; the rest not logged) put on it: done (0)
cp: pdp_ip0: up 414 packets (38834 bytes), down 736 (852540 bytes), dropped 0 up 0 down
```

The message layouts were read from the phone's own RIL (G960FXXUHFVG4) for these facts; no code of it is copied and none of it
is here.
