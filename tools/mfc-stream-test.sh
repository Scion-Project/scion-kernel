#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Exynos video codec block's stream reader and firmware rules (drivers/media/mfc/hakios.mfc_stream.h and
# hakios.mfc_fw.h: what the iOS 27 fork's bsd/dev/starlte_mfc.c, mfc=, decides before it touches the hardware) on this
# machine, with no phone and no firmware file:
#   1. tools/mfc_stream_test.c and its parts in tools/mfc-stream/ built against them under the address and undefined-behaviour sanitizers, and run:
#      recorded parameter sets (tools/mfc-stream/recorded.h), ones written bit by bit, hostile bytes, a session's memory,
#      the verdict, the firmware file's checks, the version register, the memory window;
#   2. the firmware file read out of ext4 images made here with mke2fs (made-up contents, laid out like the phone's VENDOR
#      partition) through the read-only reader the kernel uses (drivers/modem/hakios.ext4ro.h): found and identical,
#      absent, too long, too short, blank, and a partition that is no ext4;
#   3. the same again with each header broken on purpose, one rule at a time: every broken one has to fail.
# usage: tools/mfc-stream-test.sh           (--table: also print each recorded stream's session memory and verdict)
set -e
cd "$(dirname "$0")/.."
PATH=$PATH:/sbin:/usr/sbin
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=drivers/media/mfc

have_ext4=1
if ! command -v mke2fs >/dev/null 2>&1; then
	if [ -n "$CI" ]; then
		echo "mfc-stream-test: no mke2fs here, and this is CI: failing rather than skipping the ext4 part"
		exit 1
	fi
	echo "mfc-stream-test: no mke2fs (e2fsprogs) here: the ext4 part is skipped"
	have_ext4=0
fi

# the images of part 2: $tmp/img/<name>.img, and the firmware-like file the first two carry
if [ "$have_ext4" = 1 ]; then
	mkdir -p "$tmp/img" "$tmp/tree"
	head -c 682192 /dev/urandom > "$tmp/fw.bin"
	image() { # name, mke2fs arguments...; the tree is $tmp/tree
		name=$1
		shift
		mke2fs -q "$@" -d "$tmp/tree" "$tmp/img/$name.img" 16M >/dev/null 2>&1
	}
	tree() { # the firmware file's source ("" for none)
		rm -rf "$tmp/tree"
		mkdir -p "$tmp/tree/firmware" "$tmp/tree/lib" "$tmp/tree/etc"
		for n in 1 2 3 4 5 6 7 8 9; do head -c 3000 /dev/urandom > "$tmp/tree/firmware/other$n.bin"; done
		echo "ro.made.up=1" > "$tmp/tree/build.prop"
		[ -z "$1" ] || cp "$1" "$tmp/tree/firmware/mfc_fw.bin"
	}
	tree "$tmp/fw.bin"
	image android -t ext4 -b 4096 -O 64bit,extent,flex_bg,metadata_csum,dir_index
	image ext2 -t ext2 -b 1024
	tree ""
	image absent -t ext4 -b 4096
	head -c 1048577 /dev/urandom > "$tmp/long.bin"
	tree "$tmp/long.bin"
	image long -t ext4 -b 4096
	head -c 1048576 /dev/urandom > "$tmp/full.bin"
	tree "$tmp/full.bin"
	image full -t ext4 -b 4096
	head -c 1000 /dev/urandom > "$tmp/short.bin"
	tree "$tmp/short.bin"
	image short -t ext4 -b 4096
	head -c 700000 /dev/zero > "$tmp/blank.bin"
	tree "$tmp/blank.bin"
	image blank -t ext4 -b 4096
	head -c 1048576 /dev/urandom > "$tmp/img/noise.img"
	head -c 1500 /dev/urandom > "$tmp/img/stub.img"
fi

# everything, against the headers of directory $1: status 0 when all of it holds
run_all() {
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I drivers/modem -I tools \
	    tools/mfc_stream_test.c tools/mfc-stream/made.c tools/mfc-stream/memory.c tools/mfc-stream/firmware.c tools/mfc-stream/nal.c \
	    -o "$tmp/mfc_stream_test" || return 1
	"$tmp/mfc_stream_test" $2 || return 1
	[ "$have_ext4" = 1 ] || return 0
	"$tmp/mfc_stream_test" "$tmp/img/android.img" "$tmp/fw.bin" || return 1
	"$tmp/mfc_stream_test" "$tmp/img/ext2.img" "$tmp/fw.bin" || return 1
	"$tmp/mfc_stream_test" "$tmp/img/full.img" "$tmp/full.bin" || return 1          # exactly the block's 1 MB: taken
	"$tmp/mfc_stream_test" "$tmp/img/absent.img" --errno 2 || return 1             # ENOENT
	"$tmp/mfc_stream_test" "$tmp/img/long.img" --errno 28 || return 1              # ENOSPC: a byte over 1 MB
	"$tmp/mfc_stream_test" "$tmp/img/short.img" --fault short || return 1
	"$tmp/mfc_stream_test" "$tmp/img/blank.img" --fault blank || return 1
	"$tmp/mfc_stream_test" "$tmp/img/noise.img" --errno 22 || return 1             # EINVAL: no ext4
	"$tmp/mfc_stream_test" "$tmp/img/stub.img" --errno 5 || return 1               # EIO: the partition ends before a superblock
}

run_all "$src" "$1"

# 3. broken on purpose
caught=0
mutant() { # name, header, sed expression
	mkdir -p "$tmp/m"
	cp "$src/hakios.mfc_stream.h" "$src/hakios.mfc_fw.h" "$src/hakios.mfc_nal.h" "$src/hakios.mfc_selftest.h" "$src/hakios.exynos_mfc_test.h" \
	    "$src/hakios.mfc_hevc_test.h" "$tmp/m/"
	sed "$3" "$src/$2" > "$tmp/m/$2"
	if cmp -s "$src/$2" "$tmp/m/$2"; then
		echo "mfc-stream-test: the broken variant '$1' changed nothing in $2: its sed expression is stale"
		exit 1
	fi
	if run_all "$tmp/m" >"$tmp/m.log" 2>&1; then
		echo "mfc-stream-test: NOT CAUGHT: $1"
		exit 1
	fi
	caught=$((caught + 1))
}
S=hakios.mfc_stream.h
F=hakios.mfc_fw.h
N=hakios.mfc_nal.h
T=hakios.mfc_selftest.h
mutant "emulation prevention bytes left in" $S 's/b->zeros >= 2 && b->p\[b->at\] == 3/b->zeros >= 9 \&\& b->p[b->at] == 3/'
mutant "a read one byte past the unit" $S 's/if (b->at >= b->bytes) {/if (b->at > b->bytes) {/'
mutant "8x8 scaling lists stepped over as 4x4" $S 's/i < 6 ? 16 : 64/16/'
mutant "the level table's 3.1 row" $S 's/{ 31, 18000 }/{ 31, 20480 }/'
mutant "the VUI's timing a bit short" $S 's/mfc_skip(b, 65);/mfc_skip(b, 64);/'
mutant "the HRD's lengths forgotten" $S 's/mfc_skip(b, 20);  /mfc_skip(b, 0);   /'
mutant "the stated frame count ignored" $S 's/	if (stated) {/	if (stated \&\& 0) {/'
mutant "a field stream's crop counted in frame rows" $S 's/unit_y = (chroma == 1 ? 2 : 1) \* (2 - frame_only);/unit_y = (chroma == 1 ? 2 : 1);/'
mutant "a crop that leaves nothing taken" $S 's/(uint64_t)(crop_t + crop_b) \* unit_y >= height/0/'
mutant "HEVC's reserved bits of the sub-layers" $S 's/mfc_skip(b, 2 \* (8 - max_sub_layers_minus1));/mfc_skip(b, 2 * max_sub_layers_minus1);/'
mutant "HEVC's held pictures one short" $S 's/dpb = mfc_ue_most(&b, 15) + 1;/dpb = mfc_ue_most(\&b, 15);/'
mutant "HEVC sizes that are not whole blocks" $S 's/ || ((width | height) & 7) != 0) {/) {/'
mutant "H.264's luma rows not to 32" $S 's/codec == MFC_STREAM_H264 ? MFC_ROUND_UP(rows, 32) : rows/rows/'
mutant "10-bit chroma taken" $S 's/if (s->depth_luma != 8 || s->depth_chroma != 8) {/if (s->depth_luma != 8) {/'
mutant "4:2:2 taken" $S 's/if (s->chroma != 1) {/if (s->chroma == 0) {/'
mutant "a session a byte too large taken" $S 's/if (mfc_session_bytes(s, cpb, scratch) > room) {/if (mfc_session_bytes(s, cpb, scratch) > room + 1) {/'
mutant "zero copy: a crop at the top taken" $S 's/if (s->crop_left != 0 || s->crop_top != 0) {/if (s->crop_left != 0) {/'
mutant "zero copy: fields taken" $S 's/	if (s->interlaced) {/	if (s->interlaced \&\& 0) {/'
mutant "zero copy: a session a byte too large taken" $S 's/if (mfc_session_window_bytes(s, mfc_stream_buffer_bytes(s), scratch) > room) {/if (mfc_session_window_bytes(s, mfc_stream_buffer_bytes(s), scratch) > room + 1) {/'
mutant "zero copy: the frames counted against the window after all" $S 's/	return MFC_ROUND_UP(MFC_SESSION_CONTEXT, 4096) + MFC_ROUND_UP(cpb, 4096) +$/	return mfc_session_frame_ram(s) + MFC_ROUND_UP(MFC_SESSION_CONTEXT, 4096) + MFC_ROUND_UP(cpb, 4096) +/'
mutant "zero copy: no limit on the frames' memory" $S 's/if (mfc_session_frame_ram(s) > MFC_FRAMES_RAM_MAX) {/if (0) {/'
mutant "zero copy: the stream buffer without its pad" $S 's| \* 3 / 2 + MFC_STREAM_PAD;| * 3 / 2;|'
mutant "zero copy: the client's spare frames forgotten" $S 's/return (mfc_session_frames(s) + MFC_CLIENT_SPARE) \* /return mfc_session_frames(s) * /'
mutant "a firmware file past the block's 1 MB" $F 's/if (size > MFC_FW_ROOM) {/if (size > MFC_FW_ROOM + 4096) {/'
mutant "a blank tail taken" $F 's/ || mfc_fw_run_of_one(data + size - 4096, 4096)//'
mutant "month 13" $F 's/v.month <= 12/v.month <= 19/'
mutant "a version that is not decimal" $F 's/(byte & 0xf) > 9 || //'
mutant "a window past 4 GB" $F 's/ || bytes > 0x100000000ull - base//'
mutant "the context on top of the image" $F 's/out->context = (uint32_t)(base + MFC_FW_ROOM);/out->context = (uint32_t)base;/'
mutant "the CRC's polynomial" $F 's/0xedb88320u/0xedb88321u/'
mutant "only a silent start stopped (stage 1 as it was)" $F 's/	return end != MFC_START_RUNS;/	return end == MFC_START_SILENT;/'
mutant "a firmware with no date left running" $F 's/	return date ? MFC_START_RUNS : MFC_START_NO_DATE;/	(void)date; return MFC_START_RUNS;/'
mutant "a wrong SYS_INIT answer left running" $F 's/	if (!init_answer) {/	if (!init_answer \&\& !first_answer) {/'
if [ "$have_ext4" = 1 ]; then
	mutant "the firmware looked for at the partition's root" $F 's|"/firmware/mfc_fw.bin"  |"/mfc_fw.bin"           |'
	mutant "a too-long file's error swallowed" $F 's/if ((e = ext4ro_read_file(&fs, MFC_FW_PATH, dst, MFC_FW_ROOM, size)) != 0) {/if ((e = ext4ro_read_file(\&fs, MFC_FW_PATH, dst, MFC_FW_ROOM, size)) != 0 \&\& e != ENOSPC) {/'
fi
mutant "H.264: a plain slice a sync frame" $N 's/return type == 5 ? MFC_AU_PICTURE | MFC_AU_SYNC : type >= 1/return type == 1 ? MFC_AU_PICTURE | MFC_AU_SYNC : type >= 1/'
mutant "HEVC: the type read without the shift" $N 's/type = (first >> 1) & 0x3f;/type = first \& 0x3f;/'
mutant "HEVC: a CRA picture not a sync frame" $N 's/if (type >= 16) {/if (type >= 16 \&\& type != 21) {/'
mutant "HEVC: an IDR picture said to have RASL pictures" $N 's/if (type == 19 || type == 20) {/if (type == 99) {/'
mutant "HEVC: RADL pictures withheld as RASL" $N 's/if (type == 8 || type == 9) {/if (type >= 6 \&\& type <= 9) {/'
mutant "the gate: RASL pictures of a session's first CRA decoded" $N 's/(au & MFC_AU_OPEN) && (g->fresh || g->unsound)/(au \& MFC_AU_OPEN) \&\& g->unsound/'
mutant "the gate: a fault forgotten at the next CRA" $N 's/(au & MFC_AU_OPEN) && (g->fresh || g->unsound)/(au \& MFC_AU_OPEN) \&\& g->fresh/'
mutant "the gate: RASL pictures withheld for ever" $N 's/	if (!(au & MFC_AU_LEADING)) {/	if (0) {/'
mutant "the gate: every CRA's RASL pictures withheld" $N 's/		g->unsound = false;$/		g->unsound = true;/'
mutant "times: a seek back not seen" $N 's/(!known || us <= g->latest_us || us - g->latest_us > MFC_AU_JOIN_US)/(!known || us - g->latest_us > MFC_AU_JOIN_US)/'
mutant "times: a seek ahead not seen" $N 's/(!known || us <= g->latest_us || us - g->latest_us > MFC_AU_JOIN_US)/(!known || us <= g->latest_us)/'
mutant "times: a sync frame with no time goes on" $N 's/(!known || us <= g->latest_us || us - g->latest_us > MFC_AU_JOIN_US)/(us <= g->latest_us || us - g->latest_us > MFC_AU_JOIN_US)/'
mutant "times: the limit a microsecond short" $N 's/us - g->latest_us > MFC_AU_JOIN_US/us - g->latest_us >= MFC_AU_JOIN_US/'
mutant "times: the latest time not kept" $N 's/	if (known \&\& (!g->timed || us > g->latest_us)) {/	if (known \&\& !g->timed) {/'
mutant "the HEVC self-test's units a byte off" $T 's/{ 0, 1895, 2375,/{ 0, 1894, 2375,/'
mutant "the HEVC self-test's header taken to the first SEI or slice of H.264's numbering" $T 's/codec == 1 ? type < 32 || type > 34 : type != 7 \&\& type != 8/type != 7 \&\& type != 8/'
mutant "the H.264 self-test's units moved" $T 's/{ 0, 2629, 3245,/{ 0, 2629, 3145,/'
echo "mfc-stream-test: all of it holds, and each of the $caught variants broken on purpose was caught"
