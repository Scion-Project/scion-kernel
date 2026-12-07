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

## Android implementation sequence

1. Native Kotlin UI and Storage Access Framework picker; show the detected iOS build and compatibility before starting.
2. A resumable, bounded workspace manager. Check free space before copying or extracting; never load a multi-gigabyte member into RAM. Keep the original IPSW read-only.
3. Port the archive-member extraction path to Android and package the required decompressor (7z/LZBITMAP) as audited arm64 native components. Do not invoke a host shell script that assumes Linux utilities or a compiler.
4. Reuse the existing selection and metadata logic (select-system.py, mkvarskel.py) and the APFS image writer (tools/apfs/mkapfs.py) through a bundled, version-pinned runtime or a verified native port. Do not maintain a second, divergent APFS format implementation.
5. Assemble system.apfs and root.apfs using the same recipe and profile as userland/build.sh; include the file-volume extent manifest only when the corresponding kernel path is enabled.
6. Verify each output with apfsck and the kernel's APFS reader/census, then calculate SHA-256 and export through Android's document picker.
7. Build a signed/debug APK in CI and test it on the Pixel 10 with a synthetic IPSW first, then a user-provided supported IPSW. No IPSW or extracted Apple payload may enter CI artifacts.

## Safety and failure rules

- The IPSW is read-only. Never patch, re-sign, or rewrite its contents.
- Never download firmware on the user's behalf; the user supplies the IPSW.
- Never upload the IPSW, extracted root filesystem, cryptexes, or generated Apple system image.
- Fail closed on unknown build, device family, missing/duplicate members, corrupt archive, insufficient storage, or failed APFS verification.
- Write only into the app's selected workspace and export location. Do not alter Android boot slots, partitions, or userdata outside the separately audited Scion file-volume design.
- Keep extraction streaming and memory-bounded; the Pixel must not need the entire root filesystem resident in RAM.
