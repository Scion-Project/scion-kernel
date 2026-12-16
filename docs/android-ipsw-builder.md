# Android IPSW Builder

## Product contract

Scion's builder is intended to run locally on the Pixel 10. The user selects an IPSW through Android's Storage Access Framework; the app validates it, extracts the required userland components, builds the APFS images, verifies them, and exports the results. The IPSW and extracted Apple files stay on the user's device and are never uploaded to CI or committed.

The builder is an image-preparation tool, not the XNU compiler or bootloader. The kernel, loader and Android boot-image packaging remain separate build outputs.

## Current supported input

The existing image recipe is not generic. sysimage/unpack.sh is hard-coded for iOS 16.5 build 20F66, product types iPhone10,3 / iPhone10,6, and the d22ap device tree. Until a second profile is implemented and tested, the Android app must reject other IPSWs with a clear compatibility message. Selecting a file does not mean every IPSW is supported.

sysimage/ipsw-inspect.py is the metadata-only preflight shared with host CI. It checks the ZIP64 archive size, the build/version metadata, supported product types, and the exact payload members used by the current recipe. It does not extract or modify the archive.

## Expected outputs

The current userland/build.sh recipe creates two distinct APFS containers:

- system.apfs: the selected iOS 16.5 system/userland files and cryptex content.
- root.apfs: Scion's small RAM-root environment, init and boot-time configuration.

They are not interchangeable and neither is the Android boot.img. A complete boot package also needs the separately built XNU kernel, loader and payload.

## Android implementation status

The native Kotlin application now has its first source implementation milestone in
android-builder/:

- Native Android activity with the Storage Access Framework IPSW picker.
- Persistable URI permission where the selected provider supports it.
- Bounded 1 MiB streaming import into the app-private workspace.
- Resume of an interrupted import when the same document URI and exact size are selected again.
- Free-space check that reserves the current 8 GiB extraction/build working allowance.
- SHA-256 calculation during the copy, including resumed data.
- ZIP64 central-directory inspection and bounded parsing of the two property lists.
- Strict allow-list for iOS 16.5 build 20F66, iPhone10,3 / iPhone10,6 and the exact payload members used by the current recipe.
- Synthetic JVM tests and a dedicated workflow that builds a debug APK artifact.

This milestone is source-complete but is NOT yet CI-validated or device-tested. It is
only the intake/preflight stage; it does not yet extract the root filesystem/cryptexes,
decompress LZBITMAP, create APFS images, verify them, or export them. The app has no
network permission and does not upload the IPSW.

## Remaining Android implementation sequence

1. Run the Gradle/JVM tests and build the debug APK in CI; fix any compile or test failures.
2. Donor reading is done: DmgReader.kt opens the UDIF container of the recipe DMGs, and
   ApfsReader.kt (cpp/apfs: the kernel's own APFS reader, committed from the pinned fork,
   user-approved 2026-12-08) walks a volume and extracts a chosen part of its tree, with
   LZBITMAP and decmpfs files coming out decompressed. Its census and extraction still
   need their first on-device validation with synthetic input.
3. Port the selection logic (select-system.py, mkvarskel.py) that decides which census
   paths go into system.apfs and root.apfs, on top of ApfsReader.
4. Port the APFS image writer (tools/apfs/mkapfs.py) or its verified equivalent; assemble
   system.apfs and root.apfs with the same recipe as userland/build.sh, including the
   file-volume extent manifest when the matching kernel path is enabled.
5. Verify each output with the kernel's APFS reader/census, calculate SHA-256, and export
   through Android's document picker.
6. Install the APK on the Pixel 10 and test first with synthetic input, then with a
   user-provided supported IPSW. No IPSW or extracted Apple payload may enter CI artifacts.
## Safety and failure rules

- The IPSW is read-only. Never patch, re-sign, or rewrite its contents.
- Never download firmware on the user's behalf; the user supplies the IPSW.
- Never upload the IPSW, extracted root filesystem, cryptexes, or generated Apple system image.
- Fail closed on unknown build, device family, missing/duplicate members, corrupt archive, insufficient storage, or failed APFS verification.
- Write only into the app's selected workspace and export location. Do not alter Android boot slots, partitions, or userdata outside the separately audited Scion file-volume design.
- Keep extraction streaming and memory-bounded; the Pixel must not need the entire root filesystem resident in RAM.


Current APFS outputs are static/read-only volumes. The kernel APFS VFS has no create/unlink transaction path; writable runtime state remains in the bounded var_store mechanism until a complete APFS write implementation exists.
