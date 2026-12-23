# The Pixel 10's Bluetooth: what is where, what is written, and the first runs

The Pixel 10's (`frankel`, Tensor G5) Bluetooth is the other half of its Wi-Fi's chip, a Broadcom **BCM4383** revision a3, on a
serial port of the main processor. The driver is the Galaxy S9's, whose chip-independent part is now shared by both phones, with a
small part of this phone's own. The chip's patch and the phone's address are read from the phone itself at run time. **Nothing on this
page has been run on a Pixel 10.** Off unless asked for: `lga_bt=N`.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| The chip | BCM4383, revision a3 | the vendor image's patch names itself `BCM4383A3` | strong; step 5's version settles it |
| Its serial port | a DesignWare 16550, `0x3a352000`, in subsystem LSIO_E; the set's three words before it, at `0x3a350000`, are 2, 0, 0 for a serial port | the stock device tree, Google's published driver | certain |
| Its clock | 200 MHz: 4 Mbaud is a divisor of 3 and 2/16, exactly | the stock device tree | strong |
| Its clocks and reset | 0x1e, 0x06 and 0x16 of the second LPCM block, through the CPM | the stock device tree | certain |
| Its pads | 24 RXD, 25 TXD, 26 RTS, 27 CTS of LSIO_E's pin controller, function 1 | the stock device tree | certain |
| BT_REG_ON | pad 38 of the main power chip (DA9188), set through the CPM | the stock device tree; a Pixel 10 Pro, on the phone | good for this one, not seen on it |
| The low-energy half's line | pad 39 of the same | the same | good |
| Wake lines | to the chip: pad 13 of the AoC's pin controller; from the chip: pad 22 | the stock device tree | certain; **not used**: the chip is never told to sleep (0xfc27 is not sent) |
| Rates | 115200 at the start; 4 Mbaud after the patch (Android goes to 9.6) | Android's configuration of this model | strong |
| Flow control | RTS and CTS, by the port itself | the stock device tree | certain |
| The patch | `/vendor/firmware/brcm/BCM.hcd`, 628,216 bytes, 2,438 commands | a public copy of this model's image (`CP3A.261005.005`) | strong; the size changes with updates |
| Its waits | 50 ms before, 250 ms after it is started | Android's configuration of this model | strong |
| The phone's address | `/chosen/config`, `bt_addr`, in the boot loader's own tree | Google's published driver | strong; whether the property is there is the phone's to say |

The Pixel 10 Pro has another chip (a BCM4390) behind the same port, pads and power lines: what its port showed about those
carries over, what it showed about the chip does not.

## What is written

| File | What |
|---|---|
| [`drivers/bluetooth/bcm/`](../drivers/bluetooth/bcm/hakios.bcm_bt.h) | what both phones share: HCI over a serial port, the patch checked and sent, the rate raised, the address given and read back (`hakios.bcm_link.h`), the console's `bt` and `bt scan`, and what iOS opens (`/dev/cu.bluetooth`, the kernel control `com.apple.uart.bluetooth`, the `bluetooth` registry entry) |
| [`drivers/bluetooth/lga/hakios.lga_bt.c`](../drivers/bluetooth/lga/hakios.lga_bt.c), `hakios.lga_bt_plan.h` | this phone's half: the seven steps, what must be there before anything has power |
| `drivers/bluetooth/lga/hakios.lga_bt_hw.c` | the port's clocks and pads, the chip's two power lines |
| `drivers/bluetooth/lga/hakios.lga_bt_phone.c` | the patch and the address, from the phone |
| [`drivers/soc/uart/hakios.dw_uart.h`](../drivers/soc/uart/hakios.dw_uart.h) | the DesignWare serial port, polled, with its fraction and its flow control |
| `drivers/soc/lga/cpm/hakios.cpm_bt_pad.h` | the one message that sets a pad of the power chip: pads 38 and 39 and no other |
| `drivers/soc/lga/board/hakios.lga_abl.c` | the boot loader's tree: the radios' addresses, the half of the partitions Android runs from; Wi-Fi uses it too |
| `drivers/bluetooth/bcm/hakios.bt_host.h`, `hakios.bt_host_rules.h`, `hakios.bt_scan_cmd.h`, `hakios.bcm_bt_host.c` | the layer between bluetoothd and either phone's chip: its working, its lists, the three forms of a scan command, and its place in the kernel |
| `drivers/bluetooth/bcm4361/` | the S9's and S8's half: their serial port, their power switch, their patch |

Run on a computer, with every planted mistake caught: `tools/bcm-link-test.sh` (the shared conversation against a simulated chip),
`tools/dw-uart-test.sh` (the serial port against a model of its registers), `tools/lga-bt-test.sh` (the whole of this phone's half, step
by step, on a made-up phone), `tools/lga-cpm-test.sh`, `tools/lga-wifi-test.sh`. The units compile with the Pixel 10 kernel's own compiler
settings and link into it. That kernel has not been started, not in QEMU either: QEMU has neither the chip nor its port.

**What a simulation cannot show:** that the pads, the clock and the power lines are what the device tree says; that this chip answers at
115200; that its firmware takes the patch at the pace it is sent; that 4 Mbaud is clean on this board.

## The arguments

| Argument | What |
|---|---|
| `lga_bt=1` | a look: the port's subsystem and the chip's two power lines, read. Nothing is switched |
| `lga_bt=2` | the port powered and found. Then off |
| `lga_bt=3` | ... bytes through the port's own loop; nothing at its pads. Then off |
| `lga_bt=4` | the chip switched on; whether it says it is ready to hear. Then off |
| `lga_bt=5` | ... reset, its version and its name. Then off |
| `lga_bt=6` | ... the phone's own patch sent, the version again. Then off |
| `lga_bt=7` | ... 4 Mbaud, the phone's own address, and the chip stays on for the USB console and iOS |
| **`lga_bt_power=1`** | **allows two writes to the main power chip**: its pads 38 (BT_REG_ON) and 39 (the low-energy half's line). Steps 4 to 7 do nothing without it |
| `lga_bt_alone=1` | steps 4 to 7 without waiting for Wi-Fi |
| `bt_baud=`, `bt_scan=`, `bt_tty=`, `bt_trace=`, `bt_census=` | at step 7, as on the S9 ([BLUETOOTH.md](ios27/BLUETOOTH.md)) |
| `bt_vsc=` | what stands between iOS's bluetoothd and the chip (below). `2`, which this phone has without asking: the whole layer. `1`: only the S9's older table. `0`: nothing |
| `bt_sco=1` | at step 7, the sound of calls on the serial port and not on the chip's own sound pins (below). Default 0: as the chip has it |
| `lga_wifi_slot=a` or `b` | which half of the phone's partitions the patch is from, as for Wi-Fi |

All need `lga_cpm=3 lga_gpio=2`; from step 6 on, the root on the phone's storage. Steps 4 to 7 wait until Wi-Fi is up (`lga_wifi=5`, 7
minutes at most) and do nothing without it: the Pixel 10 Pro's port always started Bluetooth on a chip whose Wi-Fi already ran, and nobody
has seen it work the other way round.

## The first runs, one image each

As [Wi-Fi's](pixel10-wifi.md), and after them: Wi-Fi's step 5 should work first. Go on only when the run before said what it should.

`mkimage.sh -I -U 5 -s 180 -o bt-N.img lga_cpm=3 lga_gpio=2 lga_bt=N`, and from N = 4 on also `lga_wifi=5 lga_bt_power=1` and `-s 600`.
The kernel has to be built with `CONFIG_HAKIOS_LGA_BT=y` where its configuration chooses the drivers (iOS 16.5's); iOS 27's kernel for
this phone always has it.

| Run | What the log should say | If not |
|---|---|---|
| **1** | `the port's subsystem is in state N`; the two lines, `low` or `high`, `an output` | `NOT AN OUTPUT`: stop, and send the log: the pads are not what this page says |
| **2** | `THE SERIAL PORT IS THERE`, its FIFOs and its fraction (4 bits are expected) | the log; nothing of the chip's was touched |
| **3** | `the port hears what it sends itself at 115200 baud` | the clock or the divisor is wrong |
| **4** | **`THE CHIP HAS POWER; CTS is low: it is ready to hear`** | `the CPM does not allow this kernel that of the PMIC`: the power chip refuses, and this way is closed. `CTS is HIGH`: the pads or the power line |
| **5** | the reset answered; a version, `manufacturer 000f`, a name with `4383` | silence: the pads' settings are the first suspect (below) |
| **6** | the patch sent, all of it, and a version that is not the one before | the command it stopped at |
| **7** | `THE CHIP IS UP`; on the USB console `bt` and `bt scan` | "kept at 115200" means that 4 Mbaud did not take: it works, slowly |

- **The patch takes about a minute.** It is sent at 115200 baud. Android asks the chip for a faster way (0xfe72) that is not used here.
- When the chip is not up, the console's `bt` speaks of `bt=7`, which is the S9's argument. Here it is `lga_bt=7`.
- **iOS's own Bluetooth** needs one more thing, on the root: `ENABLE_BT=1` when it is built (next section). Do it once step 7 has
  passed, not before: without the chip, bluetoothd starts over and over.

## iOS's own Bluetooth: bluetoothd on a chip that is not Apple's

bluetoothd is written for Apple's own Broadcom chips. It takes any Broadcom chip for one, and sends commands only Apple's know. Between it
and the chip stands one layer, the same for both phones (`drivers/bluetooth/bcm/hakios.bt_host.h`). **The chip is always asked first**, and
what it answers is what bluetoothd gets, except for what the table below lists.

### What bluetoothd asks, what it gets, and how far it comes

"S9" in the last column is what was seen on a Galaxy S9 with iOS 27 ([BLUETOOTH.md](ios27/BLUETOOTH.md)). "Others" is what ios-hyper's
authors found on other phones and wrote down; none of our phones has shown it. **Nothing of the last column was seen on a Pixel 10.**

| Stage | What is asked | What is answered here | What is known |
|---|---|---|---|
| The transport | BlueTool, then bluetoothd, open the kernel control `com.apple.uart.bluetooth` and set its speed; H4 packets at 4 Mbaud | the kernel's own rate, 8 bits, RTS and CTS; the newest client has the line | S9: works |
| The registry | an entry `bluetooth` with `local-mac-address` and `transport-speed` | made at step 7; the phone's own address, or no entry | S9: works; without a valid address bluetoothd ends |
| Firmware | BlueTool runs `/etc/bluetool/<model>.boot.script` and `.init.script`. Apple's own load a patch | scripts of ours that open the chip and ask its version. The kernel has sent the phone's own patch before | S9: result 0. The Pixel's (`D73AP`) are new |
| Version, name, features, buffers | standard HCI | passed through, both ways | S9: works, `STACK_READY` |
| Set-up of the patch, rate, clock, address, sleep | `0xFC2E`, `0xFC4C`, `0xFC4E`, `0xFC18`, `0xFC45`, `0xFC01`, `0xFC27` | kept from the chip: "done" where it asks for what is so already, else "not allowed" (0x0C). They would undo the kernel's work, or put to sleep a chip nobody wakes | whether bluetoothd sends any of them without Apple's scripts is not known |
| Apple's features | `0xFDDA` | none: a mask of 32 zero bits | S9: refused or answered short, bluetoothd aborts |
| Its double data rate | `0xFDFD` off / on | off: done. On: the chip's refusal | S9: goes on after the refusal |
| Damaged voice packets | `0x0C5A`, `0x0C5B`, which newer Bluetooth no longer has | if the chip does not know them: what was written is read back, nothing else is done | others: the start fails without them |
| Profiling statistics | `0xFCE2` with `0x0D` | if refused: eight zero bytes | others: aborts on fewer |
| Other settings of Apple's | `0xFCE2` with others, `0xFCE9`, `0xFD23`, `0xFFF2`, `0xFE2C` | the chip's own answer, a refusal | S9: `0xFFF2 01`, `0xFCE9` and `0xFE2C` refused, and it goes on |
| Transmit power, list sizes | `0x2007`, `0x204A` (also `0x203A`, `0x203B`) | what the kernel read before bluetoothd came. The first belongs to the old family of low-energy commands and the second to the new one, and a chip refuses one after the other | others: a refused `0x2007` restarts it |
| Statistics of the low-power scanner | `0xFE3B` | if refused: 212 zero bytes | S9: refused, it restarts every 30 s (reason 701); 208 bytes, it aborts |
| Scanning, its parameters | `0xFE37` (Apple's), or the standard `0x2041` | Apple's is sent as the standard command of the family the chip is in, or of the one it can report in | S9: refused, it restarts |
| ... while a scan runs | the same | the chip refuses that: scanning off, the parameters, scanning on, one answer | others |
| Scanning on and off | `0xFE29` (Apple's) | sent as `0x2042` or `0x200C`, by the family of the parameters before it | S9: see "the empty list" below |
| An advertising set's address | `0x2035` before there is such a set | refused by the chip (0x42): kept, given to the chip when the set is made, and only then may bluetoothd hear of the set | others |
| Advertising sets made with Apple's commands | vendor commands | the chip's refusal | others: seen. **Missing**: such a set is never made here, so what advertises that way (AirDrop, Handoff) is not heard |
| Pairing, keys, encryption, connections, data | standard HCI | passed through, never changed, never logged | never tried on iOS 27. iOS 16.5 on the S9 paired with headphones |

**Where it stops today.** On the S9: bluetoothd is up and stays up, Bluetooth is on in Settings, the phone is discoverable, and the list of
devices stays empty. Nobody has paired anything since. On the Pixel: nothing has run; the first thing to find out is step 7 above.

**The empty list, a likely cause.** The others found bluetoothd 27 setting the scan with the standard `0x2041` and starting it with Apple's
`0xFE29`. The S9's table sends the old `0x200C` for that, and a chip that has had a command of the new family refuses the old ones. The
layer sends `0x2042` there. It fits what is on record, and it is a guess until `bt_vsc=2` has run on an S9.

### The switches

- The kernel: `lga_bt=7` and what it needs. The layer is there without asking; `bt_vsc=0` takes it away.
- The root: `ENABLE_BT=1` for `tools/ios27/fullroot/build-full-root.sh` (step `92-bt.sh`, the Pixel only, off by default). It adds bluetoothd's
  and BlueTool's jobs, BlueTool's two scripts and the settings that keep bluetoothd from the scanner only Apple's chips have.
  `BT_SOUND=1` adds iOS's audio server too, for headphones.

### What the log says

Each kind of command is said once, with its number and nothing of what is in it. No address, name or key is in any of these lines.

| Line | What it means |
|---|---|
| `bluetoothd's commands go through the layer ...` | the layer is on |
| `command fdda sub -1 status 01: not known to the chip, answered here: ...` | a row of the table did its work |
| `command .... refused by the chip, and bluetoothd told so` | **the lines to send** if bluetoothd restarts: the last one before it is the first suspect |
| `N commands to the chip, N refused, ...; the last ...., without a reply ....` | when a client goes. A command without a reply is where it hung |

### Sound

| | Headphones (A2DP) | Calls (hands-free, SCO) |
|---|---|---|
| Who makes the packets | iOS: `BTAudioHALPlugin` in audiomxd encodes, bluetoothd sends them as ordinary data over the serial port. No sound chip of either phone is in it | the Bluetooth chip itself. The sound goes in and out at its own sound pins, or as HCI packets on the serial port |
| Pixel 10 | the root's part is `BT_SOUND=1`. **Missing**: a run; what audiomxd does without a speaker's driver; whether a polled port is steady enough at 4 Mbaud; whether the plug-in keeps time by this phone's 38.4 MHz counter (the S9 needed a change for its 26 MHz) | its pins go to the always-on core (AoC): `XAOC_I2S0`'s clock, word and data lines. Android's names for the two ends are `be_bt_rx` and `be_bt_tx`; the AoC's Bluetooth sink is number 2 and its microphone number 1. **Missing**: the AoC's sound service on our side (another piece of work, [pixel10-audio.md](pixel10-audio.md)), those two streams in it, and a device for them in HakiosAudio.driver |
| Galaxy S9 | the root has all of it. **Missing**: a paired device; it played on iOS 16.5 | its pins go to the sound processor (ABOX). **Missing**: ABOX's route for them, and a device for them in HakiosAudio.driver |
| Both, without any sound chip | | `bt_sco=1` moves the sound of calls to the serial port, reads back that the chip did, and the kernel passes such packets both ways. **Open**: whether bluetoothd and `BTAudioHALPlugin` take a call's sound that way. If they do, neither the AoC nor ABOX is needed for calls |

The Pixel has a second way for headphones: the AoC can own the Bluetooth chip's port and send the sound with the main processor asleep.
That saves power, is Google's firmware's doing, and is not planned.

### How it was tested

`tools/bt-host-test.sh`, on a computer: a simulated controller that is as strict as a real one about the two families of commands, scanning,
sets and credits, and bluetoothd's start as the logs and the sources above tell it, written by hand. First the layer alone, with noise and
packets cut anywhere; then the kernel's own files around it, with two threads, a client that goes in the middle of a command, and a controller
that falls silent. Forty-six planted mistakes, each caught. With the S9's setting the test holds that every byte is what it was before the
layer. `tools/ios27/audio-bt/bt-step-test.sh` runs the root's step on a made-up root, there and back. The kernel's files compile with the
Pixel 10 kernel's own compiler settings; **they have not been linked into a kernel, and nothing has met the real bluetoothd.**

## What it will not do

- **Set any pad of the power chip but those two**, or any rail. Even those only with `lga_bt_power=1`. Afterwards BT_REG_ON is low and the
  other line is what it was found as.
- **Switch the chip on with something missing.** The patch and the address are read first.
- **Make up an address, or say it.** The phone's own is used as its boot loader gives it, and read back from the chip. If it is not there, or
  the chip does not have it afterwards, step 7 stops and the chip goes off. No address, whose ever, and no device's name is in the log.
- **Touch Wi-Fi's power**, or the pads of the AoC.
- **Stay on after a failure.** BT_REG_ON low, the pads as they were found, the port's clocks stopped.

## What only a phone can answer

- Does the CPM let this kernel set those two pads of the power chip?
- Are the four pads' other settings (pull, strength, input on) as the serial port needs them? Android sets "input enable" on all four; here
  only their function is changed, as for the I2C buses, and the rest is as the boot loader left it.
- Has the boot loader's tree `bt_addr`? (Android has a second place for it, `/mnt/vendor/persist`, which is not read here.)
- Does the chip start on 100 ms of power, and without Wi-Fi (`lga_bt_alone=1`)?
- Does the AoC want the same port? Android's configuration says it can share it; without Google's firmware running there, it should not.
- Does the chip take the S9's commands for the rate and the address (0xfc18, 0xfc01)? They are Broadcom's common ones, and the first is in
  Android's own configuration.
- Is 4 Mbaud clean, and is polling fast enough for sound?

## Not done

- **Interrupts and sleep.** The port is polled, as the S9's is; the chip never sleeps, which costs battery. The wake lines are known.
- **iOS's side, the rest**: advertising sets for Apple's own commands (AirDrop); the kernel service `IOHIDResource`, without which, the others
  found, bluetoothd drops keyboards and game controllers; the sound of calls (above).
- **Bluetooth off.** Others saw bluetoothd 27 end itself each time Bluetooth is switched off, inside its own code for a serial port. Nothing in
  a kernel can change that. launchd starts it again.
- `/dev/cu.bluetooth` has no layer: it is for tools, not for bluetoothd.
- 9.6 Mbaud, and the faster way of sending the patch.

## Sources

The stock device tree and the vendor image of this model (facts only), Google's published kernel modules (GPL-2.0: facts only), and the Pixel
10 Pro port by Anders Madsen (`Scion-Project/scion-blazer`, MIT), which found the order in which this board's power lines and serial port
come up. What bluetoothd asks for beyond what the S9 has shown: facts from the comments of ios-hyper's Bluetooth driver (APSL-2.0), which
credits hakios-mt6768 and ios-denniz; the routing of calls: Linux's published binding for Broadcom's Bluetooth. No code and no file of any of them is here. [`NOTICE`](../NOTICE) has the credits.
