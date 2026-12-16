# SPDX-License-Identifier: MIT-0
# shellcheck shell=sh
# tools/lib/sh/rawimg.sh : sourced, never run. Attach and detach of a raw root image (ROOT.img) on the build Mac, as the
# one-off root edits (tools/ios27/speed/edit-*.sh) each spelled them.
#   rawimg_mount IMG MNT   attach IMG read-write at MNT: owners off, not shown in the Finder, as a raw disk image. On failure:
#                          "attach failed" on standard error and exit 1 (from the calling script).
#   rawimg_unmount MNT     sync, then detach MNT; when a plain detach fails, a forced one (whose failure is the status).
rawimg_mount() {
	hdiutil attach -owners off -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint "$2" "$1" >/dev/null || { echo "attach failed" >&2; exit 1; }
}
rawimg_unmount() { sync; hdiutil detach "$1" >/dev/null 2>&1 || hdiutil detach -force "$1"; }
