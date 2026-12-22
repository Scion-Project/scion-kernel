# Upstream sync, 22 December 2026: UniXNU

What [UniXNU](https://github.com/UniXNU/UniXNU) has done since our last import from it, what Scion took, what it left and
why. The last import was at `edd7aff` (10 November 2026); this one is at `6281515` (22 December 2026), 503 commits later.
"The S9" is the Galaxy S9 (STARLTE, Exynos 9810); "the Pixel 10" is FRANKEL (Tensor G5).

Nothing here has run on a phone yet. The Pixel 10's kernel was started in QEMU on a CPU without FEAT_CCIDX (Cortex-A76) and on one
with it (Cortex-A710), and the values it holds were read from the machine's memory:

| Kernel and CPU | L1 data | L2 | Page colours |
|---|---|---|---|
| before, with FEAT_CCIDX | 256 bytes | 512 bytes | 0 |
| after, with FEAT_CCIDX | 64 KB | 512 KB | 4 |
| after, without | 64 KB | 512 KB | 4 |

## Taken

| UniXNU | What | Where | Switched on |
|---|---|---|---|
| PR 403, `macos-swapin-io-priority.patch` | a page fault on a swapped-out segment reads it at I/O tier 0, so a throttled thread does not sleep over the page it waits for | [xnu#195](https://github.com/Scion-Project/xnu/pull/195) | with `rd=ufsroot0`; `vm-swapin-io=0` turns it off |
| `arm64-ccidx-cache-info.patch` | the cache sizes read in the 64-bit format of CPUs that have FEAT_CCIDX. The set/way loop in `caches_asm.s` is corrected the same way, which is our own change | xnu#195 | always, chosen by the CPU's ID register; no change on the S9 |
| `shutdown-initproc-fault-and-proc-rele-guard.patch`, one half | no `proc_rele(NULL)` at shutdown when launchd is already gone | xnu#195 | always |
| NativeMetal `89b22a0` | atomic compare-exchange (relaxed order), `[[amplification_id]]` and `[[amplification_count]]` in the AIR front end | [#998](https://github.com/Scion-Project/scion-kernel/pull/998) | always |
| NativeMetal `80ef94b` | function names longer than 255 bytes in `-[MTLLibrary functionNames]` | #998 | always |

## XNU patches read and left

| UniXNU | Why |
|---|---|
| PR 398, 16K dyld and code-signing revalidation | it undoes `ml_timebase_user_fixup` and `cs_text_fixup` before a page is hashed again. Our fork has neither, so no signed page is rewritten in place there |
| PR 409, `__NATIVE_RODATA` in `arm_vm_init`, and the matching XnuPrelink change | only XnuPrelink makes that segment; Scion links one kernel Mach-O |
| `commpage-crypto-from-isar0` | ours is settled when the kernel is built |
| `arm-save-panic-info-null-guard`, `pe-nested-panic-null-info` | they guard against a board with no panic region; ours give one |
| `pmap-remove-batch`, `user-ssbs-default` | speed changes: they need a before and after on a phone |
| `necp-signing-id-without-appid` | changes what a network policy matches |
| `arm64e-workloop-active-eventsource`, the launchd-exit half of the shutdown patch, `iokit-platform-serial-string`, `darwin26-launch-constraint-kpi` | no fault of ours was found that they fix |
| `hotpath-cache-idle`, `ui-critical-tg-ageout`, `memorystatus-idle-warn`, `aff2-mpidr-and-16cpus`, `bcm2837-16k-option` | judged by name only; not opened |

## Components

| Component | From | To | Decision |
|---|---|---|---|
| NativeMetal | read at `cd6ba94` and `d5da411` before | `7b8620c` | taken in part (above). `24d1597` and `7b8620c` are in its Adreno front end; we have our own compile queue. Not needed: widening half-float division (`c9c823b`), because Adreno flushes tiny half floats to zero and our Mali compiler only does so when a shader asks, which ours never do; `powr` (`0f69533`), which we have. Still open: comparing a device buffer with null (`89b22a0`; it needs to know what an unbound buffer looks like on Mali) and the SIMD-group matrix and async-copy functions (`0f69533`) |
| AirNir | `b356371` | `69ae6f3` | nothing to take: only its README changed. It is not in our tree; `tools/mesa/air/` does that job |
| ArmCpu | `1604083` | `13a27d4` | not in our tree: the fork has its own CPU, GIC and PSCI code. Cleaning to memory before `CPU_SUSPEND` we already do. One gap found: a panic or stackshot does not wake cores that are powered down (its `57f73b9`), and `sweet_c2.c` has the same gap. Core power-down (`sweetc2=`) is off by default, so this is left until it is tried on a phone |
| SoftwareAES | `4a45326` | `f0a7489` | left. Only the iOS 16.5 kernel has a port of it; the iOS 27 kernel has no IOAESAccelerator. The new commits are the Darwin 26 interface, device-key selectors (Scion takes no device-key code) and more cipher modes |
| XnuPrelink | `8f4f386` | `c9082c9` | not used here (see PR 409) |
| AppleKeyStoreState | `6ff4f11` | `f08daaa` | not covered by this page: handled on its own |
| Adreno740, AdrenoMetal, QcomBaseband, QcomGeniSpi, QcomSdx70Baseband, ArmSmmu4K | | | Qualcomm only; not read |
| RamBlock, GopFramebuffer, DarwinBoot, ArmDTPlatform | | | not in our tree, and Scion has its own in each place; not read this time |
| NativeIOA2Audio (new, github.com/breezeczz/NativeIOA2Audio) | none | `b96ef3d` | a generic IOAudio2 driver with a board back end. Not read, licence not checked; may be worth a look for sound on iOS 27 |

## What a phone has to show

- **S9, iOS 27**: `sysctl vm.swapin_iotier_grants` rises in use, and swipes are no slower than with `vm-swapin-io=0`.
- **Pixel 10**: `sysctl hw.l1dcachesize hw.l2cachesize`. Before this change a CPU with FEAT_CCIDX reports a few hundred bytes for each;
  after it, the real sizes. That the Tensor G5's cores have FEAT_CCIDX is assumed here and not measured. (The kernel's own line
  about its caches is printed before its console is on, so it is in no log.)
- **Metal**: an app that uses compare-exchange, and a Core Image filter chain with long kernel names.
