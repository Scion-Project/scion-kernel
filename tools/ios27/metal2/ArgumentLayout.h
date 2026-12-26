// ArgumentLayout.h: where an argument encoder puts each index. Plain C++17 over AirReflect.h's types; tests/argument-layout-test.sh
// on the host, tests/argument-encoder-test.sh against a real device's encoder.
//
// An argument buffer is memory a shader reads as the struct it declares: 8 bytes for a pointer (the address), a texture or a sampler
// (the resource's name, gpuResourceID), and numbers as they are. So one layout serves the encoder, an app that writes the struct
// itself, and the shader compiler (native-metal/include/mm_argbuf.h). It comes from one of two places:
//   layoutOfSet          the struct a function declares: offsets and ids as its library records them
//   layoutOfDescriptors  the app's own list, laid out as the compiler lays out a struct with the same members in the same order. Seen
//                        from a real device (Apple M1, macOS 27.0.1): the order is the list's, not that of the indices.
#pragma once
#include "AirReflect.h"
#include <algorithm>

namespace airreflect {

struct ArgumentPlace {
	enum Kind { Buffer, Texture, Sampler, Constant } kind = Constant;
	uint64_t id = 0, count = 1;          // the ids id ... id + count - 1
	uint64_t offset = 0, stride = 0;     // bytes: of the first, and from one to the next
	std::shared_ptr<Type> set;           // Buffer: the argument buffer it points to, when the function says it is one
};
struct ArgumentLayout {
	std::vector<ArgumentPlace> places;
	uint64_t size = 0, align = 0;

	// the place of `id`; its bytes begin at *offset
	const ArgumentPlace *find(uint64_t id, uint64_t *offset) const
	{
		for (const ArgumentPlace &p : places) {
			if (id < p.id || id - p.id >= p.count) continue;
			*offset = p.offset + (id - p.id) * p.stride;
			return &p;
		}
		return nullptr;
	}
};

namespace detail {

static inline void placeMembers(const Type &set, uint64_t id, uint64_t offset, std::vector<ArgumentPlace> &out)
{
	for (const Member &m : set.members) {
		const bool array = m.type->kind == Type::Array;
		const Type &one = array ? *m.type->element : *m.type;
		const uint64_t count = array ? m.type->count : 1, at = offset + m.offset;
		if (one.kind == Type::Struct) {
			for (uint64_t i = 0; i < count; i++) placeMembers(one, id + m.id + i * one.ids, at + i * one.size, out);
			continue;
		}
		ArgumentPlace p;
		p.kind = one.kind == Type::Pointer ? ArgumentPlace::Buffer : one.kind == Type::Texture ? ArgumentPlace::Texture :
			 one.kind == Type::Sampler ? ArgumentPlace::Sampler : ArgumentPlace::Constant;
		p.id = id + m.id;
		p.count = count;
		p.offset = at;
		p.stride = one.size;
		if (one.kind == Type::Pointer && one.element && one.element->argumentBuffer) p.set = one.element;
		out.push_back(p);
	}
}

// size and alignment of an MTLDataType in memory; 0 for one that no argument buffer of ours holds
static inline uint64_t sizeOf(unsigned dt, uint64_t *align)
{
	static const struct { unsigned first, columns; uint64_t bytes; } groups[] = {   // columns 0: a scalar and its vectors
		{DTFloat, 0, 4}, {DTFloat2x2, 1, 4}, {DTHalf, 0, 2}, {DTHalf2x2, 1, 2}, {DTInt, 0, 4}, {DTUInt, 0, 4}, {DTShort, 0, 2},
		{DTUShort, 0, 2}, {DTChar, 0, 1}, {DTUChar, 0, 1}, {DTBool, 0, 1}, {DTLong, 0, 8}, {DTULong, 0, 8} };
	if (dt == DTTexture || dt == DTSampler || dt == DTPointer) return *align = 8;
	for (auto &g : groups) {
		const unsigned n = dt - g.first;
		if (dt < g.first || n >= (g.columns ? 9u : 4u)) continue;
		const unsigned lanes = g.columns ? n % 3 + 2 : n + 1, columns = g.columns ? n / 3 + 2 : 1;
		*align = g.bytes * (lanes == 3 ? 4 : lanes);      // three lie as four
		return *align * columns;
	}
	return 0;
}

}   // namespace detail

static inline ArgumentLayout layoutOfSet(const Type &set)
{
	ArgumentLayout l;
	l.size = set.size;
	l.align = set.align;
	detail::placeMembers(set, 0, 0, l.places);
	return l;
}

// One MTLArgumentDescriptor: its index, MTLDataType, arrayLength (0 is one) and constantBlockAlignment.
struct ArgumentWanted { uint64_t index = 0; unsigned dataType = DTNone; uint64_t length = 0, blockAlignment = 0; };

// False and `error` for a kind of argument that has no place here, or an index given twice.
static inline bool layoutOfDescriptors(const std::vector<ArgumentWanted> &wanted, ArgumentLayout &l, std::string &error)
{
	for (const ArgumentWanted &w : wanted) {
		ArgumentPlace p;
		uint64_t align = 0;
		p.stride = detail::sizeOf(w.dataType, &align);
		p.id = w.index;
		p.count = w.length ? w.length : 1;
		if (!p.stride) { error = "index " + std::to_string(w.index) + " is of data type " + std::to_string(w.dataType); return false; }
		if (p.count > 1u << 20) { error = "index " + std::to_string(w.index) + " has " + std::to_string(p.count) + " elements"; return false; }
		for (const ArgumentPlace &q : l.places)
			if (p.id < q.id + q.count && q.id < p.id + p.count) { error = "index " + std::to_string(std::max(p.id, q.id)) + " is given twice"; return false; }
		p.kind = w.dataType == DTPointer ? ArgumentPlace::Buffer : w.dataType == DTTexture ? ArgumentPlace::Texture :
			 w.dataType == DTSampler ? ArgumentPlace::Sampler : ArgumentPlace::Constant;
		if (w.blockAlignment & (w.blockAlignment - 1)) { error = "index " + std::to_string(w.index) + " is aligned to " + std::to_string(w.blockAlignment); return false; }
		// (where a block of numbers begins, in the set; the set itself needs no more for it)
		const uint64_t begin = p.kind == ArgumentPlace::Constant ? std::max(align, w.blockAlignment) : align;
		p.offset = (l.size + begin - 1) & ~(begin - 1);
		l.size = p.offset + p.count * p.stride;
		l.align = std::max(l.align, align);
		l.places.push_back(p);
	}
	if (l.align) l.size = (l.size + l.align - 1) & ~(l.align - 1);
	return true;
}

}   // namespace airreflect
