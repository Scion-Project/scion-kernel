# Open `.hcd` files for the Galaxy S9's Bluetooth (experimental)

Status: **a tool and its tests. Neither file it writes has been sent to a chip.** Nothing here is on by default, and no
root build uses it.

The Bluetooth half of the S9's BCM4361 B2 starts from its ROM. Before the kernel uses it, the driver sends it a `.hcd`
file (`bt=6`, [BLUETOOTH.md](BLUETOOTH.md)): Broadcom's patch, `bcm4361B2_murata.hcd` or `bcm4361B2_semco.hcd`. Those
files are Broadcom's. `tools/bt-open-hcd.py` writes files of our own that hold none of Broadcom's code and none of its
bytes, so that the question "what does the chip do without the vendor's file?" can be put to a phone.

## How it was made: a clean room

Two agents, one direction.

1. A **reader** studied the two vendor files and the driver, and wrote a description of the container format, of what
   kind of thing each part of the file is, and of what the driver checks. The description holds no vendor code, no
   disassembly and no runs of vendor bytes.
2. A **writer** wrote `tools/bt-open-hcd.py`, its test and this page from that description and from this repository's
   own driver. The writer never opened the vendor files, the reader's working files, or the reader's appendix of the
   vendor's configuration values.

What came across as facts and is used: the record framing; the two opcodes; the address the chip's ROM reads a
configuration stream from; the stream's two section headers and its item framing; five item numbers (the crystal's
frequency, the default address, the section pointer, the local name, the build number); the crystal's frequency
(37.4 MHz, which the module's Wi-Fi NVRAM also says); and the chip family's default address, which an S9 reports on the
console before the driver writes the phone's own. What came across and is **not** used: where the vendor's code and
its data go, how many places of the ROM it hooks and at which addresses, and every setting the reader marked as
uncertain, as calibration or as a register table.

## What the tool writes

| File | Command | Bytes | What is in it | What is not |
|---|---|---|---|---|
| Launch only | `tools/bt-open-hcd.py --launch-only OUT` | 7 | one record: Launch_RAM at `ffffffff` | everything: the chip runs its ROM as it is |
| Configuration only | `tools/bt-open-hcd.py --config-only OUT --module semco` (or `murata`) | 158 | one Write_RAM at `00215854` holding a configuration stream (the crystal's frequency 37400 kHz, the default address, a local name of our own that says "Scion open config", build number 1), then Launch_RAM | any code, any hook into the ROM, any register table, any radio calibration |

`--name`, `--address` and `--build` (a number, or `none`) change the three values that are ours to choose. The name
must begin with `BCM` (the driver logs the first such run of 12 or more characters) and may not look like Broadcom's
version string.

The two modules' configuration-only files differ in the name alone. Broadcom's own two files differ in the radio
calibration of the two makers' front ends, which neither open file carries.

`tools/bt-open-hcd.py --check FILE` holds any `.hcd` to the driver's rules (`bcm_hcd_check()` of
`drivers/bluetooth/bcm/hakios.bcm_hci.h`) and prints its structure: the records, the address ranges written, the
launch address and the description the driver would log. It prints no contents.

`tools/bt-open-hcd-test.sh` reads the files back with a parser of its own, holds `--check` against the driver's own
function (built from the header, under the sanitizers) on made-up files for each of the driver's refusals and on 600
files of noise, and catches six faults put into the tool on purpose. It reads no vendor file.

## What is not known

This is what the reader could not tell from the files, and what only a phone can answer.

- **Whether the unpatched ROM works as a radio.** Without a patch the chip has been seen to answer HCI_Reset, Read
  Local Version (LMP subversion `4309`, revision 0) and Read Local Name (`BCM4347B2`), and to take the download
  commands. Inquiry, paging, Low Energy scanning and advertising, connections, encryption, audio links, coexistence
  with the Wi-Fi half and the 4 Mbaud link have only ever run with Broadcom's patch loaded.
- **What Broadcom's patch fixes.** It is large (about 91 KB of code and more than two hundred hooks into the ROM).
  Patches of this kind carry Broadcom's fixes for published Bluetooth security flaws and for interoperability.
  Whether this one does, and what the ROM lacks without it, cannot be seen from outside. **A chip run without it may be
  open to flaws the patch closes: treat an open file as an experiment, not as something to ship.**
- **Whether the ROM reads a configuration stream at all without the patch.** In Broadcom's file the first thing in the
  stream hands control to the patch's code, so which items the ROM understands by itself is unknown. The
  configuration-only file may be ignored, may be honoured, or may upset the chip.
- **The radio's calibration.** With neither file is the transmitter calibrated for the module. Range and output power
  may be poor or out of specification. Keep a test short and indoors.

## Phone test plan (not yet run)

The driver's own lines below are in `drivers/bluetooth/bcm4361/hakios.bcm4361_bt.c` (`module_patch()`)
and `drivers/bluetooth/bcm/` (`hakios.bcm_link.h`: the patch checked and sent; `hakios.bcm_bt.c`: the steps).

**Putting a file on a test root.** The driver looks in `/private/var/hakios/bt/` for `bcm4361B2_murata.hcd` and
`bcm4361B2_semco.hcd`, or for the file `bt_hcd=<name or absolute path>` names on the boot line. The way that needs no
new boot image is to give the open file the module's own name on a test root, in place of Broadcom's:

```sh
mkdir open-bt && cd open-bt
../tools/bt-open-hcd.py --launch-only bcm4361B2_semco.hcd       # the module of the phone: semco or murata
../tools/bt-open-hcd.py --check bcm4361B2_semco.hcd
shasum -a 256 bcm4361B2_semco.hcd > SHA256SUMS
```

and build the test root with `HCD=$PWD/bcm4361B2_semco.hcd HCD_SUMS=$PWD/SHA256SUMS` (root step `92-audio-bt.sh`;
`tools/ios27/audio-bt/60-audio-bt.sh` checks the file against `HCD_SUMS` by name and sum, and would refuse an open file
against the vendor's sums). This was read in the two scripts, not run. Keep the root you came from: going back is
installing it again.

**Experiment 1: launch only.** Expect, in order:

1. `bt: 6: the patch from the root filesystem: ...`
2. `bt: 6: /private/var/hakios/bt/bcm4361B2_semco.hcd: 7 bytes, 1 records: 0 Write_RAM (0 bytes), 0 other, Launch_RAM at ffffffff; "(no description)"`
3. `bt: 6: Download Minidriver (fc2e), then ... ms`, `bt: 6: 0 records sent; Launch_RAM`, and perhaps
   `bt: 6: Launch_RAM unanswered: ... going on`
4. `bt: 6: before the patch ... after it ...: nothing changed, so the patch may not have taken`. Here that sentence is
   the expected result: there is no patch.
5. the `bt: 7:` lines: the baud rate change (or the fallback line `... did not work: the chip off and on again, patched
   again, kept at ...`), `Write_BD_ADDR`, and `bt: 7: the chip's address ...`.

Pass, step by step, each one worth recording by itself: the controller answers after the launch (line 4 appears); the
address is set (the last line shows the phone's own address); `bt scan` on the USB console, or Settings, sees devices;
a pairing with a headset or a keyboard holds for ten minutes; sound plays over it. Fail: no line 4 (the ROM did not come
back from Launch_RAM), `bluetoothd` restarting in a loop, or no device ever seen.

**Experiment 2: configuration only**, only if experiment 1 leaves a working controller. The same steps with
`--config-only`. Line 2 then reads `158 bytes, 2 records: 1 Write_RAM (144 bytes) ... "BCM4361B2 Scion open config
(no vendor code) semco"`. The question it answers is whether the ROM read the stream: if it did, Read Local Name gives
our name instead of `BCM4347B2` and line 4 shows build 1 after the patch; if line 4 still says nothing changed, the ROM
ignored the stream and the file is no better than launch only.

**After either:** put Broadcom's file back (install the root you came from) and check that Bluetooth is as it was.

## Where this could go

If experiment 1 fails, an open replacement needs code for the chip, which is a different and much larger piece of work
than this page. If it passes, the next question is calibration: whether the ROM's own defaults are good enough for the
module, measured against Broadcom's file on the same phone.
