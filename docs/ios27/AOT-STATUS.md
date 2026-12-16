# iOS 27 on the Galaxy S9: how close the cores run natively (9 December 2026)

The goal is that the S9's cores run iOS 27's code without the kernel's help: every instruction one of the cores lacks is rewritten when
the root is built, so that the kernel's trap emulation (`osfmk/arm64/sweet_a64e.c` in the xnu fork) is a safety net nothing reaches.
This page says where that stands, from the phones' own counters, and what each remaining piece is. The rewrites themselves are on
[EIGHT-CORES.md](EIGHT-CORES.md) (LSE), [AOT-REWRITE.md](AOT-REWRITE.md) (every other class, the grown mappings), [CORECRYPTO.md](CORECRYPTO.md)
and [TEXT-DATA.md](TEXT-DATA.md) (what must not be rewritten).

## What still traps (the counters)

The STARLTE kernel prints, every ten seconds while `STARLTE TOP` runs, `STARLTE A64E: N emulated` (pointer authentication and the other
arm64e forms, on any core), `STARLTE LSE (M3): cas .. casp .. ldop ..` (LSE atomics emulated on the Mongoose M3s), `STARLTE M3 RESIDUAL`
(every class an M3 still ran; printed only when not zero), `N threads pinned to A55` (a thread that ran FP16, DotProd or RDM on an M3) and
the hottest trapping PCs (`STARLTE LSE hot: PC:COUNT@PID`, `STARLTE A64E hot:`). `bsd/dev/starlte_smp.c` prints them.

Two long sessions with the root and kernel the phones run now (the 24B156 root built with every step of `cache-pipeline.sh`; kernel M4,
built 28 November from fork commit 03ac856), from the console logs on the build Mac:

| | phone 1, 29 Nov 20:09 to 30 Nov 09:25 (13.3 h) | phone 2, 29 Nov 19:59 to 30 Nov 09:25 (13.4 h) |
|---|---|---|
| `STARLTE A64E` emulated | 0 | 0 |
| LSE emulated on the M3s (cas / casp / ldop) | 430 / 3,909 / 696,622 | 1,172 / 3,947 / 1,411,774 |
| per second, average | 15 | 30 |
| worst ten seconds | 32 k | 53 k |
| `M3 RESIDUAL` classes seen | ldop, cas, casp, swp only | ldop, cas, casp, swp only |
| threads pinned to an A55 | 0 | 0 |

Where those LSE traps come from (`hot-sites.py` of PR 450 over those two logs and six phone-1 boots of 28 November: 3.24 million
traps in the hot lists, 97 % matched to a file and a site):

| file | traps | share | note |
|---|---|---|---|
| `/usr/sbin/bluetoothd` | 1,319,013 | 40.7 % | 4 sites, a loop of `LDADD`s |
| `/usr/libexec/fseventsd` | 1,136,623 | 35.1 % | |
| `VirtualAudio.plugin` (HAL plug-in, in `audiomxd`) | 628,856 | 19.4 % | one site 519 k |
| libBNNS in the shared cache (in `audiomxd`) | 99,476 | 3.1 % | a leaf the data guard kept (PR 451) |
| `/usr/libexec/locationd` | 44,978 | 1.4 % | |
| `adid`, `mDNSResponder`, `ContextService`, `safetyalertsd`, `dyld` | 12,000 | 0.4 % | |

In time: at 15-30 traps a second and a few microseconds each, the emulation costs well under 1 % of one core at idle; the worst
ten seconds (53 k) about 2-3 % of one core. It is the last few percent, and it is all LSE.

## Step 1: the A64E hot sites at 0x1d919xxxx

Found and fixed on 18 November: the addresses were slid (slide `0x54a4000` in that boot; unslid `0x1d3cfbc5c`, the same site as
`0x1da0a3c5c` with slide `0x63a8000`) and every one of them was in `/usr/lib/system/libcorecrypto.dylib`, which `a64e-rewrite.py` skipped on
purpose: corecrypto's FIPS self-test MACs its own `__text`. PR 384 rewrites it and recomputes the seal (`fips-seal.py`); `a64e-rewrite.py
census` now fails a build that leaves an image untranslated. Since then `STARLTE A64E` reads 0 (845 k per ten seconds before, on 18 Nov).

The same kind of miss, found now: the cache's data guard (rule C of `textdata-guard.py`) kept nine small leaf functions untranslated
because they sit between alignment zeros, and one of them (libBNNS) is the 3 % above. Rule E of `textdata-guard.py` (PR 451, waiting for a
boot on an S9) takes such leaves back out of the skip map; the next cache build rewrites them. On 24B156 rule E takes exactly those nine LSE words and 50 FP16 words (small libBNNS
vector leaves, `FADD V0.8H, ...; RET`) out of the map, and no table word.

## Step 2: thunk space for the images whose padding is too small

Done in the cache pipeline since 9 November (step 6, `rewrite-grow.py`): the stubs go into the address gap after each small text
subcache, by growing that subcache's single mapping and extending its code signature over the new pages (`fix-cs.py`; the first two
attempts, a second mapping and a grown mapping with the old signature, did not load). On the cache the phone runs, a census of all 932
million instructions finds 27 LSE words left: the nine leaves above, 5 words whose operand is `x30` in cold code (AGXMetalA13, which never
runs on the S9, JavaScriptCore, WebCore), and 13 data words that must stay (SHA-256 constants, `libsystem_m` and `AudioCodecs` tables, and
the unloaded `libcorecrypto_noasm`/`_trace` variants).

## Step 3: the Mach-O files outside the cache

`tools/ios27/lse/macho-lse.py` and root step `96-macho-lse.sh` (PR 450, waiting for a boot on an S9): the same thunks and bodies, in
the zero padding of each file's own `__TEXT`, nothing added to the file, the signature treated as root step 10 already treats it. On a
clone of phone 1's root: 12,896 of 63,363 sites rewritten, and every site the logs above blame on a file outside the cache among them.
The other 50 k are in files without the room; nearly all do not run on the S9 or are cold.

What is left there needs a decision (below): a file whose padding is too small could get a segment of its own.

## Step 4: FP16, DotProd and RDM

| | FP16 | DotProd | RDM |
|---|---|---|---|
| in the stock cache (24A446 census, AOT-REWRITE.md) | 48 k | 1.0 k | 184 |
| left in the cache the phone runs (after step 6) | 54 | 0 | 1 |
| outside the cache (all files) | 358 | 6 | 33 |
| traps in the 26.7 hours above | 0 | 0 | 0 |

Outside the cache, 100 of the FP16 words and all of the DotProd and RDM ones are in the package manager's OpenSSL (`/jb/usr/lib/libcrypto.3.dylib`),
which picks those routines only when the CPU says it has the feature; the rest are in Freeform, a poster extension, video plug-ins and 10
words of `locationd`.

**Policy: pin, do not rewrite (for now).** A thread that executes one of these on an M3 traps once and is bound to an A55
(`starlte/0342`-`0344`), where the instruction runs natively; with `sweetm3unpin=N` the binding is dropped again after N ms. With zero such
traps observed in 26.7 hours of use, rewriting the remaining 450 words would change nothing measurable, and each form needs a new
body proven against the instruction (as the 77,640 FP16 sites of the cache were). The kernel's pin stays as the safety net. Revisit when
a use session shows `threads pinned to A55` above zero: the line names the count, and the `M3 RESIDUAL` line names the class.

## Pointer authentication on cores without it

The policy is unchanged: pointers are never signed on this kernel, so the PAC forms become their plain forms (`RETAA` -> `RET`, `BLRAA` ->
`BLR`, `BRAA` -> `BR`, `AUT*`/`PAC*`/`XPAC*` register forms -> no change to the register, `LDRAA` -> `LDR`), both in the rewrite and in the
kernel's emulation. An authentication cannot fail, so there is no failure case to keep.

## Semantics of the LSE rewrite, including the failure cases

Proved on an Apple M1 with `tools/ios27/lse/test/run.sh` (the cache's form) and `test/run-macho.sh` (a binary rewritten the way a daemon is):
1,520 single-instruction cases, six random register/flag/memory states each, plus 8-thread stress of `LDADDAL`, `CASAL`, `CASPAL`, an `SWPAL`
lock and `LDSMAXAL`, with the same registers, NZCV, SP and memory as the native instruction except the cases whose `Rs` is `Rn` (their
compare value is the ASLR'd address itself). Failed compare-and-swap: the loaded value goes to `Rs`, nothing is stored, no release
(acquire kept for `CASA`/`CASAL`), exactly as LSE; a failed `CASP` stores the loaded pair back so the returned pair is one atomic snapshot.
Atomicity under threads and signals: the site is a single `B` written when the root is built (no half-rewritten window exists at run
time); the thunk and body keep every register but the destinations, save scratch registers below the red zone, and a signal taken
inside them finds a normal stack. Two differences that remain: a fault inside the body (an atomic on a bad address) reports the body's PC,
not the site's, in a crash log; and an exclusive loop on Normal-NC memory could spin where LSE would complete (no such use is known).

## How close to zero emulation

With PR 384 (merged) the A64E counter is at zero. With PR 450 (root step 96) and PR 451 (rule E) on the phone's root, every LSE site the logs show as hot
is rewritten: the `STARLTE LSE (M3)` line should drop from 15-30 a second to the few-per-minute range of cold code (the 50 k sites without
room, run rarely). The remaining emulation is then the cold tail, JIT code (JavaScriptCore generates LSE at run time; the kernel's
emulation covers it), and the 5 `x30` words. What can make it exactly zero: a segment for the files without room (owner decision) and
JIT-time rewriting, which is out of scope.

## Decisions for the owner

1. Files outside the cache whose `__TEXT` padding is too small (`locationd`'s cold half, `VirtualAudio`'s, MapsOfflineService, pipelined,
   ...): give them a segment of their own? That means appending a `__SCION_TEXT` segment and re-signing the file's code directory over
   the new pages (keeping its entitlements and flags), the Mach-O counterpart of what `fix-cs.py` does for the cache. It is still the
   root build's own trust path (the kernel runs with `cs_enforcement_disable=1`), but it changes each file's code directory hash, which
   step 10 does not. Worth it only if a use session shows their cold sites hot.
2. FP16/DotProd/RDM: pinning, as above, unless a session shows pins.
