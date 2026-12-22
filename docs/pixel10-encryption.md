<!-- SPDX-License-Identifier: MIT-0 -->
# The Pixel 10's flash encryption: the keys, and how far it is

**Off by default, and nothing on this page has run on a phone.** The Pixel 10's (`frankel`, Tensor G5) UFS host can encrypt what goes to the flash, with keys that only
Google's security processor (the GSA) ever sees. This page is how that is used for the iOS partition, what was tested, and what is not known. The host's registers and
the facts read about them are in [pixel10-bringup.md](pixel10-bringup.md#inline-encryption).

## What is written

| Part | State |
|---|---|
| The host's own report (`hakios.ufshc_crypto.c`) | written, checked on a computer; no slot touched |
| The mailbox to the GSA (`drivers/soc/lga/gsa/`, `lga_gsa=`) | written, checked on a computer against a model of it (`tools/lga-gsa-test.sh`) |
| Which commands are encrypted (`hakios.ufs_encrypt.h`), the partition opened and made (`hakios.ufs_encrypt_open.h`) | written, checked on a computer against a model of the flash, the engine and the GSA, the power lost at every write (`tools/ufs-encrypt-test.sh`) |
| The slot, the stop of all I/O around it, the registers (`hakios.ufshc_encrypt.c`) | written; in QEMU, whose controller has no inline encryption, the kernel starts, ordinary writes go on as before, and a partition that is to be encrypted, or that has a key's record, stays closed to reads and writes (`qemu/lga-ufs-write-test.py`, cases `noengine` and `recorded`). **The slot itself was never programmed anywhere** |

Each step is off without its boot arguments. **Steps 2 and up on a phone need its owner's go first**, and one step is to be seen working before the next.

| Step | Does | Arguments, beside `ufs_native_soc=lga ufs_native_step=5` |
|---|---|---|
| 1 | looks: the host's abilities, our slot's word, the mailbox, the GSA's SMMU. Reads only | `lga_gsa=1` |
| 2 | asks the GSA for one key and throws it away: does it answer, and how long is a key | `lga_gsa=2` |
| 3 | makes a key, wraps it for this boot, puts it into slot 14, empties the slot. Nothing is stored and the flash is not written | `lga_gsa=3 ufs_native_allow=NAME ufs_native_encrypt=3` |
| 4 | the partition is encrypted: made if it holds nothing, opened if it has a key | `lga_gsa=3 ufs_native_allow=NAME ufs_native_encrypt=4` |

`ufs_native_encrypt=1` with `ufs_native_allow=` is step 1 for our slot's word. The kernel needs `CONFIG_HAKIOS_LGA_CPM`, `CONFIG_HAKIOS_LGA_GSA` and `CONFIG_HAKIOS_UFS_ENCRYPT_GSA`. As for writing at all: no image
`mkimage.sh` makes today knows these arguments.

## What is encrypted

Only the one partition `ufs_native_allow=` names, and only through the [write guard](pixel10-bringup.md): what may be written is decided there, of the same command, encrypted or not. Every command is
judged twice just before it is sent (`hc_command_refusal`):

- **outside the partition** a command that asks for encryption is refused, reads of Android's partitions too;
- **the partition's data** goes through slot 14 with the right data unit number (the block's number in the partition), and only once the key has been proven. Never written in
  the clear; read so only at the start, to see whether anything is there. A closed partition is not even read;
- **its last four blocks** are the encryption's own, and the block device ends before them: the witness (a known text, encrypted), one block never used, and the record of the key, twice.

A partition is **opened** when the GSA takes the key of its record, the witness comes out right through the key, and does not come out right without it. It is **made** only where there is no record and
its first and last 64 KB are zeros. Making it does not write zeros over anything: whoever creates the partition does that. A key is never made where a record is, not even a damaged one.

Anything else leaves it **closed for the whole run**: the GSA silent or refusing, the slot in use, the self-test not done, two partitions named, a wrong argument, a damaged record. The
volume then does not mount, and `kern.hakios.ufs_encrypt` says why. **There is no way from there to clear text**: a partition that has a record also stays closed when `ufs_native_encrypt=4` is missing.

`kern.hakios.ufs_encrypt_refused` counts the commands refused for their encryption; the first eight are in the log.

## What the mailbox client can say

Three commands of the many the GSA takes, checked on the finished message just before it is sent (`gsa_message_error()`), so no caller gets round it:

| Command | Does | Limits here |
|---|---|---|
| 70 | makes a long-term key, returned wrapped | no data in |
| 71 | wraps a long-term key for this boot | at most 4096 bytes in |
| 73 | puts a wrapped key into a slot, or empties it (length 0) | **slot 14 only** |

- Not on the list, so never sent: 72 (derives a secret from a key and hands it out), 74 (puts back every slot, Android's too), 75 (changes how the engine finds its key), firmware loading, debug
  unlocking, and also the harmless ones (echo, version). That is why step 2 makes a key.
- No clear key passes in either direction, and no command that would give one exists in the client. Lengths are logged, keys never.
- Slot 14 (`HAKIOS_LGA_GSA_SLOT`): Google's driver uses 0 to 14 and never 15; one slot must stay empty for the engine's self-test, and 15 is the likely one. 14 is the last of those Google's driver uses.
- When the GSA refuses a new key it keeps the old one; the client then empties the slot, so an old key is never used for a new one.
- Nothing is sent if the block's version or size is not the expected one, if a message in it is still unread, or if the SMMU before the GSA is on or stops everything: this kernel
  does not set up that SMMU. If the GSA does not answer within 3 seconds, nothing more is sent until the next boot, and the buffer is never used for anything else.

## The keys

```
the GSA's own key (never leaves it) ── wraps ── the long-term key, stored on the flash
        command 71, at each boot    ── wraps ── the same key for this boot, in memory only
        command 73                  ── slot 14 ── the flash host encrypts with it
```

**Where the long-term key is stored:** in the iOS partition's last two blocks, the same record twice, in the clear, with a CRC-32. Not in a file on the volume, which could not be read without
it, and not in any partition of Android's, which the write guard refuses. One damaged copy is survived (it is not mended). Erasing both makes the volume unreadable for good; so does losing both.
It is wrapped, so reading it off the flash gives no key. The partition's size is in it: **a partition made larger or smaller does not open any more**.

**What makes it unusable:**

| Event | Effect | How sure |
|---|---|---|
| Another phone, or this one with another main board | unusable: Android's documentation has long-term keys wrapped by "a unique, persistent key built into the hardware" | documented as a requirement; not tried |
| Restart | the long-term key stays good; the one for the boot does not, and is made again with 71 | documented |
| Android's factory reset | nothing found says that the GSA changes its key. The header is in our partition, which a reset of `userdata` does not touch | **unknown** |
| Locking or unlocking the bootloader | makes Android wipe `userdata`. Whether the GSA's wrapping depends on the lock state is not said | **unknown** |
| An Android update, with a new boot loader or GSA firmware | must keep working for Android's own keys; Android has a layer of its own around them that it can renew, so that proves little for ours | **unknown** |

Until a phone has shown the last three, data on an encrypted iOS volume is to be treated as lost after any of them: **a backup, or nothing that matters on it.**

**Android's keys are not touched.** Its long-term keys are files on its own partitions, wrapped again by KeyMint; its keys for a boot are gone when the phone restarts into iOS. No slot but 14
is ever read, written or emptied, and 74 is not sent. If slot 14's word says that it is in use when iOS starts, it is left alone, the partition stays closed, and the log says so. At the end of a run
the word is cleared, so nothing goes through the slot any more; the key itself stays in the engine until the slot is given another one or the phone loses power (asking the GSA then is not safe).

**The passcode cannot be part of this key.** 70, 71 and 73 take a buffer, lengths and a slot: there is no input to mix a passcode into (Android puts its own layer, tied to the passcode and
the boot state, around the long-term key). And the volume is needed before anyone can type a passcode, with the key store's bag on it. So this key is like class D: it protects against the flash being read
outside the phone, **not against someone who can start this phone**. Protection by the passcode has to come from the [key store](keystore.md): keys for each class or file, above the volume.

## If the GSA does not answer

The other way needs nothing of Google's: AES-XTS on the CPU, a layer over the block device, with the key from the key store. It costs processor time for every
read and write, and the key is in the kernel's memory. It is not written. Not to be tried: raw keys in the host's own key registers.

## Sources

Read for the facts, no code taken: GrapheneOS/kernel_pixel, branch `17-qpr2-muzel` (GPL-2.0), the files that `hakios.gsa_msg.h` and [pixel10-bringup.md](pixel10-bringup.md#inline-encryption) name; Linux,
`Documentation/block/inline-encryption.rst`; Android, [Hardware-wrapped keys](https://source.android.com/docs/security/features/encryption/hw-wrapped-keys).
