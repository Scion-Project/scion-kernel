# Scion Android IPSW Builder

This is the native Android application module for the Pixel 10-local IPSW workflow.

## Implemented milestone: local IPSW intake and preflight

- Native Android activity with the Storage Access Framework document picker.
- Persistable URI permission where the selected provider supports it.
- Bounded 1 MiB streaming import into the app-private workspace.
- Resume of an interrupted import when the same document URI and exact size are selected again.
- Free-space check that reserves the current 8 GiB extraction/build working allowance.
- SHA-256 calculation during the copy, including resumed data.
- ZIP64 central-directory inspection and bounded property-list parsing.
- Strict allow-list for iOS 16.5 build 20F66, iPhone10,3 / iPhone10,6 and the exact payload members used by the current recipe.
- Streaming extraction of the three recipe DMGs and DeviceTree into a private payload directory, with ZIP64 central-directory size checks, per-member and aggregate limits, CRC verification, fsync plus atomic rename, and an 8 GiB free-space reserve.
- Synthetic JVM tests for XML and binary plists, the supported profile, unknown version/build/product, unexpected archive size and missing member.
- Synthetic payload extraction tests for the allow-list, path traversal exclusion, missing members and insufficient free space.
- An Android NDK/JNI LZBITMAP expander using bounded 64 KiB output blocks, validated resource-fork offsets, output-size caps, fsync and atomic replacement. A host C smoke test exercises the decompressor's framing, output limit and malformed-header rejection, and a compressed donor-style fixture runs in CI.
- A read-only UDIF (.dmg) reader (DmgReader.kt, ported from tools/apfs/dmg.py) with the koly trailer, the XML blkx tables and random access inside a partition. Chunks decode as zero, raw, zlib and ADC; LZFSE goes through the vendored Apple decoder (BSD-3, decode only) over JNI; every other chunk type fails closed. Bounded JVM tests cover every chunk type, holes, partial and cross-boundary reads, truncated images, corrupt chunks and missing decoders, and a host C test exercises the vendored LZFSE decoder itself.

The IPSW is never uploaded. The app declares no network permission. It does not modify Android boot slots or raw partitions. The current APFS images are static/read-only; this app milestone does not add APFS write support.

## Remaining image-builder work

The donor images can now be read on the device: DmgReader.kt opens the UDIF container of
each recipe DMG, and ApfsReader.kt walks an APFS volume and extracts a chosen part of its
tree through the kernel's own APFS reading code (cpp/apfs, the same sources the kernel and
tools/apfs/apfs-tool.c run, verified against tools/apfs/apfs.py by tools/apfs/run-tests.sh).
LZBITMAP and decmpfs-compressed files come out decompressed through apfs_read_file.

Not yet implemented: the selection logic of sysimage/select-system.py and mkvarskel.py
(which parts of the tree go into system.apfs and root.apfs), the APFS image writer
(tools/apfs/mkapfs.py), APFS verification and the final image export. The census and
extraction commands are bound over JNI but not yet exercised on a real image; their
first on-device run must be against synthetic input, per the safety rules.
## Build

With JDK 17, Android SDK platform 35 and Gradle 8.9, run:

    gradle testDebugUnitTest assembleDebug

The debug APK is written to app/build/outputs/apk/debug/app-debug.apk.

## Native LZBITMAP engine

The app includes an Android NDK/JNI port of the repository's existing libzbitmap decoder. It handles the 7z-style decmpfs header and resource-fork offset table, processes at most one 64 KiB output block at a time, bounds each compressed input block, checks the exact declared output length, and writes to a private temporary file before replacement. The host C fixture validates an uncompressed chunk, output-size preflight, malformed input and output bounds. Android CI successfully builds the NDK library for arm64-v8a and x86_64 and packages both shared libraries into the debug APK. A compressed-block fixture and integration with APFS tree extraction are still required.
