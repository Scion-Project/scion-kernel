# The kernel's APFS reading code, for the Android builder

These files are the kernel's own APFS reader, committed unchanged from the pinned fork
`Scion-Project/xnu` branch `scion/xnu-8796` at `745c2ea772bd141635b2f97fcaf26b14f425b140`
(base `xnu-8796.121.2`), exactly what `tools/apfs/build-tool.sh` compiles for the host
tool and what the kernel itself runs. Apple File System code is Apple's, under
APSL 2.0 (see `LICENSE.APSL` at the repository root); libdeflate is Eric Biggers's
(MIT, `libdeflate/COPYING`); libzbitmap is Corellium's port of eafer/libzbitmap
(GPL-2.0+ OR MIT, taken under MIT, see the head of `apfs_zbitmap.c`).

Only additions live outside the kernel files:

- `shim/` stands in for the arch headers libdeflate would want, as `tools/apfs/host-shim`
  does on the build machine, so the same portable decoder runs.
- `apfs_jni.c` (next to this directory) binds the reader to JNI with a pread device,
  bounded allocation and explicit output caps.

Nothing here writes to an image: the reader is read-only by construction, and the
device's write pointer stays NULL.
