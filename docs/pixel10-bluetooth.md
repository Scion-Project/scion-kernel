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
| `bt_baud=`, `bt_scan=`, `bt_tty=`, `bt_vsc=`, `bt_trace=` | at step 7, as on the S9 ([BLUETOOTH.md](ios27/BLUETOOTH.md)) |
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
- **iOS's own Bluetooth is not switched on for this phone yet.** Step 7 makes the things iOS's daemon opens, but the step that has iOS use
  them (`tools/ios27/fullroot/steps.d/92-audio-bt.sh`) is left out of the Pixel's root, and was written for the S9's chip. That is the next piece of
  work once step 7 has passed on a phone.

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
- **iOS's side** (above), headphones and their sound with it.
- 9.6 Mbaud, and the faster way of sending the patch.

## Sources

The stock device tree and the vendor image of this model (facts only), Google's published kernel modules (GPL-2.0: facts only), and the Pixel
10 Pro port by Anders Madsen (`Scion-Project/scion-blazer`, MIT), which found the order in which this board's power lines and serial port
come up. No code and no file of any of them is here. [`NOTICE`](../NOTICE) has the credits.
