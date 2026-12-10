#!/bin/sh
# panvk-alloc-fail-test.sh: a refused PanVK allocation must leave a command buffer in error, never a NULL store
# (mesa26-panvk-alloc-fail.patch: backboardd's SIGSEGV at libvulkan_panfrost+0x3225c, S9, 9-10 Dec 2026).
#   Host only, no Mesa needed: the patch is in mk-panvk27.sh's PATCHES after everything that edits the files it edits, and it
#   guards the five places. MESA_SRC=<a Mesa 26.2.6 tree> additionally applies PATCHES in order (patch -F0) and scans the
#   patched JM/command sources: every pool allocation whose CPU pointer is written must be checked within a few lines;
#   the only unchecked ones allowed are those that keep the GPU address alone (listed below).
set -eu
H=$(cd "$(dirname "$0")" && pwd); MI=$H/../mesa-ios; PF=$MI/mesa26-panvk-alloc-fail.patch
fail=0
ok() { echo "ok   $1"; }; bad() { echo "FAIL $1"; fail=1; }
P=$(sed -n '/^PATCHES="/,/"$/p' "$H/mk-panvk27.sh" | sed 's/^PATCHES="//; s/"$//' | tr -s ' \t\n' ' ')
case " $P " in *" mesa26-panvk-cache-id mesa26-panvk-alloc-fail "*) ok "mesa26-panvk-alloc-fail is in PATCHES, after mesa26-panvk-cache-id";;
	*) bad "mesa26-panvk-alloc-fail is not in PATCHES right after mesa26-panvk-cache-id";; esac
# it must come after every patch that edits a file it edits (its context is theirs)
last=0; i=0
for p in $P; do i=$((i + 1)); [ "$p" = mesa26-panvk-alloc-fail ] && me=$i && continue
	for f in $(grep '^+++ ' "$PF" | sed 's|^+++ b/||; s|[[:space:]].*||'); do
		grep -q "^+++ .*$f" "$MI/$p.patch" && [ $i -gt $last ] && last=$i; done; done
[ "${me:-0}" -gt "$last" ] && ok "it comes after every patch that edits its files" || bad "a patch after it edits the same files"
n=$(grep -c '^+.*Scion (mesa26-panvk-alloc-fail' "$PF"); [ "$n" -ge 6 ] && ok "$n guarded places" || bad "expected at least 6 guards, found $n"
grep -q '^+   if (!indirect_index_alloc.cpu)' "$PF" && ok "vkCmdDrawIndexed checks its indirect record (the crash)" || bad "CmdDrawIndexed unchecked"
[ "$(grep -c '^+   if (vk_command_buffer_get_record_result(&cmdbuf->vk) != VK_SUCCESS)' "$PF")" = 2 ] &&
	ok "both draw paths stop recording into a command buffer in error" || bad "the draw paths do not check the command buffer's state"
grep -v '^---' "$PF" | grep -q '^-' && bad "the patch removes lines (it should only add checks)" || ok "the patch only adds lines"
if [ -n "${MESA_SRC:-}" ]; then
	T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
	cp -R "$MESA_SRC" $T/mesa
	for p in $P; do patch -s -p1 -F0 -d $T/mesa < "$MI/$p.patch" >/dev/null || { bad "$p does not apply (patch -F0)"; break; }; done
	[ $fail = 0 ] && ok "PATCHES apply to $MESA_SRC in order, no fuzz"
	V=$T/mesa/src/panfrost/vulkan
	# allocations kept as GPU addresses only (.gpu on the call): the command buffer is in error, nothing on the CPU is written
	allow="jm/panvk_vX_cmd_buffer.c:tls jm/panvk_vX_cmd_buffer.c:fbd jm/panvk_vX_cmd_draw.c:minmax"
	scan() { found=""
		for f in $(cd "$V" && ls jm/*.c panvk_vX_*.c 2>/dev/null); do
			for ln in $(grep -n 'panvk_cmd_alloc_\|panvk_cmd_upload\|pan_pool_alloc' "$V/$f" | cut -d: -f1); do
				ctx=$(sed -n "$ln,$((ln + 7))p" "$V/$f" | tr '\n' ' ')
				echo "$ctx" | grep -qE 'if \(!|\.gpu\)|return VK_ERROR|\.cpu\)|== 0\)' && continue
				case "$ctx" in *"tls, size, 4096).gpu"*) k=tls;; *"fbd_size * batch->fb.layer_count"*) k=fbd;;
					*"libpan_draw_helper_index_min_max_result), 8)"*) k=minmax;;
					*"indirect_index_alloc"*) k=indexed-indirect;; *) k="line$ln";; esac
				found="$found $f:$k"; done; done; }
	scan
	for x in $found; do case " $allow " in *" $x "*) ;; *) bad "unchecked allocation whose CPU pointer may be written: $x";; esac; done
	[ $fail = 0 ] && ok "no unchecked CPU use of a pool allocation in PanVK's JM command recording"
	# the scan must see the crash without the patch
	patch -s -p1 -R -F0 -d $T/mesa < "$PF" >/dev/null || bad "the patch does not reverse"; scan
	case " $found " in *" jm/panvk_vX_cmd_draw.c:indexed-indirect "*) ok "without the patch the scan finds vkCmdDrawIndexed's unchecked store ($(echo $found | wc -w) unchecked)";;
		*) bad "the scan does not find the unpatched crash site";; esac
fi
[ $fail = 0 ] && echo "panvk-alloc-fail-test: all passed" || { echo "panvk-alloc-fail-test: FAILED"; exit 1; }
