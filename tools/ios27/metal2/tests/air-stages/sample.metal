// What tests/stage-reflection-test.mm compiles: every kind of argument AirStages.h reads.
#include <metal_stdlib>
using namespace metal;

struct Light { float3 dir; float power; packed_float3 col; };
struct U { float4x4 mvp; float3x3 n; float4 c[3]; half2 h; Light lights[2]; uint flags; bool on; float2x4 m; char3 ch; };
struct In { float3 p [[attribute(0)]]; float2 uv [[attribute(3)]]; ushort4 j [[attribute(5)]]; half4 col [[attribute(6)]]; };
struct V { float4 p [[position]]; float2 uv; };
vertex V vs(In in [[stage_in]], constant U &u [[buffer(1)]], const device float4 *raw [[buffer(2)]], uint id [[vertex_id]])
{
	V v;
	v.p = u.mvp * float4(in.p, 1) + raw[id] + float4(in.j) + float4(in.col);
	v.uv = in.uv;
	return v;
}
fragment float4 fs(V v [[stage_in]], texture2d<half> t [[texture(4)]], depth2d<float> d [[texture(5)]], sampler s [[sampler(2)]],
                   constant Light &l [[buffer(0)]], texture2d_array<uint, access::read> ta [[texture(6)]],
                   array<texture2d<float>, 3> arr [[texture(10)]], constant float4 *unused [[buffer(9)]])
{
	return float4(t.sample(s, v.uv)) * l.power + d.sample(s, v.uv) + float4(ta.read(uint2(0), 0)) + arr[1].sample(s, v.uv);
}

enum Mode : ushort { A, B };
enum class Big { X };
struct Deep { int a[2][3]; array<float, 3> b; Mode m; Big g; atomic_uint at; bool2 bb; packed_int3 pi; long l; ulong2 ul; half3x3 hm; char c; ushort2 us[4]; };
struct Outer { Deep d; union { float f; uint u; } un; };
struct Arg { texture2d<float> t [[id(0)]]; constant float *p [[id(1)]]; sampler s [[id(2)]]; };
kernel void buffers(device Outer *o [[buffer(0)]], constant Outer &c [[buffer(1)]], constant void *v [[buffer(2)]], constant Mode &m [[buffer(3)]],
                    device atomic_uint *at [[buffer(4)]], constant float3x3 &mm [[buffer(5)]], constant int *unused [[buffer(6)]],
                    const device packed_float3 *pf [[buffer(7)]], constant bool &b [[buffer(8)]], constant array<float, 4> &fa [[buffer(9)]],
                    threadgroup float *tg [[threadgroup(1)]])
{
	o[0].d.m = m;
	o[1].un.f = c.un.f + mm[0][0] + pf[0].x + fa[1] + (b ? 1 : 0);
	tg[0] = 1;
	atomic_store_explicit(at, *(constant uint *)v, memory_order_relaxed);
}
kernel void textures(texture1d<float> t0 [[texture(0)]], texture1d_array<float> t1 [[texture(1)]], texture3d<half> t2 [[texture(2)]],
                     texturecube<float> t3 [[texture(3)]], texturecube_array<float> t4 [[texture(4)]], texture2d_ms<float> t5 [[texture(5)]],
                     depth2d_array<float> t6 [[texture(6)]], depthcube<float> t7 [[texture(7)]], depth2d_ms<float> t8 [[texture(8)]],
                     texture_buffer<int> t9 [[texture(9)]], texture2d<float, access::read_write> t10 [[texture(10)]],
                     texture2d<short, access::write> t11 [[texture(11)]], texture2d_array<ushort> t12 [[texture(12)]],
                     sampler s [[sampler(0)]], array<sampler, 2> ss [[sampler(3)]], device float *o [[buffer(0)]])
{
	o[0] = t0.sample(s, .5).x + t10.read(uint2(0)).x;
}
kernel void set(constant Arg &g [[buffer(0)]], device float *o [[buffer(1)]])
{
	o[0] = g.p[0] + g.t.sample(g.s, float2(0)).x;
}

// an argument buffer with everything one may hold: numbers, structs and arrays of them, arrays of textures, another set behind a pointer
struct Near { float a; float4 b; };
struct Cell { texture2d<float> t; float weight; };
struct Set { device float *p [[id(3)]]; texture2d<float> t [[id(5)]]; array<texture2d<float>, 2> u [[id(6)]]; float k [[id(10)]]; Near near;
	sampler s [[id(13)]]; constant float4 *q [[id(14)]]; Near many[2]; Cell cells[2]; float w[3]; constant Arg *deeper; half2 h; device float *rows[2]; array<sampler, 2> ss; };
kernel void sets(constant Set &g [[buffer(2)]], device float4 *o [[buffer(0)]])
{
	o[0] = g.p[0] + g.t.sample(g.s, .5) + g.u[1].sample(g.s, .5) + g.k + g.near.b + g.q[0] + g.many[1].b + g.cells[1].t.sample(g.s, .5) +
	       g.cells[1].weight + g.w[2] + g.deeper->p[0] + g.h.x + g.rows[1][0] + g.t.sample(g.ss[1], .5);
}
