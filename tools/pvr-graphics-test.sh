#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the Pixel 10's GPU is told of a picture (drivers/gpu/pvr/program: _vdm, _ppp, _launch, _target, _pass) on this
# machine: tools/pvr_graphics_test.c built against the headers under the address and undefined-behaviour sanitizers.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-graphics-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output> [flags]
	inc=$1 out=$2 && shift 2
	cc "$@" -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -Wno-type-limits \
		-I "$inc" -I tools tools/pvr_graphics_test.c -o "$out" -lm
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/program/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_graphics_test" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
"$tmp/pvr_graphics_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.pvr_$1.h" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-graphics-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-graphics-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "pvr-graphics-test: caught: $4"
}
# the list
mistake vdm '(uint32_t)(va >> 34)' '(uint32_t)(va >> 32)' 'a name with the wrong half of its address'
mistake vdm '(uint32_t)(at >> 35)' '(uint32_t)(at >> 34)' '... the link'\''s'
mistake vdm '(uint32_t)scissor->x1 << 16 | scissor->x0' '(uint32_t)scissor->x0 << 16 | scissor->x1' 'a scissor from right to left'
mistake vdm 'p = pvr_vdm_pair(p, 1, 0x09000000u);' 'p = pvr_vdm_pair(p, 0, 0x09000000u);' 'the viewport'\''s rectangle for the scissor'
mistake vdm 'return pvr_vdm_pair(p, clamp, slope);' 'return pvr_vdm_pair(p, slope, clamp);' 'the slope of a bias for its limit'
mistake vdm '(registers + PVR_VDM_SHARED_UNIT - 1)' 'registers' 'the last shared registers left out'
mistake vdm '(s->data_words + 3) / 4 << 1);' '(s->data_words + 3) / 4);' 'half the data of the shared registers'\'' program'
mistake vdm 'words << 14' 'words << 13' 'half a state'
mistake vdm 'outputs << 19' 'outputs << 18' 'half of what a vertex gives'
mistake vdm '(uint32_t)b.remembered << 2' '(uint32_t)b.remembered << 3' 'twice the vertices remembered'
mistake vdm '(uint32_t)b.together << 9' '(uint32_t)b.together << 8' 'half the vertices together'
mistake vdm '{ 15, 15, 59 }' '{ 15, 15, 63 }' 'more vertices together than there is room for'
mistake vdm '{ 91, 3, 23 }' '{ 92, 3, 23 }' 'a row of the batches one too long'
mistake vdm 'rows[i].outputs < outputs' 'rows[i].outputs <= outputs' 'the next row of the batches'
mistake vdm '(s->data_words + 4 + 3)' '(s->data_words + 3)' 'the draw'\''s own words forgotten'
mistake vdm '(inputs + 1) / 2 << 22' 'inputs / 2 << 21' 'half of a vertex'\''s inputs'
mistake vdm '0x80, 0x80080, 0x100080, 0x200080, 0x280080' '0x80, 0x80080, 0x100080, 0x280080, 0x200080' 'a strip for a list'
mistake vdm '0x100, 0x100, 0xfc, 0xfc, 0xf8' '0x100, 0x100, 0xfc, 0xfc, 0xfc' 'a strip cut in the middle of a triangle'
mistake vdm '(numbered ? 0x100u : 0)' '0' 'triangles without numbers'
mistake vdm 'restart > 0xffffu ? 0xffff00u : 0' '0' 'a restart in the low half of an index'
mistake vdm 'link == PVR_LINK_INDEXED ? 0x01000000u' 'false ? 0x01000000u' 'indices ignored'
mistake vdm '[PVR_LINK_ARGUMENTS] = { 0, 0x20000000u }' '[PVR_LINK_ARGUMENTS] = { 0, 0x10000000u }' 'arguments of a draw with indices taken for those of one without'
mistake vdm 'w[2] = n->first; w[3] = n->first_instance;' 'w[2] = n->first_instance; w[3] = n->first;' 'the first vertex for the first instance'
mistake vdm 'w[7] = (uint32_t)base; w[8] = n->first_instance;' 'w[8] = (uint32_t)base; w[7] = n->first_instance;' 'the base vertex for the first instance'
mistake vdm 'w[0] = offset >> 3;' 'w[0] = offset >> 2;' 'the list looked for elsewhere'
mistake vdm '0x2000u | (uint32_t)(table >> 35)' '(uint32_t)(table >> 35)' 'a root without its mark'
mistake vdm 'w[2] = pieces;' 'w[0] = pieces;' 'no pieces counted'
# the state
mistake ppp '(s->stencil ? 0x10u : 0) | (sides ? 0x08u : 0)' '(s->stencil ? 0x10u : 0)' 'the other side'\''s words not announced'
mistake ppp '(s->bias ? 0x20000u : 0)' '0' 'a bias that does not count'
mistake ppp '(s->keeps_depth ? 0 : 1u << 21)' '(s->keeps_depth ? 1u << 21 : 0)' 'depth kept the wrong way round'
mistake ppp 's->stores_early ? 0x2ff10000u' 'false ? 0x2ff10000u' 'stores of fragments that are not seen'
mistake ppp '(uint32_t)s->depth << 17' '(uint32_t)s->depth << 16' 'another comparison'
mistake ppp '(uint32_t)s->seen << 25' '(uint32_t)s->seen << 24' 'a fragment that may be given up counted as there'
mistake ppp '(uint32_t)(s->width - 1u) << 8' '(uint32_t)s->width << 8' 'lines a sixteenth too wide'
mistake ppp '(uint32_t)side->fail << 22 | (uint32_t)side->depth_fail << 19' '(uint32_t)side->depth_fail << 22 | (uint32_t)side->fail << 19' 'the stencil'\''s two failures for each other'
mistake ppp '(uint32_t)side->read << 8 | side->write' '(uint32_t)side->write << 8 | side->read' 'the masks for each other'
mistake ppp '(varyings != 0 ? 0x80000000u : 0)' '0' 'coefficients nobody works out'
mistake ppp 'pvr_ppp_bits(-v->height / 2)' 'pvr_ppp_bits(v->height / 2)' 'the picture upside down'
mistake ppp 'pvr_ppp_bits(v->far - v->near)' 'pvr_ppp_bits(v->far)' 'a viewport too deep'
mistake ppp '(uint32_t)s->linear << 16 | (uint32_t)s->flat << 8' '(uint32_t)s->flat << 16 | (uint32_t)s->linear << 8' 'flat for linear'
mistake ppp 's->front_is_ccw ? 0x10000u : 0' 's->front_is_ccw ? 0 : 0x10000u' 'front for back'
mistake ppp '(s->clamps_depth ? 0 : 0x400u)' '0x400u' 'triangles cut off that should not be'
mistake ppp 's->sized + (uint32_t)__builtin_popcount(s->clips)' 's->sized' 'clip distances not counted'
mistake ppp 's->tile_x1 < s->tile_x0 || s->tile_y1 < s->tile_y0' 'false' 'no tile at all taken for all'
mistake ppp '(tiles_x - 1) << 18' 'tiles_x << 18' 'a column of tiles too many'
# the small programs
mistake launch 'load[i].first << 13' 'load[i].first << 12' 'the wrong shared registers'
mistake launch '(i + 1 == n ? 1u << 31 : 0)' '(i == 0 ? 1u << 31 : 0)' 'the last load not said to be'
mistake launch 'return i / 2 * 6 + (i & 1) * 4;' 'return i / 2 * 4 + (i & 1) * 4;' 'loads over each other'
mistake launch 'pvr_shared_address(i), pvr_shared_control(i),' 'pvr_shared_address(i), i,' 'a load'\''s registers looked for elsewhere'
mistake launch 'pixel << 16' 'pixel << 15' 'a background that writes other words of a pixel'
mistake launch 'w[0] = pvr_pds_inputs(0, !bases);' 'w[0] = pvr_pds_inputs(0, 1);' 'inputs said to be complete too early'
mistake launch 'PVR_VERTEX_BEFORE + 2, PVR_VERTEX_BEFORE + 1,' '2, 1,' 'the draw'\''s own words forgotten by the code'
mistake launch '(uint32_t)(start >> 32) | samples' '(uint32_t)(start >> 32)' 'one shader for all samples'
mistake launch '2 * (1u + depth + i->from)' '2 * (1u + i->from)' 'the depth'\''s place forgotten'
mistake launch 'return 0x03010000u | parts' 'return 0x03000000u | parts' 'smooth without its perspective'
mistake launch '(uint32_t)step[i].to << 22' '(uint32_t)i << 22' 'coefficients somewhere else'
mistake launch 'PVR_PDS_COEFFICIENT, 2 * i, i,' 'PVR_PDS_COEFFICIENT, i, i,' 'a step'\''s words looked for elsewhere'
mistake launch 'shares && !r->vertex_shares' 'shares' 'the bit with no name when it is not there'
mistake launch '(r->coefficients + 3) / 4 << 10' 'r->coefficients / 4 << 10' 'the last coefficients left out'
mistake launch 'r->decides ? 0x200u : r->many ? 0 : 0x100u' 'r->many ? 0 : 0x100u' 'a shader that gives fragments up not said to'
mistake launch '(r->shared_registers + 63) / 64 << 27' '1u << 27' 'only the first 64 shared registers'
mistake launch '(r->iterate_data_words + 3) / 4 << 22' 'r->iterate_data_words / 4 << 22' 'the last steps'\'' data left out'
# the end of a tile
mistake target '16, 14, 13, 15, 17' '14, 16, 13, 15, 17' 'two bits of an address changed round'
mistake target '(uint64_t)(local & 1) << 46' '(uint64_t)(local & 1) << 45' 'the wrong local'
mistake target '(uint32_t)s->pack << 15' '(uint32_t)s->pack << 14' 'pixels packed another way'
mistake target '(s->normalised ? 1u << 22 : 0)' '0' 'colours stored as whole numbers'
mistake target '(uint32_t)s->word << 23' '(uint32_t)s->word << 24' 'another target'\''s colours'
mistake target '(s->averages ? 1u << 29 : 0)' '0' 'samples not averaged'
mistake target '(s->halves ? 0 : 2u)' '2u' 'halves taken for bytes'
mistake target 'i + 1 < n ? 0x000010aau : 0x000050aau' '0x000050aau' 'the tile over after its first image'
mistake target 's->width != 0 ? s->width : width' 'width' 'the picture'\''s order in a larger image'
mistake pass 'd->height != 0 ? d->height : p->height' 'p->height' '... in a larger depth'
mistake target '(10 + 3 * i)' '(10 + 4 * i)' 'components mixed up'
mistake target '(uint64_t)y << 29' '(uint32_t)(y << 29)' 'the side of a high image cut off'
mistake target '(s->stride == 0 ? 1u << x : s->stride) - 1' 's->stride == 0 ? (s->width != 0 ? s->width : width) - 1 : s->stride - 1' 'a row as long as the image'
mistake target 'side <= 1 ? 0 : 32u - (uint32_t)__builtin_clz(side - 1)' '31u - (uint32_t)__builtin_clz(side)' 'sides rounded down'
# the jobs
mistake pass '(p->vertex_shared + 63) / 64 << 16' 'p->vertex_shared / 64 << 16' 'too few shared registers for vertices'
mistake pass 'p->root | 0x2000000000000ull' 'p->root' 'the root without its mark'
mistake pass 'p->samples_log2 == 2 ? 5 :' '' 'four samples said another way'
mistake pass 'words <= 2 ? 0 :' 'words <= 1 ? 0 :' 'more room for a pixel than it needs'
mistake pass '{ 4, 4, 3 }, { 4, 3, 1 }' '{ 4, 4, 3 }, { 4, 4, 3 }' 'as many tiles at once with samples as without'
mistake pass 'p->spill.images > p->end.images ? 0x80000u : 0' '0' 'a second command not said to be needed'
mistake pass 'pvr_pass_fragment_for(w, &spill, &p->spill);' 'pvr_pass_fragment_for(w, &spill, &p->end);' 'nothing stored when the lists are full'
mistake pass '	spill.everywhere = true;
' '' 'tiles without a triangle left as they were when the lists are full'
mistake pass 'spill.depth.depth.stores = p->depth.depth.here;' '' 'the depth forgotten when the lists are full'
mistake pass '(p->everywhere ? 0x40u : 0)' '0' 'tiles without a triangle never stored'
mistake pass '(p->atomics ? 8u : 0)' '0' 'atomics of a fragment shader not told'
mistake pass '(p->height - 1) << 16 | (p->width - 1);
	w[0x1d]' '(p->width - 1) << 16 | (p->height - 1);
	w[0x1d]' 'the picture lying on its side'
mistake pass 'w[0x20] = pvr_pass_float(high, p->height, 23);' 'w[0x20] = pvr_pass_float(high, p->width, 23);' 'the height'\''s angle from the width'
mistake pass 'm += rest > 1ull << cut || (rest == 1ull << cut && (m & 1) != 0);' '' 'floats rounded down'
mistake pass '(rest == 1ull << cut && (m & 1) != 0)' 'rest == 1ull << cut' 'halves rounded up'
mistake pass 'if (m == 1u << 24)' 'if (false)' 'a float rounded up over its power of two'
mistake pass 'z->here && !z->loads ? d->clear : 0' 'z->here ? d->clear : 0' 'a depth that is loaded cleared'
mistake pass '(z->here && z->loads ? 0x200u : 0) | (s->here && s->loads ? 0x100u : 0)' '(s->here && s->loads ? 0x200u : 0) | (z->here && z->loads ? 0x100u : 0)' 'a stencil loaded for a depth'
mistake pass '(plain ? 0 : 0x400000u)' '0' 'depth taken for plain that is not'
mistake pass '(uint32_t)d->kind << 17' '(uint32_t)d->kind << 16' 'another kind of depth'
mistake pass 'd->kind == PVR_DEPTH_16 || d->kind' 'd->kind' 'whole numbers of depth not said to be'
mistake pass 'w[0x18] = p->end.images == 0 ? 1 : 0;' 'w[0x18] = 0;' 'an image stored that is not there'
mistake pass '(b->shared_registers + 63) / 64 << 27' 'b->shared_registers / 64 << 26' 'a background without its registers'
mistake pass 'pvr_pass_background(&w[0x78], &p->again);' 'pvr_pass_background(&w[0x78], &p->background);' 'a picture begun again in the middle'
mistake pass 'pvr_scratch_words(&w[0x26], p->vertex_scratch);' 'pvr_scratch_words(&w[0x26], p->fragment_scratch);' 'vertices with the fragments'\'' scratch'
mistake pass 'pvr_scratch_words(&w[0x8c], p->fragment_scratch);' '' 'fragments without scratch'
mistake pass 'pvr_scratch_valid(p->vertex_scratch) && ' '' 'any scratch taken for vertices'
mistake pass ' && pvr_scratch_valid(p->fragment_scratch)' '' '... for fragments'
echo "pvr-graphics-test: $n mistakes, all caught"
