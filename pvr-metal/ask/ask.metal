/* SPDX-License-Identifier: MIT-0 */
/*
 * The shaders of pvr-ask (ask.h): each one does what a question is about and hands back all of it, so that what the chip made
 * of it can be read. mk-ask-air.sh makes ask.ll out of them, which is what is built and what the tests run.
 */
#include <metal_stdlib>
using namespace metal;

/* -- numbers -- */

kernel void ask_store(device const uint *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = in[i] * 0x01000193u ^ i;
}

kernel void ask_where(device uint *out [[buffer(0)]], uint3 at [[thread_position_in_grid]], uint3 all [[threads_per_grid]], uint3 group [[threadgroup_position_in_grid]],
    uint3 in_group [[thread_position_in_threadgroup]], uint index [[thread_index_in_threadgroup]], uint3 size [[threads_per_threadgroup]],
    uint3 groups [[threadgroups_per_grid]])
{
	device uint *o = out + 10 * (at.x + all.x * (at.y + all.y * at.z));

	o[0] = group.x; o[1] = group.y; o[2] = group.z;
	o[3] = in_group.x; o[4] = in_group.y; o[5] = in_group.z;
	o[6] = index;
	o[7] = all.x << 16 | all.y << 8 | all.z;
	o[8] = size.x << 16 | size.y << 8 | size.z;
	o[9] = groups.x << 16 | groups.y << 8 | groups.z;
}

#define ASK_EXACT       12
/* what has one right answer */
kernel void ask_exact(device const float2 *in [[buffer(0)]], device float *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	const float a = in[i].x, b = in[i].y;
	device float *o = out + ASK_EXACT * i;

	o[0] = a + b; o[1] = a - b; o[2] = a * b; o[3] = fma(a, b, a);
	o[4] = min(a, b); o[5] = max(a, b); o[6] = saturate(a); o[7] = floor(a);
	o[8] = ceil(a); o[9] = rint(a); o[10] = abs(a) < b ? 1.0f : 0.0f; o[11] = a == b ? 1.0f : 0.0f;
}

#define ASK_CLOSE       12
/* what every GPU works out a little differently */
kernel void ask_close(device const float2 *in [[buffer(0)]], device float *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	const float a = in[i].x, b = in[i].y;
	device float *o = out + ASK_CLOSE * i;

	o[0] = a / b; o[1] = 1.0f / a; o[2] = sqrt(a); o[3] = rsqrt(a);
	o[4] = exp2(b); o[5] = log2(a); o[6] = pow(a, b); o[7] = sin(b);
	o[8] = cos(b); o[9] = atan2(b, a); o[10] = tanh(b); o[11] = exp(b);
}

#define ASK_HALVES      12
kernel void ask_halves(device const float2 *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	const half a = half(in[i].x), b = half(in[i].y);
	device uint *o = out + ASK_HALVES * i;

	o[0] = as_type<ushort>(a); o[1] = as_type<ushort>(half(a + b)); o[2] = as_type<ushort>(half(a * b)); o[3] = as_type<ushort>(fma(a, b, a));
	o[4] = as_type<ushort>(min(a, b)); o[5] = as_type<ushort>(max(a, b)); o[6] = as_type<ushort>(saturate(a)); o[7] = a < b ? 1 : 0;
	o[8] = as_type<uint>(float(a)); o[9] = as_type<ushort>(floor(a)); o[10] = as_type<ushort>(half(a - b)); o[11] = as_type<ushort>(abs(a));
}

#define ASK_CONVERTED   12
kernel void ask_converted(device const float *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	const float a = in[i];
	const uint word = as_type<uint>(a);
	device uint *o = out + ASK_CONVERTED * i;

	o[0] = uint(int(a)); o[1] = uint(a); o[2] = uint(int(short(a))); o[3] = uint(ushort(a));
	o[4] = uint(int(char(a))); o[5] = uint(uchar(a)); o[6] = as_type<uint>(float(word)); o[7] = as_type<uint>(float(int(word)));
	o[8] = pack_float_to_unorm4x8(float4(a, -a, a * 0.5f, 1.0f)); o[9] = pack_float_to_snorm2x16(float2(a, -a));
	o[10] = as_type<uint>(unpack_unorm4x8_to_float(word).y); o[11] = pack_half_to_unorm2x16(half2(half(a), half(a * 0.25f)));
}

#define ASK_WHOLE       16
kernel void ask_whole(device const uint2 *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	const uint a = in[i].x, b = in[i].y;
	const int s = int(a), t = int(b);
	const ulong wide = ulong(a) * b + a;
	device uint *o = out + ASK_WHOLE * i;

	o[0] = a / (b | 1); o[1] = a % (b | 1); o[2] = uint(s / (t | 1)); o[3] = uint(s % (t | 1));
	o[4] = mulhi(a, b); o[5] = uint(mulhi(s, t)); o[6] = uint(wide); o[7] = uint(wide >> 32);
	o[8] = clz(a); o[9] = popcount(a); o[10] = reverse_bits(a); o[11] = extract_bits(a, b & 15, 9);
	o[12] = insert_bits(a, b, 5, 11); o[13] = a << (b & 31) ^ a >> (b & 31); o[14] = uint(s >> (b & 31)); o[15] = addsat(a, b) ^ uint(min(s, t)) ^ max(a, b);
}

/* -- memory -- */

kernel void ask_bytes(device const packed_float3 *in [[buffer(0)]], device uchar *bytes [[buffer(1)]], device ushort *shorts [[buffer(2)]], device float *sums [[buffer(3)]],
    uint i [[thread_position_in_grid]])
{
	const float3 v = float3(in[i]);

	/* each thread one byte and one short of words it shares with its neighbours */
	bytes[i] = uchar(v.x);
	shorts[i] = ushort(v.y);
	sums[i] = v.x + v.y * v.z;
}

/* a word at a place that is not its own: Metal does not allow it, and shaders do it */
kernel void ask_askew(device const uchar *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = *(device const uint *)(in + i);
}

/* far more than there are registers, at places nobody knows before */
kernel void ask_scratch(device const uint *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	uint kept[64];
	uint sum = 0;

	for (uint k = 0; k < 64; k++) {
		kept[k] = in[(i + k) & 255] + k;
	}
	for (uint k = 0; k < 64; k++) {
		sum = sum * 31 + kept[(k * 7 + in[i & 255]) & 63];
	}
	out[i] = sum;
}

kernel void ask_atomics(device atomic_uint *all [[buffer(0)]], device const uint *in [[buffer(1)]], device atomic_float *sum [[buffer(2)]], uint i [[thread_position_in_grid]])
{
	atomic_fetch_add_explicit(&all[0], in[i & 255], memory_order_relaxed);
	atomic_fetch_max_explicit(&all[1], in[i & 255], memory_order_relaxed);
	atomic_fetch_min_explicit(&all[2], in[i & 255], memory_order_relaxed);
	atomic_fetch_xor_explicit(&all[3], in[i & 255] + i, memory_order_relaxed);
	atomic_fetch_or_explicit(&all[4 + i / 32], 1u << (i & 31), memory_order_relaxed);
	atomic_fetch_add_explicit(sum, 0.5f, memory_order_relaxed);
}

/* -- groups -- */

/* each thread leaves a number for the next one, twice: a wait that does not hold gives an old one */
kernel void ask_meets(device uint *out [[buffer(0)]], threadgroup uint *shared [[threadgroup(0)]], uint2 place [[thread_position_in_grid]], uint2 all [[threads_per_grid]],
    uint at [[thread_index_in_threadgroup]], uint2 size [[threads_per_threadgroup]])
{
	const uint i = place.x + all.x * place.y, n = size.x * size.y;
	uint got;

	shared[at] = i * 3 + 1;
	threadgroup_barrier(mem_flags::mem_threadgroup);
	got = shared[(at + 1) % n];
	threadgroup_barrier(mem_flags::mem_threadgroup);
	shared[at] = got ^ 0x5a5a5a5a;
	threadgroup_barrier(mem_flags::mem_threadgroup);
	out[i] = shared[(at + n - 1) % n];
}

#define ASK_TOGETHER    10
kernel void ask_together(device const uint *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]], ushort lane [[thread_index_in_simdgroup]],
    ushort lanes [[threads_per_simdgroup]])
{
	const uint v = in[i];
	device uint *o = out + ASK_TOGETHER * i;

	o[0] = lane; o[1] = lanes;
	o[2] = simd_sum(v & 0xffff); o[3] = simd_prefix_exclusive_sum(v & 0xffff); o[4] = simd_max(v);
	o[5] = simd_broadcast_first(v); o[6] = simd_shuffle(v, ushort(lane ^ 5)); o[7] = uint(ulong(simd_vote::vote_t(simd_ballot((v & 1) != 0))));
	o[8] = simd_or(v & 0xff); o[9] = as_type<uint>(simd_min(float(v & 0xffff)));
}

/* in halves of a task: who is not there must not count */
kernel void ask_apart(device const uint *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	uint n = 0;

	if ((in[i] & 1) != 0) {
		n = simd_sum(1u);
	} else {
		for (uint k = 0; k < (in[i] >> 1 & 7); k++) {
			n += 100;
		}
	}
	out[i] = n;
}

/* -- textures. `at`: a place, and a level, a layer or a depth to compare with -- */

kernel void ask_texels(texture2d<float, access::read> t [[texture(0)]], device const uint4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.read(at[i].xy, at[i].z);
}

kernel void ask_layers(texture2d_array<float, access::sample> t [[texture(0)]], device const uint4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	constexpr sampler s(coord::normalized, filter::nearest);

	out[2 * i] = t.read(at[i].xy, at[i].w, at[i].z);
	out[2 * i + 1] = t.sample(s, (float2(at[i].xy) + 0.5f) / 8.0f, at[i].w);
}

kernel void ask_samples(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.sample(s, at[i].xy, level(at[i].z));
}

kernel void ask_slanted(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.sample(s, float2(0.5f), gradient2d(at[i].xy, at[i].zw));
}

kernel void ask_sides(texturecube<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.sample(s, at[i].xyz, level(0));
}

/* a side is told by its number: no direction, no filter */
kernel void ask_side_texels(texturecube<float, access::read> t [[texture(0)]], device const uint4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.read(at[i].xy, at[i].z);
}

kernel void ask_sides_written(texturecube<float, access::write> t [[texture(0)]], uint3 at [[thread_position_in_grid]])
{
	t.write(float4(float3(at) * 16.0f / 255.0f, 1), at.xy, at.z);
}

kernel void ask_deep(texture3d<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.sample(s, at[i].xyz, level(0));
}

kernel void ask_shadows(depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = float4(t.sample_compare(s, at[i].xy, at[i].z, level(0)), t.sample(s, at[i].xy, level(0)), 0, 1);
}

kernel void ask_gathers(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	out[i] = t.gather(s, at[i].xy, int2(0), component::y);
}

/* which texture is only known when it runs, and is another one for each thread */
kernel void ask_chosen(array<texture2d<float>, 4> t [[texture(0)]], sampler s [[sampler(0)]], device const uint *which [[buffer(0)]], device float4 *out [[buffer(1)]],
    uint i [[thread_position_in_grid]])
{
	out[i] = t[which[i] & 3].sample(s, float2(0.5f), level(0));
}

/* a program's own bicubic filter, which has to be made out of nine others here */
kernel void ask_cubic(texture2d<float> t [[texture(0)]], device const float4 *at [[buffer(0)]], device float4 *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	constexpr sampler s(coord::normalized, filter::bicubic, address::clamp_to_edge);

	out[i] = t.sample(s, at[i].xy, level(0));
}

kernel void ask_written(texture2d<float, access::write> t [[texture(0)]], uint2 at [[thread_position_in_grid]])
{
	t.write(float4(float(at.x) / 63.0f, float(at.y) / 31.0f, float(at.x ^ at.y) / 63.0f, float((at.x + at.y) & 3) / 3.0f), at);
}

/* -- pictures -- */

struct ask_corner {
	float4 at, color;
	float4 more;            /* a texture's place, a size */
};

struct ask_out {
	float4 at [[position]];
	float4 color;
	float2 place;
	uint number [[flat]];
};

struct ask_sized {
	float4 at [[position]];
	float4 color;
	float size [[point_size]];
};

vertex ask_out ask_corners(device const ask_corner *corners [[buffer(0)]], constant float4 &move [[buffer(1)]], uint i [[vertex_id]], uint n [[instance_id]])
{
	ask_out o;

	o.at = corners[i].at + float4(move.xy * float(n), 0, 0);
	o.color = corners[i].color;
	o.place = corners[i].more.xy;
	o.number = n;
	return o;
}

vertex ask_sized ask_dots(device const ask_corner *corners [[buffer(0)]], uint i [[vertex_id]])
{
	return ask_sized{ corners[i].at, corners[i].color, corners[i].more.z };
}

/* small squares, two triangles each, that cover the picture once: `grid` is how many there are across and down */
vertex ask_out ask_mosaic(constant uint2 &grid [[buffer(1)]], uint i [[vertex_id]])
{
	const uint cell = i / 6, corner = i % 6;
	const uint2 at = uint2(cell % grid.x, cell / grid.x) + uint2(corner == 1 || corner == 4 || corner == 5, corner == 2 || corner == 3 || corner == 5);
	ask_out o;

	o.at = float4(float2(at) / float2(grid) * 2.0f - 1.0f, 0.5f, 1.0f);
	o.color = float4(1.0f / 255.0f);
	o.place = float2(0);
	o.number = cell;
	return o;
}

fragment float4 ask_color(ask_out in [[stage_in]])
{
	return in.color;
}

fragment float4 ask_dot(ask_sized in [[stage_in]], float2 at [[point_coord]])
{
	return float4(at, in.color.z, 1);
}

fragment float4 ask_place(ask_out in [[stage_in]])
{
	return in.at;
}

/* the same in a picture of bytes: no two pixels next to each other are alike */
fragment float4 ask_place_shown(ask_out in [[stage_in]])
{
	return float4(float2(uint2(in.at.xy) * 3 & 255) / 255.0f, in.place.x, 1);
}

fragment float4 ask_number(ask_out in [[stage_in]], bool front [[front_facing]])
{
	return float4(in.number, front ? 1 : 0, 0, 1);
}

fragment float4 ask_slopes(ask_out in [[stage_in]])
{
	return float4(dfdx(in.place.x), dfdy(in.place.x), dfdx(in.place.y), dfdy(in.place.y)) * 64.0f;
}

/* half of the pixels end before the slope is asked for */
fragment float4 ask_slopes_of_some(ask_out in [[stage_in]])
{
	const uint2 at = uint2(in.at.xy);

	if (((at.x ^ at.y) & 1) != 0) {
		discard_fragment();
	}
	return float4(dfdx(in.place.x), dfdy(in.place.x), dfdx(in.place.y), dfdy(in.place.y)) * 64.0f;
}

fragment float4 ask_textured(ask_out in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]])
{
	return t.sample(s, in.place) * in.color;
}

fragment float4 ask_holes(ask_out in [[stage_in]])
{
	const uint2 at = uint2(in.at.xy);

	if (((at.x / 3 + at.y / 2) & 1) != 0) {
		discard_fragment();
	}
	return in.color;
}

struct ask_deeper {
	float4 color [[color(0)]];
	float depth [[depth(any)]];
};

fragment ask_deeper ask_own_depth(ask_out in [[stage_in]])
{
	return ask_deeper{ in.color, in.place.x };
}

/* what is in the pixel already, read by the shader */
fragment float4 ask_over(ask_out in [[stage_in]], float4 before [[color(0)]])
{
	return float4(before.bgr * 0.5f + in.color.rgb * 0.5f, 1);
}

#define ASK_LAYERS      5
/* whether every layer of a mosaic is in the pixel once. It reads the pixel, so it runs for each sample */
fragment float4 ask_counted(ask_out in [[stage_in]], float4 before [[color(0)]])
{
	return float4(abs(before.r * 255.0f - ASK_LAYERS) < 0.5f ? in.color.r * 255.0f : 0.0f);
}

struct ask_three {
	float4 a [[color(0)]];
	float4 b [[color(1)]];
	float4 c [[color(2)]];
};

fragment ask_three ask_several(ask_out in [[stage_in]])
{
	return ask_three{ in.color, float4(in.place, 0, 1), float4(in.color.a) };
}

/* -- time -- */

kernel void ask_long(device uint *out [[buffer(0)]], constant uint &turns [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	uint v = i | 1;

	for (uint k = 0; k < turns; k++) {
		v = v * 1664525u + 1013904223u;
	}
	out[i] = v;
}

/* until somebody else writes, and nobody does */
kernel void ask_endless(device atomic_uint *out [[buffer(0)]], uint i [[thread_position_in_grid]])
{
	while (atomic_load_explicit(&out[1], memory_order_relaxed) == 0) {
		atomic_fetch_add_explicit(&out[0], 1, memory_order_relaxed);
	}
}

/* to an address that is no memory of anybody's */
kernel void ask_nowhere(device uint *out [[buffer(0)]], constant ulong &far [[buffer(1)]], uint i [[thread_position_in_grid]])
{
	*(device uint *)((device uchar *)out + far) = i;
}
