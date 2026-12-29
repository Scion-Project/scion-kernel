# Legal review of HakiOS

Date: 2026-10-26. Author: an AI assistant reading the repository and public sources. **This is not
legal advice and not a lawyer's opinion.** It is a risk map with evidence, meant to tell you what to
fix first and what to ask a real lawyer. Every claim about the repository was checked against the
files named; every claim about law or cases is linked to the source it came from. Where I could not
verify something, it says so.

## Verdict

"Is it legal?" has no single answer, because the project is three different things:

| Layer | Verdict | Why |
|---|---|---|
| The open code (kernel patch under APSL 2.0, our loader/tools/userland under MIT) | **Fine, with homework done well.** | `COMPLIANCE.md` is a solid checklist: source published, Apple's notices kept, XNU-derived code not relabelled MIT. |
| **Running Darwin on non-Apple hardware** | **Grey, and a breach of Apple's licence for whoever does it.** | The licence grants use "on a single Apple-branded Device" and forbids copying/decrypting/modifying/deriving ([Darwin userland 16 licence](https://www.apple.com/legal/sla/docs/iOS16_iPadOS16.pdf), §2(a), §2(d)). Not distributing Darwin is the right mitigation and you do it. Courts split on the rest (below). |
| **Four things in the repo that contradict its own legal statements** | **Fix before anything else.** | Vendor blobs tracked in git, Darwin screenshots still in history, App Store/FairPlay experiments plus an iPhone identity, "Darwin" emphasised in the brand. Details below. |

The single most useful sentence: **never sell anything that contains Apple's code, and never gate access to it.**

## 1. Apple: what the cases actually say

- **[Apple v. Psystar](https://jolt.law.harvard.edu/digest/apple-inc-v-psystar-corp) (9th Cir., 2011):**
  Apple won. Psystar sold computers running Mac OS X, which its licence limits to Apple hardware; the
  court affirmed infringement and rejected "copyright misuse", so a licence restriction to Apple
  hardware was enforceable. Psystar was a commercial hardware seller, and the district court also
  found a DMCA violation (I could not confirm what the appeal said about the DMCA part).
- **[Apple v. Corellium](https://9to5mac.com/2023/05/08/us-court-corellium-apple-ios/) (11th Cir., May
  2023, unpublished):** Corellium won on fair use for its Darwin virtualisation, reasoning that it
  advanced security research and that Darwin is largely functional. Three limits matter to you: the
  opinion is unpublished and fact-specific; the court **sent back Apple's claims about icons and
  wallpapers** unresolved; and the parties [settled in December 2023](https://www.theregister.com/2023/12/18/apple_corellium_case_settles/)
  on confidential terms. Corellium was a research tool, not a consumer port.
- **What follows for HakiOS:** you sit between the two. You do not sell Darwin or hardware (good, unlike
  Psystar), but you are a hardware port that lets people run Darwin on a phone, not a research
  virtualiser, and Corellium's facts are about research. Do not rely on Corellium as a safe harbour.
- **Jurisdiction decides a lot.** Apple's licence is governed by California law (§12), but the
  maintainers and users live elsewhere. In the EU, rules on lawful acquirers and interoperability
  differ from US copyright law; in Ukraine I have not checked. This is the first question for a lawyer.

### What the build does that touches Apple's code (the exposure that is yours, not the user's)

- `sysimage/unpack.sh` unpacks parts of an IPSW the user supplies (nothing is downloaded) and `userland/build.sh`
  assembles a modified root image: it selects parts of Darwin, replaces launchd with `stage0`, injects
  our dylibs into SpringBoard and other Apple processes (`userland/src/inject*.c`), and
  `xnuloader/mkidentity.py` copies the iPhone's device-tree identity so the system "believes it is
  the iPhone its files were built for". Licence §2(d) forbids to "modify, or create derivative works".
  That is the clause someone would point at. It is a licence/contract problem for the person
  running it first, and a "you are inducing it" argument against the project second.
- The kernel replaces Apple's code-signing policy with a stub (`libkern/amfi/miniamfi.c`,
  `bsd/kern/kern_minimac.c`; the patch says "nothing is signed here ... AMFI is a stub"). That is
  *implementing nothing* rather than *breaking* a protection, which likely sits on the safer side of
  the DMCA's anti-circumvention rule, but it is untested. Make the sentence "without decrypting or
  circumventing anything" in the README precise ("the IPSW is downloaded unmodified; no encryption is
  broken") instead of absolute.

## 2. Four places where the repo contradicts its own legal text — fix first

### P0-a. Vendor binaries are in git (and the docs say they are not)

`README.md` and `LEGAL.md` say the phone's firmware is "never" in the repository. But the tree tracks:
`devices/redwood/uefi/files/Binaries/redwood/**` (Qualcomm/Xiaomi UEFI drivers extracted from
`xbl.img`, e.g. `DisplayDxe.efi`, `DALSYSDxe.efi`, `XBLCore.te`), the **built image
`devices/redwood/prebuilt/SILICIUM_UEFI.fd` (2 MB, contains those drivers)**, and
`drivers/input/touch/hakios.focaltech_fw.h` (713 KB, a touch-controller firmware turned into a header).
`COMPLIANCE.md` itself marks all of this "to verify, not cleared". The upstream [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)
licenses its *code* BSD-2-Clause (GPL for some dirs) and states **no terms** for the vendor-binaries
folder, so "Project Silicium does it too" is not a licence.

Note: deleting `Binaries/` is not enough, because `SILICIUM_UEFI.fd` carries the same drivers.

**Fix:** move all three to the pull-from-device model the rest of the firmware already uses (the
`pull-firmware-root.sh` and UEFIReader flow), build `SILICIUM_UEFI.fd` locally, and drop the tracked
copies. Then fix the sentences in README/LEGAL so they are true.

### P0-b. Darwin screenshots are still in the history

Commit `3849ceb` (2026-10-25) removed `docs/homescreen.jpg`, `lockscreen`, `settings`, `messages`,
`maps`, `wallet`, `appstore-*`, and more, but they remain retrievable from history and from any clone
or fork made before. They show Apple's UI, icons and wallpapers, which is exactly what Apple's
remanded claims in *Corellium* were about.

**Fix:** purge them with `git filter-repo` and force-push (coordinate with the team: every clone and
fork must re-sync), then ask GitHub support to drop cached views of the old commits. Decide this
consciously: the alternative is to accept the risk and say so.

### P0-c. App Store / FairPlay experiments and the iPhone identity vs "not an iPhone to Apple's services"

`README.md:37` and `LEGAL.md:37` promise nothing "that would make the phone pass as an iPhone to
Apple's services". Yet: the loader presents the device as an iPhone (`identity.h`), and
`userland/src/inject_store.c` (opt-in `STOREFRONT=1`) injects into `appstored`, makes it answer with
the storefront `143469-2,8`, and notes that it fetched Apple's bag from `bag.itunes.apple.com` and
`init.itunes.apple.com` "by hand". `inject_fairplay.c` studies Apple's **FairPlay** daemon. Darwin itself,
believing it is an iPhone X, also contacts Apple's servers on its own.

**Status (27 October 2026).** The App Store and FairPlay experiments were removed from the tree earlier. The Apple data in the
distributed loader is now gone too: `prebuilt/loader.efi` is built with the placeholder identity (`xnuloader/mkidentity.sh
--placeholder`, no Apple device-tree data in it; checked by searching the binary for the iPhone model and board names), and
`tools/update-prebuilt.sh` builds it that way in a temporary copy so that it cannot come back. The loader that starts Darwin is built
by the user (`make loader`), on their own machine, with the identity taken from **their** copy of the IPSW. **Still open:** the
loader's own source writes two fixed device-tree values (`serial-number` "RDW00POCOX5P", `model-number` "MQAC2", in
`xnuloader/loader.c`; the second is an Apple model code), and older commits of `prebuilt/loader.efi` in the git history still
contain the earlier identity data (a history rewrite would be needed to remove them).

Whether any of that is unlawful depends on law I have not verified (terms of service, computer-misuse
statutes, DRM rules), but it plainly contradicts the stated promise, and touching FairPlay and the
store is what draws attention. **Fix:** keep these experiments out of the public repository (a private
branch), make outbound traffic to Apple's service hosts blocked by default in the image with a documented
switch, and rewrite the sentence to say what is true.

### P1. The name and the logo emphasise "Darwin"

The project is "HakiOS" in the repo, "HackiOS" on the site, and the brand rules write "HACK in
white, Darwin in red". "Darwin" is Apple's mark; descriptive use ("works with Darwin") is fine, but a product name
that embeds and highlights it is where confusion claims start, and `hackios.org` repeats it. This is a
branding decision, not a legal emergency: at least stop highlighting "Darwin" in the logo, and use one
spelling everywhere. A rename is the clean fix if you expect to grow.

## 3. Copyright hygiene in your own code (low effort, high value)

- **Contributions:** `CONTRIBUTING.md` says contributions come under the same terms. Add a DCO
  sign-off requirement (`Signed-off-by:`) so each contributor states they have the right to submit.
- **APSL files:** the kernel files of the fork (`Scion-Project/xnu`) and the `drivers/` are under APSL 2.0 (a conservative, correct choice). Keep the
  per-file headers; APSL has termination and patent provisions, so every maintainer should read it once.
- **The prebuilt XNU build:** `prebuilt/hakios-kernel` is a binary of APSL code, so APSL 2.3 needs
  corresponding source to be available. It is, in this repo plus Apple's tag; keep `apply.sh` pinned.

## 4. What I could not check

The legal system you live in; Apple's current enforcement posture; whether the vendors would object to the
UEFI binaries; what the website `hackios.org` says. A lawyer with IP experience should review §2 before the
team acts on this.

## 5. Decisions I need from you (ranked)

1. Remove the vendor blobs and the built UEFI image from the tree (P0-a)? I can prepare the change.
2. Purge the Darwin screenshots from history (P0-b)? This rewrites history; it needs the whole team.
3. Move the App Store / FairPlay experiments off the public repository (P0-c)?
4. Keep the "HackiOS" name, or rename before it grows (P1)?
5. Hire a lawyer for one hour on §1 (jurisdiction).
