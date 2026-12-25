# The Pixel 10's USB-C connector: plug, power offered, and the way of the data

The kernel's log and console leave the phone over USB, so the first question of every test is whether D+ and D- reach the
connector. This page says what stands between the two, who controls it, what the kernel does about it at each step, and what
to look for in the log. The USB controller itself is in [pixel10-bringup.md](pixel10-bringup.md#usb-the-phone-as-a-device-lga_usb).

**Written and tested on a computer. Nothing here has run on a phone.**

## In short

- **Started with `fastboot boot`, data should work with nothing written.** The boot loader has used USB itself a moment before, so
  every part of the way is on. The default, `lga_usbc=2`, only reads.
- **Started from flash, data should not work until `lga_usbc=3`.** The boot loader leaves the repeater's 3.3 V off then. Step 3
  turns it on. So: first runs with `fastboot boot`.
- The log says at every plug which part is in the way: `lga_usbc: data: open all the way`, or the first part that is not.

## The way of the data

```
connector D+/D-  --  switch in the MAX77779  --  TUSB2E11 repeater  --  Tensor G5's USB 2.0 PHY  --  DWC3
                     USBSW_CTRL = 9              LDO 19 on, LDO 11 on    drivers/usb/lga              drivers/usb/dwc3
```

USB 2.0 uses the same two pins whichever way the plug is in, so this path needs no word about orientation. SuperSpeed would.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| The port controller | part of Maxim's MAX77779, a standard TCPCI register set with Maxim's additions from 0x80 | the stock device tree (`max77759tcpc-spmi@4`), Google's driver | certain |
| Its bus | SPMI, controller `spmi_cpm` at `0x053f1000`, device 4. The same chip's charger is device 3, its gauge 6, its PMIC part 15 | the stock tree | certain |
| Its interrupt | pad 0x27 of `cpm`, low while an alert stands; SPI 611 | the stock tree (`irq-pad-mapping`) | certain as numbers |
| The charger detection (BC 1.2) | in the same chip, runs by itself when VBUS comes; result in `BC_STATUS1` 0x87: 1 computer, 2 computer's charging port, 3 charger | Google's driver; the boot loader reads the same register | strong |
| The switch for D+ and D- | `USBSW_CTRL` 0x93: 9 joined, 0 apart | Google's driver; a mainline Linux port for the same chip uses the same two values | strong |
| The repeater | TI TUSB2E11, I2C bus 10 (`0x3a331000`), address 0x3e | the stock tree (`tiusb2e11@3E`) | certain |
| Its supplies | 3.3 V LDO 19 (`L19M_EUSB`), 1.85 V buck 12 of the second power chip, 1.2 V LDO 11 on its reset line | the stock tree and its overlay; Google's repeater driver asks for the same three voltages | certain |
| Which of them can be off | LDO 19 (fixed at 3.3 V). The other two are marked always on | the overlay in the stock tree | certain as Android's intent; whether they are on before a kernel has run is not said |
| Writes the repeater needs | none: Google's driver only switches the supplies on this phone, and waits 5 ms | Google's driver and the tree, which has no list of settings for it | strong |
| `GLOBAL_CONFIG` 0xb2 bit 6 | the repeater's port off | Google's driver | strong |
| Signs of water | `CC_CTRL1` 0x8c bit 7 (the chip waits for a dry connector), `CC_CTRL2` 0x8d low bits (a measuring current on the CC lines), both CC bits set on a line that shows no sink (its comparator tripped) | Google's driver | the bits strong, what a wet port really shows unknown |

"The stock tree" is the device tree of Google's factory image CP3A.261005.005, with the overlay of board 0x70405; the USB-C nodes are
the same in every overlay for this phone. "Google's driver" is the published kernel source (GPL-2.0: `tcpci_max77759.c`,
`google-eusb2-repeater.c`, `da9188-regulator.c`), read for facts; no code was taken.

### Who else owns these chips

| | |
|---|---|
| **CPM** (power-management processor) | owns the SPMI bus and every supply. The kernel asks it for LDO 19 and 11 through its mailbox; arbitration on the SPMI bus is on, so both may use it |
| **The secure chip** (Titan) | its debug wires come out on the connector's SBU pins behind `SBUSW_CTRL` 0x94. This kernel reads that register for the log and never writes it |
| **AoC, GSA** | nothing found that ties them to the port |

## What the boot loader leaves

From the boot loader of 17.4 (`bootloader-frankel-deepspace-17.4-16433848`), **read by a separate reader** who described it in his own
words; whoever wrote this driver has not opened it.

| | Ordinary start | After `fastboot boot` |
|---|---|---|
| CC lines (`ROLE_CONTROL` 0x1a) | 0x0a, a sink on both | the same |
| `POWER_CONTROL` 0x1c | 0x28, or 0x38 with a cable in | the same |
| LDO 19, LDO 11, 1.85 V | **not asked for** | on |
| The switch, 0x93 | never written: the chip's own state | the same, and data has just passed through it |
| USB-PD (`RECEIVE_DETECT` 0x2f) | never written | the same |
| The repeater over I2C | never spoken to | the same |

Signs from real phones of the same family: the port to the Pixel 10 Pro (NOTICE) writes to none of these parts and has its USB
console after `fastboot boot`, and notes that USB does not start by itself on a cold boot. A mainline Linux whose author uses it daily on a
Pixel 10 Pro Fold (Omamobile, GPL-2.0, read for facts) starts from flash with its port controller's driver switched off, no driver for the repeater, and LDO 19
nowhere in its tree. It reports the USB gadget "bound"; whether a computer then sees it is not said.

## What Android does from plug to data

1. The chip raises CC and power alerts; the port manager waits 170 ms for the CC lines to be still.
2. The chip's own charger detection runs on D+ and D-. The switch is left alone while it does.
3. If the result is a computer (or USB-PD says the other side has data), `USBSW_CTRL` = 9.
4. The USB glue is told "device"; the repeater's driver turns its three supplies on, asks for 3.3 V, 1.85 V and 1.2 V, and waits.
5. At the unplug the supplies go off again.

Nothing in Android's user space is needed for any of it (its USB service bridges DisplayPort, chooses the gadget's functions and
limits the port when it is hot; from the same reader).

## What the kernel does: `lga_usbc=`

Each step includes the ones before it.

| Step | Adds | Writes | Also needs | To undo |
|---|---|---|---|---|
| 0 | nothing runs | – | – | – |
| 1 | reads the port, says every change and the way of the data | none | `lga_spmi=2`; `lga_cpm=3`, `lga_gpio=2` and `lga_i2c=3` to see the repeater | – |
| **2** (default) | tells the USB link when the cable goes and comes, and the battery's driver what is on it | none | the same | – |
| 3 | with a cable in: LDO 19 and then LDO 11 turned on if off, and only if each that is off already stands at its stock voltage (3.3 V, 1.2 V) | "on" for those two supplies, to the CPM | `lga_cpm=3` | power off; a restart alone may leave them on, as `fastboot` does |
| 4 | with a cable in and the charger detection done: the switch closed if open | 0x93 = 9 | `lga_spmi=3` | pull the cable, or power off |
| 5 | with nothing plugged in for 2 s and no sink shown: a sink on both CC lines | 0x1a = 0x0a | `lga_spmi=3` | what the boot loader writes itself at the next start |
| 6 | the chip's interrupt used; the port looked at every 2 s instead of 2 to 4 times a second | 0x12 = 3, 0x14 = 4, bits 0 and 1 of 0x10 cleared | `lga_spmi=3 lga_gpio=2` | the next start |

Every write that does not take is tried three times for each plug, then left. All of them pass one list,
[`hakios.max77779_tcpc_gate.h`](../drivers/usb/typec/max77779/hakios.max77779_tcpc_gate.h) for the chip and
[`hakios.cpm_rail_on.h`](../drivers/soc/lga/cpm/hakios.cpm_rail_on.h) for the supplies; the test tries every register with every value.

**Pulled and put back.** The cable coming out stops the link; coming back, on either side, it starts again and the console returns.
A gap shorter than about 250 ms between two looks may not be seen here; the computer's own bus reset then starts the session again.
A bus that cannot be read is never taken for a pulled cable.

**Without a charger's help.** With `lga_spmi` below 2 the driver says so once and does nothing: the link then runs as it did before.

## The first runs

Always with `fastboot boot`, the cable straight to a computer. `B` stands for the line that works already.

1. **`B lga_cpm=3 lga_usb=5 lga_spmi=2 lga_gpio=2 lga_i2c=3 lga_usbc=1`** (without `lga_gpio=2` the repeater's bus is left out: its two pads
   cannot be turned over to it, and the repeater is not read). Expect `the port controller: vendor b6a product …79` (the vendor's number as
   the chip gives it), `a cable in: a source, side CC1` or `CC2`, and `data: open all the way`. Write down the three lines `plugged in`, `port:` and
   `chip:` as they are: 0x93, 0x12 and the repeater's registers at the start are what no file could tell.
2. **The same with the plug turned round.** The side changes, nothing else does.
3. **Without `lga_usbc=`** (the default, 2). Pull the cable, wait, put it back; ten times, some quick, some turned. The console comes back each time.
4. A wall charger instead of the computer: `a source`, its current, and `charger detection` ending in 3.
5. Only if step 1 names a part that is not open: `lga_usbc=3` for a supply, `lga_usbc=4 lga_spmi=3` for the switch.
6. **From flash**, once all of the above holds: first `lga_usbc=1` with some other way to read the log, which should say `supplies: off: LDO 19
   (3.3 V)`; then `lga_usbc=3`. If it answers `a supply is off and does not stand at its stock voltage: none is turned on`, stop there: setting a voltage is not written.
7. `lga_usbc=6 lga_spmi=3 lga_gpio=2`, last: it saves battery and brings nothing else.

On the USB console, `usb` prints the link's state and the port's at any time.

`lga_cpm=2` prints one more line that others need: `the second power chip's supplies: number 55 at step …`. The boot loader numbers the
supplies of the second power chip 3 higher than Android's kernel does, to the same service. Step 70 (0.75 V) means Android's count, which this
kernel uses; step 105 (1.85 V) means the boot loader's. On a Pixel 10
Pro it is Android's: there the sensors' two supplies on that chip answered to Android's numbers with their own voltages, and the sensors woke
(Anders Madsen's port, from its logs). On this phone it has not been read, so whatever turns on a supply of the second chip checks its voltage
first, as `hakios.cpm_rail_on.h` does. LDO 19 and 11 are on the first chip, where both counts agree.

## What iOS is told

The battery's driver takes the port's answer with its own readings: a computer or a charger, the current offered, and VBUS. The current is
**what the other side offers**, from its CC line (500 mA, 1.5 A, 3 A) and the charger detection (at least 1.5 A for a charging port).
It is not a limit and is never written anywhere. In iOS's power source it shows once the fork's `SweetBattery` passes the three numbers on.

## Described, and left out

| | What it would take | Why not now |
|---|---|---|
| **More than 5 V** (USB-PD) | an answer to the charger's list within 0.5 s: `RECEIVE_DETECT`, the transmit registers, a policy engine, then the charger's input limit moved together with the voltage. Stock offers 5 V/3 A, 9 V/2.2 A and 5 to 11 V programmable | a charger write. And half of it is worse than none: a chip told to receive acknowledges a charger nobody answers, which then resets the port over and over. The log shows `PD messages taken` so that this would be seen |
| **A USB stick, a headphones adapter** (the phone as host) | 5 V out (`EXTBST_CTRL`, the external booster's pad, the charger in reverse), Rp on the CC lines, the DWC3's host half | power out of the phone. Such a partner is seen and said: `something that wants power from the phone: none is given`. The port's rules have a state for it, `TYPEC_PARTNER_SINK`, where the swap would start |
| **VCONN** | `POWER_CONTROL` bit 0 | only marked cables above 3 A, and the above, need it |
| **A wet connector, measured** | the chip drives small currents into the CC lines and measures them | writes to the CC controls. What the chip reports by itself is read and said: `the connector: …` |
| **DisplayPort** | USB-PD first | |
| **SuperSpeed** | orientation (known here), the PHY's firmware | the firmware is Google's |

Faults (`FAULT_STATUS` 0x1f) are read and said when they change. They are not cleared.

## What only the phone can answer

- What 0x93, 0x12 and the repeater's registers hold at the kernel's start, after both kinds of start.
- Whether LDO 19 is off after an ordinary start, and at 3.3 V when it is.
- Whether the chip opens the switch by itself when the cable is pulled. Google's comments suggest the hardware moves it.
- Whether the CPM firmware's own use of the SPMI bus disturbs this driver's.

## The code

| | |
|---|---|
| `drivers/usb/typec/core/` | the port's rules for any phone: `typec_port.h` (attach, side, current, a source's restart), `typec_offer.h` (what the battery is told) |
| `drivers/usb/typec/tcpci/`, `max77779/`, `tusb2e11/` | the standard's registers, the chip's own with its list of writes, the repeater's |
| `drivers/usb/lga/hakios.lga_usbc_run.h`, `hakios.lga_usbc.c` | what one look at the port leads to on this phone; the thread, the interrupt and the way to the other drivers |
| `drivers/soc/lga/cpm/hakios.cpm_rail_on.h` | the two supplies (and the sensors' two) |

All but `hakios.lga_usbc.c` is plain C. Tests: `tools/typec-port-test.sh`, `tools/lga-usbc-test.sh` (the driver itself with a made-up phone, cable,
computer and charger), `tools/lga-cpm-test.sh`, `tools/lga-usb-test.sh`, each with planted mistakes that have to be caught. The model answers as the
sources say the chips do; that the chips do is what the first run is for.
