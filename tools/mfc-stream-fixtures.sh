#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Makes tools/mfc-stream/recorded.h, the recorded parameter sets tools/mfc_stream_test.c reads: for each stream below,
# ffmpeg encodes two frames of its own synthetic test pattern (testsrc2: no one's footage) with x264 or x265, the stream's
# parameter-set NAL units (H.264 SPS and PPS; HEVC VPS, SPS and PPS) are kept in Annex B form, and what ffmpeg's own readers
# say of the stream (ffprobe for the picture shown, the trace_headers bitstream filter for the parameter set's fields: not
# this repository's parser) is written beside them as the values the test expects.
# Run by hand when a stream is added; the header it wrote is committed, so the test needs no ffmpeg.
# usage: tools/mfc-stream-fixtures.sh    (needs ffmpeg with libx264 and libx265, ffprobe, python3)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
E_=(-hide_banner -loglevel error -y)
enc() { # name codec size extra-ffmpeg-arguments...
	local name=$1 codec=$2 size=$3
	shift 3
	local fmt=h264
	[ "$codec" = libx265 ] && fmt=hevc
	ffmpeg "${E_[@]}" -f lavfi -i "testsrc2=s=$size:r=30" -frames:v 2 -an -c:v "$codec" "$@" -f "$fmt" "$tmp/$name.$fmt"
}
Q=(-x265-params log-level=error)
enc h264_1080_high      libx264 1920x1080 -profile:v high -bf 3 -pix_fmt yuv420p
enc h264_482_odd        libx264 854x482 -profile:v main -pix_fmt yuv420p
enc h264_2160_high      libx264 3840x2160 -profile:v high -pix_fmt yuv420p
enc h264_1080_fields    libx264 1920x1080 -flags +ildct+ilme -x264-params tff=1 -pix_fmt yuv420p
enc h264_720_high10     libx264 1280x720 -profile:v high10 -pix_fmt yuv420p10le
enc h264_480_422        libx264 640x480 -profile:v high422 -pix_fmt yuv422p
enc h264_240_444        libx264 320x240 -profile:v high444 -pix_fmt yuv444p
enc h264_360_matrix     libx264 640x360 -profile:v high -x264-params cqm=jvt -pix_fmt yuv420p
enc h264_144_baseline   libx264 176x144 -profile:v baseline -pix_fmt yuv420p
enc h264_720_refs       libx264 1280x720 -profile:v high -refs 9 -pix_fmt yuv420p
enc hevc_1080_main      libx265 1920x1080 -pix_fmt yuv420p "${Q[@]}"
enc hevc_1080_main10    libx265 1920x1080 -pix_fmt yuv420p10le "${Q[@]}"
enc hevc_2160_main      libx265 3840x2160 -pix_fmt yuv420p "${Q[@]}"
enc hevc_482_odd        libx265 854x482 -pix_fmt yuv420p "${Q[@]}"
enc hevc_480_422        libx265 640x480 -pix_fmt yuv422p10le "${Q[@]}"
enc hevc_240_444        libx265 320x240 -pix_fmt yuv444p "${Q[@]}"
enc hevc_720_layers     libx265 1280x720 -pix_fmt yuv420p -x265-params log-level=error:temporal-layers=3:bframes=4:b-pyramid=1
mkdir -p tools/mfc-stream
python3 -I - "$tmp" tools/mfc-stream/recorded.h <<'P'
import json, os, re, subprocess, sys
tmp, out = sys.argv[1], sys.argv[2]

def nals(data):
    """Annex B: the NAL units, without start codes and trailing zero bytes."""
    at, found = 0, []
    while True:
        i = data.find(b'\0\0\1', at)
        if i < 0:
            break
        j = data.find(b'\0\0\1', i + 3)
        end = len(data) if j < 0 else j
        found.append(data[i + 3:end].rstrip(b'\0'))
        at = end
    return found

lines = ['/* SPDX-License-Identifier: MIT-0 */',
         '/*',
         ' * tools/mfc-stream/recorded.h: made by tools/mfc-stream-fixtures.sh, not by hand. The parameter sets of streams ffmpeg',
         ' * encoded from its own test pattern with x264 and x265, and what the readers of ffmpeg find in each: the values',
         ' * tools/mfc_stream_test.c expects of drivers/media/mfc/hakios.mfc_stream.h.',
         ' */']
table = []
for name in sorted(os.listdir(tmp)):
    path = os.path.join(tmp, name)
    stem, ext = name.rsplit('.', 1)
    probe = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                                       'stream=width,height', '-of', 'json', path],
                                      check=True, capture_output=True, text=True).stdout)['streams'][0]
    # the parameter set's fields as libavcodec's own reader (the trace_headers bitstream filter) prints them
    trace = subprocess.run(['ffmpeg', '-hide_banner', '-i', path, '-c', 'copy', '-bsf:v', 'trace_headers', '-f', 'null', '-'],
                           check=True, capture_output=True, text=True).stderr
    f, inside = {}, False
    for line in trace.splitlines():
        text = line.split('] ', 1)[-1]
        if text == 'Sequence Parameter Set':
            if f:
                break
            inside = True
            continue
        m = re.match(r'\d+\s+(\S+)\s+[01]*\s*= (-?\d+)$', text)
        if not m:
            inside = inside and not f
            continue
        if inside:
            f[m.group(1)] = int(m.group(2))
    if ext == 'h264':
        fields = 1 - f['frame_mbs_only_flag']
        width = (f['pic_width_in_mbs_minus1'] + 1) * 16
        height = (f['pic_height_in_map_units_minus1'] + 1) * 16 * (1 + fields)
        level, refs, held = f['level_idc'], f['max_num_ref_frames'], f['max_dec_frame_buffering']
    else:
        fields = 0
        width, height = f['pic_width_in_luma_samples'], f['pic_height_in_luma_samples']
        level, refs = f['general_level_idc'], 0
        held = 1 + f['sps_max_dec_pic_buffering_minus1[%d]' % f['sps_max_sub_layers_minus1']]
    depth, chroma = 8 + f.get('bit_depth_luma_minus8', 0), f.get('chroma_format_idc', 1)
    assert f.get('bit_depth_chroma_minus8', 0) + 8 == depth
    keep = (7, 8) if ext == 'h264' else (32, 33, 34)
    kind = (lambda n: n[0] & 0x1f) if ext == 'h264' else (lambda n: (n[0] >> 1) & 0x3f)
    header = b''.join(b'\0\0\0\1' + n for n in nals(open(path, 'rb').read()) if n and kind(n) in keep)
    lines.append('static const uint8_t recorded_%s[] = {' % stem)
    for i in range(0, len(header), 16):
        lines.append('\t' + ' '.join('0x%02x,' % b for b in header[i:i + 16]))
    lines.append('};')
    table.append('\t{ "%s", %s, recorded_%s, sizeof(recorded_%s), %d, %d, %d, %d, %d, %d, %d, %d, %d, %d },' % (
        stem, 'MFC_STREAM_H264' if ext == 'h264' else 'MFC_STREAM_HEVC', stem, stem, width, height,
        probe['width'], probe['height'], depth, chroma, fields, level, refs, held))
lines.append('static const struct recorded {')
lines.append('\tconst char *name;')
lines.append('\tuint32_t codec;')
lines.append('\tconst uint8_t *header;')
lines.append('\tsize_t bytes;')
lines.append('\tuint32_t width, height;         /* coded */')
lines.append('\tuint32_t shown_width, shown_height;     /* ffprobe\'s */')
lines.append('\tuint32_t depth, chroma, fields, level, refs, held;      /* held: the frames the stream says a decoder must hold */')
lines.append('} recorded[] = {')
lines += table
lines.append('};')
open(out, 'w').write('\n'.join(lines) + '\n')
print('%s: %d streams' % (out, len(table)))
P
