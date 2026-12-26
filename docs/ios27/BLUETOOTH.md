# iOS 27 on the Galaxy S9: Bluetooth, where it stands and what it needs (12 December 2026)

The S9's BCM4361 has Bluetooth on its own UART (UART_BT); Wi-Fi is the same chip's PCIe half (brcmfmac). The kernel brings the
Bluetooth half up (`bt=7`, drivers/bluetooth/bcm4361/hakios.bcm4361_bt.c over what every such phone shares, drivers/bluetooth/bcm/) and hands the HCI stream to iOS's own BlueTool and
bluetoothd (root step `92-audio-bt`, tools/ios27/audio-bt/README.md).

## Where it stops (from the phones' logs; no new phone run)

| Stage | State | Evidence |
|---|---|---|
| Power, UART, patch, 4 Mbaud | works | every boot's console (phone 1, 12 Dec): BT_EN high, ROM "BCM4347B2", the module's own patch (`bcm4361B2_semco.hcd`, 440 records), version 2.3.9 build 232 |
| The address | works, phone's own | `Write_BD_ADDR (0xFC01) ... from the phone's EFS:/bluetooth/bt_addr (bt_addr_efs=1)`; before the GM pin (phone 2, 24 Nov) the chip kept Broadcom's default, the same on every S9 |
| BlueTool's scripts, bluetoothd on the UART | works | `com.apple.uart.bluetooth: connected ... by pid` (BlueTool, then bluetoothd); up on 10 of 10 boots since xnu #72 |
| Apple's vendor commands | handled | `bt_vsc=1`: 0xFDDA and 0xFE3B answered whole, 0xFE37/0xFE29 sent as LE Set Scan Parameters/Enable; bluetoothd stays up |
| Key storage | works | bluetoothd's log (9 Nov, AUDIO_BT_LOG=1): its keychain items (access group `com.apple.bluetooth`) read and written with result 0; the only errors are -25300 ("not found") for paired devices, of which there are none |
| Settings > Bluetooth | on, discoverable, **no device listed** | phone 2, 22 Nov: "This iPhone is discoverable as "iPhone"", the Devices spinner, an empty list (phone 1 the same on 17 Nov) |
| Discovery results reaching bluetoothd | **unknown** | no trace of an inquiry or an LE scan's results on iOS 27; no bluetoothd log on 24B156 with Settings open |
| Pairing, connection | **never tried on iOS 27** | no record. A2DP played on iOS 16.5 (#226, #175) |

So the first thing that does not visibly work is the device list, and nothing on record says why: bluetoothd may not start an
inquiry, the chip may refuse it or the LE scan, results may come back and be dropped, or nothing was advertising nearby. Pairing
comes after that and has never been reached. `bt_census=N` (below) is the instrument for the next phone run.

**A likely cause, not tried yet (23 December 2026).** Others who run this bluetoothd on such chips found that it sets its scan with the standard
extended command (0x2041) and starts it with Apple's 0xFE29. `bt_vsc=1` sends 0xFE29 as the legacy 0x200C, and a controller that has had an
extended command refuses the legacy ones (status 0C) until it is reset. That gives a daemon that is up and a list that is empty.

## bt_vsc=2: the layer both phones share

`bt_vsc=2` puts drivers/bluetooth/bcm/hakios.bt_host.h between bluetoothd and the chip in place of the table: the table's answers, the scan in the
family of commands the chip is in, and what others found bluetoothd 27 to need besides. What it answers, row by row, and where each fact is
from: [pixel10-bluetooth.md](../pixel10-bluetooth.md), "iOS's own Bluetooth". The Pixel 10 has it without asking. **On the S9 nothing changes
without it**: `bt_vsc=1` is what it was, byte for byte (tools/bt-host-test.sh holds the two against each other). It has not run on a phone.

What to look at on an S9, when phones are used again, in this order:

1. The usual line (`bt_vsc=1`): bluetoothd up as before, the same `bt:` lines. The driver's shared half has changed around the table.
2. `bt_vsc=1 bt_census=10`, Settings > Bluetooth open: does `le-scan-enable` fail with `[0c]`? That would prove the cause above.
3. `bt_vsc=2 bt_census=10`, the same: `command fe29 ... sent as another ... (sent 2042)`, reports counted, and whether the list has rows. bluetoothd
   must stay up for ten minutes. If not, the last `refused by the chip` line before each restart is what is missing.
4. Bluetooth off and on in Settings: does bluetoothd end itself at every "off"? danstronics saw that on
   his S9+ and the root step `93-bt-off` has his cure (two places in bluetoothd, off with `ENABLE_BT_OFF=0`): it should stay up now, and
   Bluetooth should come back when switched on. The kernel keeps BT_EN high either way: "off" is the host being silent, not the chip's power.
5. With the owner: pairing, then headphones (tests 4 and 5 below).
6. A call's sound, last and alone: `bt_sco=1`, and whether SCO packets come at all.

## What bluetoothd needs from the platform (24B156, read from the binary and the logs)

- **Transport.** The job sets `BT_HCI_TRANSPORT=H4:POSIX:com.apple.uart.bluetooth,4000000`: H4 over the kernel control
  `com.apple.uart.bluetooth` (a stream socket; `TIOCGETA`/`TIOCSETA` answered with 8N1, RTS/CTS and the kernel's rate). The newest
  client takes the UART (BlueTool first, then bluetoothd). Apple's own transports (AppleBTHciUC, AppleConvergedIPC, PCIe) are not
  used; their user clients are named in bluetoothd's entitlements but nothing here provides them.
- **The registry.** A service named `bluetooth` under the platform with `local-mac-address` (6 bytes, written order) and
  `transport-speed` (hakios.bt_node.cpp). Without a valid address bluetoothd exits ("No bluetooth on this device", iOS 16.5).
  `transport-encoding` is absent, so BlueTool takes it for a UART.
- **Power and wake.** BT_EN (PCAL6524 P0_7) and BT_WAKE (gpg2-0) are driven high by the kernel and stay so; BT_HOST_WAKE
  (gpa2-3) is an input, not used. No low-power mode: the host never lets the chip sleep, and bluetoothd's LPM vendor commands
  are left as the chip answers them. No transmit-power, SAR, country-code or antenna command is answered for the chip (those
  bluetoothd sends are rejected by the chip and left so: its stock behaviour).
- **Firmware.** The kernel loads Broadcom's patch at `bt=6` from `/private/var/hakios/bt/` (the module's own, chosen by what
  Wi-Fi read from the chip's OTP); BlueTool's `N104AP.*.script` then only set up the controller, they load nothing.
  An experiment with files of our own that hold none of Broadcom's code, written in a clean room and not yet run on a
  phone: [BLUETOOTH-OPEN-HCD.md](BLUETOOTH-OPEN-HCD.md).
- **The address.** The phone's own, Samsung-provisioned address from `EFS:/bluetooth/bt_addr`, read only, written to the chip
  with Broadcom's Write_BD_ADDR, read back with Read_BD_ADDR. Without it the chip keeps Broadcom's default, which every S9
  shares: such a phone must not be paired with anything. Nothing makes an address up.
- **Key storage.** Link keys, LE long-term keys, IRKs and the phone's own root keys (IRK, ER, ...) are generic-password keychain
  items in access group `com.apple.bluetooth`, accessibility "always" / "always, this device only" (and "until reboot" for
  some), some sys-bound in the system keychain; device records in `/var/mobile/Library/MobileBluetooth/` (`*.db`, plists).
  On this port the keychain works through the kernel's key store (docs/ios27/KEYSTORE.md):
  items are kept by securityd, and their keys are **not protected by any hardware** (there is no Secure Enclave; the wrapping key comes from a number the phone shows). That is the same
  software-backed path every keychain user on this image takes today; nothing Bluetooth needs is beyond it, and nothing here
  fakes a hardware key.
- **Entitlements and MobileGestalt.** This kernel has no sandbox or AMFI enforcement (`sweet_amfi.c`); `sweet_priv_ent=1` grants
  privileges by entitlement. One refusal shows every boot: `SWEET Sandbox: bluetoothd privilege 1002 denied` (process info of
  other processes); not yet tied to any failure. bluetoothd reads MobileGestalt (`MGCopyAnswer`, product type) and TCC
  ("Unable to construct an identity to kTCCServiceBluetoothAlways" in the 9 Nov log): open questions, not known blockers.

## bt_census=N: counts only

At `bt=7`, `bt_census=N` says every N seconds (while something changed) and when the client closes, on the console:

```
bt: census: heard: inquiry 12, LE 340 + extended 0 + directed 0 reports; ~9 addresses (bits of 256); RSSI >=-50:3 -51..-60:40 ...
bt: census: commands sent/ok/failed: scan-enable 3/3/0[03] inquiry 1/1/0 le-scan-params 2/2/0 le-scan-enable 4/4/0[01]
bt: census: events: inquiry-complete 1 ext-inquiry-result 12 le-adv-report 170
bt: census: SMP to chip; from chip; ACL to/from chip 0/0; not a packet to/from chip 0/0
```

It reads copies of the H4 bytes both ways (what goes to the chip after `bt_vsc`, what the chip sends before it) and keeps counts:
the discovery, connection and pairing commands of `bt_census_cmds[]` with their replies' status, the events of
`bt_census_evts[]` with their last failing status or reason, discovery reports with an RSSI histogram and a 256-bit map of 8-bit
address hashes (its bit count is roughly the number of addresses heard), SMP codes and Pairing Failed reasons. **No address,
name, class, advertising byte, key or confirm value is kept or said** (tools/bt_census_test.c checks that two streams that differ
only in who was heard give the same text). Off by default.

## Phone tests (silent; in this order)

1. **Controller up, address** (any time, no owner needed): a boot with the usual line plus `bt_census=10`. Pass: the `bt: 7:`
   lines as above with the EFS address, bluetoothd connected, `census every 10 s` said.
2. **LE scan sees advertisers** (no owner needed): open Settings > Bluetooth for 60 s, then close it. Record only the census
   lines. Pass: `le-scan-enable` sent and ok, `le-adv-report` (or extended) > 0 and an RSSI histogram; if 0 reports with the scan
   ok, the chip hears nothing (or nothing advertises) and the next look is the scan's parameters; if the scan enable failed, its
   status says why.
3. **Classic inquiry** (same run): pass: `inquiry` sent, `inquiry-complete` with no failure, and `inquiry-result*` counted when
   a discoverable classic device is near. Whether the Settings list shows anything is recorded as yes/no and a count of rows,
   not their names.
4. **Owner present only: pairing** with the owner's own headphones or keyboard, the owner at the phone. Record the census lines
   (`link-key-request`, `iocap-*`, `confirm-request`, `ssp-complete`, `enc-change`, `SMP` codes, `le-ltk-request`) and the result.
   Never pair with anyone else's device.
5. **Owner present only: A2DP** to the owner's headphones, as on iOS 16.5 (#226), at a low volume.
