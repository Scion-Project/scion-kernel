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
- Synthetic JVM tests for XML and binary plists, the supported profile, unknown version/build/product, unexpected archive size and missing member.

The IPSW is never uploaded. The app declares no network permission. It does not modify Android boot slots or raw partitions. The current APFS images are static/read-only; this app milestone does not add APFS write support.

## Remaining image-builder work

This APK is not yet a complete image builder. It does not yet extract the root filesystem/cryptexes, decompress LZBITMAP, create system.apfs or root.apfs, run APFS verification, or export generated images. The UI states this explicitly. Those stages must be ported and tested separately.

## Build

With JDK 17, Android SDK platform 35 and Gradle 8.9, run:

    gradle testDebugUnitTest assembleDebug

The debug APK is written to app/build/outputs/apk/debug/app-debug.apk.
