# iOS 27 on all eight cores of the Galaxy S9: the LSE rewrite and the soft A55 pins

Written 8 November 2026. The kernel side (the M3 bring-up and the trap emulation) is the Starbite port's and is in every iOS 27 kernel
this repository builds; what this page adds is Scion's: a root-side rewrite that takes the LSE atomics out of the trap path, and an
optional change to how a thread is pinned to a Cortex-A55. The rewrite was run on a phone's root; the soft pins were built and not booted.

## What the M3 lacks

The Exynos 9810 has four Cortex-A55 (ARMv8.2) and four Mongoose M3 (MIDR `0x531f0020`, ARMv8.0). Against the A55 the M3 lacks LSE, LRCPC,
the RDM (`SQRDMLAH`), DotProd and FP16 arithmetic extensions, DPB and PAN. iOS 27's shared cache (arm64e, 901 million instructions
counted by `tools/ios27/lse/lse-rewrite.py census`) has about 928 thousand LSE sites (`LDADD` 868 k, `CAS` 47 k, `SWP` 8 k, `CASP` 2.7 k, the
rest 2.7 k), 163 thousand `LDAPR` (already `LDAR` after `tools/ios27/a64e/a64e-rewrite.py`), about 42 thousand FP16, a thousand DotProd and 185
RDM; no `DC CVAP`.

`starlte/0304` powers the M3s on (PSCI `CPU_ON` `0x100+n`), `0342`-`0344` emulate for EL0 the LSE and LDAPR instructions they lack, and bind
a thread that runs any other instruction an M3 lacks (FP16, DotProd, RDM) to an A55 (`tid % 4`) and retry it. The iOS 27 device tree
already lists `cpu4`-`cpu7`, so `cpus=8` (the default of `tools/ios27/cmdline/starlte-8core.txt`) is the only switch. The emulation is correct
and costs a trap per atomic: on the phone, under load, about 9 million `CAS` and a million `LD<op>` traps in ten seconds, some 25 thousand a
second at idle (`startop=1` prints them).

## The rewrite: `tools/ios27/lse/lse-rewrite.py`

An ahead-of-time rewrite of the shared cache, so most atomics never trap. A site (an LSE instruction in a pure-instruction section) becomes a
`B` to a 16-byte thunk in the zero padding after its image's `__TEXT` (9.86 MB in all; the hot images are placed first so the crowded first
subcache keeps room):

    STR x30, [sp, #-144]!     BL body     LDR x30, [sp], #144     B site+4

`body` is shared by every site with the same encoding (6835 for this cache). It reads `TPIDR_EL0`, where XNU keeps the CPU number in bits 0-11:
on CPUs 0-3 (the A55s) it executes the original LSE instruction; on CPUs 4-7 (the M3s) an `LDXR`/`STXR` loop with the original's ordering
(acquire: `LDAXR`; release: `STLXR`; both: both plus `DMB ISH`; a `CASP` whose compare fails stores the pair back, so the pair it returns is
an atomic snapshot). A thread migrated between the test and the instruction traps once into the kernel's emulation. Every register but the
instruction's destinations, and NZCV, is preserved; scratch registers are saved below the 128-byte red zone.

Coverage on the iOS 27.0.1 cache after `a64e-rewrite.py` (libcorecrypto is skipped: its FIPS self-check hashes its own code): 390,229 sites in
every image but 16 cold ones (WebCore, WebKit, JavaScriptCore, WebKitLegacy, Recon3D, AppleCV3D, usd, VisualMappingKit, VectorKit, SLOM, Espresso,
VisualLogger, AMSKitInternal, ANECompiler, GeoServices, AGXMetalA13: 538 k sites that keep trapping when they run, because their padding is too
small). All of libsystem_*, libdispatch, libobjc, libc++, CoreFoundation, Foundation, the Swift runtime, QuartzCore, UIKitCore, CoreGraphics, the
SpringBoard and BackBoard family, dyld and Network are covered. The 112 daemon executables (10.6 k sites) are not: they are outside the cache and
would need re-signing; they trap. (Since then: the sixteen cold images are rewritten too, into grown text mappings, by `cache-pipeline.sh` step 6
([AOT-REWRITE.md](AOT-REWRITE.md)), and the files outside the cache by root step 96, below.)

    PY=<python3 with numpy> tools/ios27/lse/apply-lse-root.sh /Volumes/<root>          rewrite, then verify (writes a log)
    PY=... tools/ios27/lse/restore-lse-root.sh /Volumes/<root> LOG                      put every original word back

Run it on a root that has already been through `a64e-rewrite.py` (the arm64e translation, a step of the root build), attached so
that the cache is writable. Running it twice is harmless. `lse-rewrite.py verify` re-decodes every site, thunk and body against the log.

**What was verified.** On an Apple M1 (it has both LSE and LL/SC, so a program runs natively and rewritten): `tools/ios27/lse/test/run.sh` runs 1520
single-instruction cases (every operation, B/H/W/X, the four orderings, scratch-register clashes, `Rs`/`Rt` = ZR, `Rn` = SP, `Rs` = `Rt`) six
times each with random registers, flags and memory, and the rewritten binary printed the same registers, NZCV, SP and memory as the original
(the cases whose `Rs` is `Rn` differ only in ASLR'd pointer bits); then eight threads stress `LDADDAL` (16 M), `CASAL` (16 M), `CASPAL` (a 128-bit
counter, 4 M), an `SWPA` spin lock (4 M) and `LDSMAXAL`, exact in both (with the dual body, A55-style native and M3-style LL/SC run on the same
words at once). On the cache: `verify` found 390,229 sites ok and none bad, and `restore` brought the instruction counts back to the census.
On the S9 (8 November, `cpus=8`, a root rewritten this way): the `STARLTE LSE (M3)` line fell from about 9-23 M `CAS` and 1-6 M `LD<op>` per ten
seconds to 0-19 k and 0.2-75 k; the hot trap sites that remained were one daemon's own executable and a single cold cache site; no crash with
a PC in the thunk padding (the crashes seen were the ones of the 4-core runs). **Not verified:** the Exynos memory ordering of LL/SC loops on the
M3 beyond that boot, loops on Normal-NC memory (an LL/SC loop on such a page could spin where LSE took an abort), and the frame rate under load.
If a process sits at 100 % in `STARLTE TOP`, boot `cpus=4` on the same root: the rewrite then runs on the A55s only, which separates a wrong
rewrite from a wrong M3.

## Outside the cache: `tools/ios27/lse/macho-lse.py`, root step 96

On 29 November two phones ran 13 hours each with the 24B156 root (cache fully rewritten: 27 LSE words left in 932 million instructions)
and the M4 kernel: `STARLTE A64E` read 0 the whole time, and the M3s still emulated 0.7 and 1.4 million LSE atomics (`STARLTE LSE (M3)`,
peaks of 53 k per ten seconds). `tools/ios27/lse/hot-sites.py ROOT LOG...` finds where they come from: 97 % from files outside the cache
(`bluetoothd` 41 %, `fseventsd` 35 %, Apple's `VirtualAudio` HAL plug-in in `audiomxd` 19 %, `locationd` 1.4 %, then `adid`,
`mDNSResponder`, `ContextService`, `safetyalertsd`, `dyld`), 3 % from one libBNNS leaf in the cache (TEXT-DATA.md, rule E).
[AOT-STATUS.md](AOT-STATUS.md) has the table.

`macho-lse.py` gives the files outside the cache the same rewrite: every LSE site becomes `B thunk`, with the thunk and the shared
dual body of `lse-rewrite.py` (so the M1 proofs above hold for it word for word; `test/run-macho.sh` repeats them on a binary rewritten
the way a daemon is). The space is the zero padding inside each file's own `__TEXT` segment: after the last `__TEXT` section, and between
the load commands (+256 bytes kept free) and the first section. Nothing is added to the file: no segment, load command or signature blob,
the size stays. The rewritten pages no longer match the signature's page hashes, exactly like the PAC rewrite of step 10, which edits the
same files and boots with the command line that allows it (`cs_enforcement_disable=1 cs_integrity_skip=1`); this adds nothing to that.
Data in `__text` is left alone (`LC_DATA_IN_CODE`, rule C without an oracle, with rule E). A file whose padding is too small gets as many
sites as fit, the ones in `--hot` (hot-sites.py's output) first.

    PY=<python3 with numpy> tools/ios27/lse/macho-lse.py census /Volumes/<root>                  sites, bytes needed and free, per file
    tools/ios27/lse/hot-sites.py /Volumes/<root> con-*.log --out hot.txt                           where the phone traps (private: vendor offsets)
    sudo tools/ios27/fullroot/apply-step.sh ROOT.img tools/ios27/fullroot/steps.d/96-macho-lse.sh PY=... MACHO_LSE_HOT=hot.txt   (on by default; ENABLE_MACHO_LSE=0 off)
    ... steps.d/96-macho-lse.sh ... undo                                                           every logged site back (thunks stay unused)

On a clone of phone 1's root of 9 December: 63,363 sites in 292 files; 12,896 rewritten (all of `bluetoothd`, `fseventsd`, `mDNSResponder`,
`ContextService`, `safetyalertsd`; 290 files touched), 50,466 without room, most in files that do not run on the S9 (`CommCenter` 26 k, out of
the root's jobs; the cryptex's `libglInterpose` 9.6 k; MapsOfflineService, pipelined) and the cold part of `locationd` and `VirtualAudio`; every one
of the 3.14 million traps the logs attribute to a file outside the cache was at a rewritten site. `verify` 12,896 ok, a second run
rewrites nothing, `restore` 12,896 ok. On by default in `build-full-root.sh` once the phone test passed. What is left: the files whose padding is too small need a segment of
their own (an owner decision, AOT-STATUS.md).

## Soft A55 pins: `sweetm3unpin=N` (`starlte/0425`)

A thread that runs FP16, DotProd or RDM on an M3 is bound to an A55 for the rest of its life. With `sweetm3unpin=N` (milliseconds, default 0 =
off = permanent pins, as before) the binding is dropped at the thread's first synchronous exception from EL0 (a system call, a fault, a trap) at
least N ms later, so it can use the big cores again; if it meets such an instruction on an M3 once more it is pinned again, one trap later. The
bookkeeping is a 256-slot table in `scion/xnu-12377-starlte:osfmk/arm64/sweet_a64e.c` (entries carry the thread id, so a recycled `thread_t` is never unbound; pins
that do not fit stay permanent); `0425` is the two hooks in Apple's `sleh.c`; the `STARLTE LSE` line ends `(M all, R released)`. Built and not
booted. Use it only if the line shows pins piling up (`N threads pinned to A55`): 100 is the value it was prepared with.

## Not done

- XNU's asymmetric scheduling (`__AMP__`) is compiled only for Apple SoCs: the STARLTE kernel schedules the eight cores symmetrically, and the
  device tree still says one cluster type. An A55 pin is a hard bind to one A55.
- The sites of the files outside the cache that do not fit in their `__TEXT` padding (50 k, nearly all in files that do not run or in
  cold code; above).
- Eight cores with the CPU governor (`cpufreq_gov=1`, patch `0421`): not stacked yet.
