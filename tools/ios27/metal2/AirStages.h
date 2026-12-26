// AirStages.h: what a Metal library says about the arguments of its vertex, fragment and kernel functions, read from the AIR
// itself: the buffers with their structs, the textures, the samplers, the threadgroup memory and the vertex inputs that
// MTLRenderPipelineReflection, MTLComputePipelineReflection and MTLFunction.vertexAttributes report. Plain C++17 over
// AirReflect.h's reader, tested on the host by tests/air-stages-test.cpp (run tools/ios27/metal2/tests/air-stages-test.sh).
//
// The idea, and that iOS 27's Weather and VFX ask for it, are danstronics' (https://github.com/danstronics/ios27-s9plus-exynos,
// tools/ios27/metal2/RenderBindings.inc, 25 December 2026); this reader is ours and takes the whole of the description.
//
// The named node air.vertex (air.fragment, air.kernel) lists the functions: { function, outputs, arguments }. An argument is a flat
// list of keys, some with operands after them (read off what the Metal compiler makes of tests/air-stages/sample.metal; the
// values reported for each are those of a real device, tests/air-stages-device-test.mm):
//      { number, ["air.function_constant", { predicate, "bool", "name" }],
//        "air.buffer" | "air.indirect_buffer" | "air.texture" | "air.sampler" | "air.vertex_input" | (a system value: passed over),
//        "air.location_index", index, count,  "air.read" | "air.write" | "air.read_write" | "air.sample",
//        "air.address_space", 1 device 2 constant 3 threadgroup,  "air.struct_type_info", !{ members },
//        "air.arg_type_size", bytes,  "air.arg_type_align_size", bytes,  "air.arg_type_name", "...",  "air.arg_name", "...",
//        ["air.arg_unused"] }
// A struct's members, one after the other:
//      ["air.struct_type_info", !{ members }], offset, size, elements (0: no array), "type name", "name",
//      ["air.indirect_argument", !{ an argument as above }]
#pragma once
#include "AirReflect.h"
#include <algorithm>

namespace airreflect {

// Metal's numbers: MTLBindingType, MTLBindingAccess
enum : unsigned { BindBuffer = 0, BindThreadgroup = 1, BindTexture = 2, BindSampler = 3 };
enum : unsigned { ReadOnly = 0, ReadWrite = 1, WriteOnly = 2 };

struct StageArgument {
	std::string name;
	unsigned kind = BindBuffer;    // MTLBindingType
	unsigned access = ReadOnly;    // MTLBindingAccess
	uint64_t index = 0, count = 1; // the argument table's index, and how many (an array of textures or samplers)
	bool used = true;              // the function reads or writes it
	bool conditional = false;      // there only when a function constant says so: which one was given is not known here
	Type type;                     // a buffer's: what it points to, with size and alignment; Void for void *
};
struct StageInput {                // a vertex function's [[attribute(n)]]
	std::string name;
	uint64_t index = 0;
	unsigned dataType = DTNone;
	bool conditional = false;
};
struct Stage {
	std::string name;
	std::vector<StageArgument> arguments;
	std::vector<StageInput> inputs;
};

namespace detail {

struct StageMeaning : Meaning {
	explicit StageMeaning(Module &mod) : Meaning(mod) {}

	// "float", "half3", "packed_int4", "float4x3", "metal::array" ...: a scalar, vector or matrix by its name; false for the rest
	static bool plainType(const std::string &spelled, Type &t)
	{
		std::string s = spelled.compare(0, 7, "packed_") == 0 ? spelled.substr(7) : spelled;   // (a device says float3 for packed_float3)
		static const struct { const char *name; unsigned dt; } scalars[] = {
			{"float", DTFloat}, {"half", DTHalf}, {"int", DTInt}, {"uint", DTUInt}, {"short", DTShort}, {"ushort", DTUShort},
			{"char", DTChar}, {"uchar", DTUChar}, {"bool", DTBool}, {"long", DTLong}, {"ulong", DTULong},
		};
		size_t n = s.size();
		while (n && s[n - 1] >= '0' && s[n - 1] <= '9') n--;
		std::string tail = s.substr(n), base = s.substr(0, n);
		unsigned columns = 0;
		if (n > 2 && s[n - 1] == 'x' && s[n - 2] >= '2' && s[n - 2] <= '4') { columns = (unsigned)(s[n - 2] - '0'); base = s.substr(0, n - 2); }
		if (tail.size() > 1 || (columns && tail.empty())) return false;
		unsigned lanes = tail.empty() ? 1 : (unsigned)(tail[0] - '0');
		if (!tail.empty() && (lanes < 2 || lanes > 4)) return false;
		for (auto &c : scalars) {
			if (base != c.name) continue;
			if (columns) {
				if (c.dt != DTFloat && c.dt != DTHalf) return false;
				t.kind = Type::Matrix;
				t.dataType = (c.dt == DTFloat ? DTFloat2x2 : DTHalf2x2) + (columns - 2) * 3 + (lanes - 2);
			} else {
				t.kind = lanes == 1 ? Type::Scalar : Type::Vector;
				t.dataType = c.dt + lanes - 1;
			}
			return true;
		}
		return false;
	}
	// "texture2d_array<half, sample>", "depthcube<float, sample>", "array<texture2d<float, read>, 3>"
	static bool textureType(const std::string &spelled, Type &t)
	{
		size_t from = spelled.compare(0, 6, "array<") == 0 ? 6 : 0;
		size_t open = spelled.find('<', from), comma = spelled.find(", ", from), close = spelled.find('>', from);
		if (open == std::string::npos || comma == std::string::npos || close == std::string::npos || open > comma || comma > close) return false;
		std::string shape = spelled.substr(from, open - from), texel = spelled.substr(open + 1, comma - open - 1);
		size_t stem = shape.compare(0, 7, "texture") == 0 ? 7 : shape.compare(0, 5, "depth") == 0 ? 5 : 0;
		t.element = std::make_shared<Type>();
		if (!stem || shape.size() == stem || !plainType(texel, *t.element)) return false;
		t.kind = Type::Texture;
		t.dataType = DTTexture;
		t.textureKind = shape.substr(0, stem) + (shape[stem] == '_' ? "" : "_") + shape.substr(stem);   // as AirReflect.h spells it: texture_2d
		t.access = spelled.substr(comma + 2, close - comma - 2);
		return true;
	}
	// the operand after a key; nothing when the key is not there
	const MD *after(const MD *d, const char *key, size_t skip = 0) const
	{
		for (size_t i = 0; d && i < d->ops.size(); i++) {
			const MD *k = op(d, i);
			if (k && k->kind == MD::String && k->str == key) return op(d, i + 1 + skip);
		}
		return nullptr;
	}
	bool has(const MD *d, const char *key) const
	{
		for (size_t i = 0; d && i < d->ops.size(); i++) {
			const MD *k = op(d, i);
			if (k && k->kind == MD::String && k->str == key) return true;
		}
		return false;
	}
	bool structType(const MD *info, const std::string &name, Type &t, unsigned depth)
	{
		if (!info || info->kind != MD::Node) return m.fail("struct " + name + " without its members");
		if (depth > 16) return m.fail("struct " + name + " nested too deep");
		t.kind = Type::Struct;
		t.dataType = DTStruct;
		t.typeName = name;
		for (size_t i = 0; i < info->ops.size();) {
			std::string key, type;
			const MD *nested = nullptr;
			if (str(op(info, i), key)) {
				if (key != "air.struct_type_info") return m.fail("struct " + name + ": " + key + " where a member starts");
				nested = op(info, i + 1);
				i += 2;
			}
			Member mem;
			uint64_t size = 0, count = 0;
			if (!integer(op(info, i), mem.offset) || !integer(op(info, i + 1), size) || !integer(op(info, i + 2), count) ||
			    !str(op(info, i + 3), type) || !str(op(info, i + 4), mem.name))
				return m.fail("struct " + name + ": member " + std::to_string(t.members.size()) + " is not offset, size, elements, type, name");
			i += 5;
			auto one = std::make_shared<Type>();
			one->size = size;
			const MD *indirect = nullptr;            // of an argument buffer: its id, alone for a struct, else in a node with the rest
			if (str(op(info, i), key) && key == "air.indirect_argument") {
				indirect = op(info, i + 1);
				i += 2;
				if (!integer(nested ? indirect : after(indirect, "air.location_index"), mem.id)) return m.fail("struct " + name + ": " + mem.name + " has no id");
				t.argumentBuffer = true;
			}
			if (nested) {
				if (!structType(nested, type, *one, depth + 1)) return false;
			} else if (indirect && !has(indirect, "air.indirect_constant")) {
				uint64_t several = 0;
				if (!resourceType(indirect, type, *one, depth + 1)) return false;
				if (type.compare(0, 6, "array<") == 0) {        // array<texture2d<float>, 3>: `size` is that of the whole
					if (!integer(after(indirect, "air.location_index", 1), several) || !several) return m.fail("struct " + name + ": " + mem.name + " has no length");
					count = several;
					one->size = size /= several;
				}
			} else if (!plainType(type, *one)) {
				one->kind = Type::Void;      // a type this does not know: named, and MTLDataTypeNone, never a guess
				one->typeName = type;
			}
			if (indirect && !nested) one->ids = 1;
			if (count) {
				mem.type = std::make_shared<Type>();
				mem.type->kind = Type::Array;
				mem.type->dataType = DTArray;
				mem.type->count = count;
				mem.type->size = size;           // (of one element, which is the stride)
				mem.type->element = one;
				mem.type->ids = one->ids;
			} else {
				mem.type = one;
			}
			t.ids = std::max(t.ids, mem.id + (count ? count : 1) * one->ids);
			t.members.push_back(mem);
		}
		return true;
	}
	// what a buffer argument points to
	bool pointee(const MD *a, Type &t, unsigned depth)
	{
		std::string name;
		if (!str(after(a, "air.arg_type_name"), name)) return m.fail("a buffer without a type name");
		if (name == "void") { t.align = 4; return true; }
		if (!integer(after(a, "air.arg_type_size"), t.size) || !integer(after(a, "air.arg_type_align_size"), t.align))
			return m.fail("buffer of " + name + " without a size and an alignment");
		if (t.align < 4) t.align = 4;                    // (a device's least)
		if (has(a, "air.struct_type_info")) return structType(after(a, "air.struct_type_info"), name, t, depth);
		if (!plainType(name, t)) t.typeName = name;      // Void, MTLDataTypeNone: its size and alignment are known all the same
		return true;
	}
	bool resourceType(const MD *a, const std::string &spelled, Type &t, unsigned depth)
	{
		uint64_t size = t.size;
		if (has(a, "air.buffer") || has(a, "air.indirect_buffer")) {
			t.element = std::make_shared<Type>();
			if (!pointee(a, *t.element, depth)) return false;
			t.kind = Type::Pointer;
			t.dataType = DTPointer;
			t.access = has(a, "air.read_write") ? "read_write" : has(a, "air.write") ? "write" : "read";
		} else if (has(a, "air.texture")) {
			if (!textureType(spelled, t)) return m.fail("texture type " + spelled + " is not known");
		} else if (has(a, "air.sampler")) {
			t.kind = Type::Sampler;
			t.dataType = DTSampler;
		} else {
			return m.fail("an argument buffer's member that is no buffer, texture or sampler");
		}
		t.size = size;
		return true;
	}
	bool argument(const MD *a, Stage &s)
	{
		std::string spelled, tag;
		const bool conditional = has(a, "air.function_constant");
		if (has(a, "air.vertex_input")) {
			StageInput in;
			Type t;
			in.conditional = conditional;
			if (!integer(after(a, "air.location_index"), in.index)) return true;    // [[attribute(an expression)]]: which one is not known
			if (!str(after(a, "air.arg_type_name"), spelled) || !plainType(spelled, t)) return m.fail("vertex input of type " + spelled);
			(void)str(after(a, "air.arg_name"), in.name);
			in.dataType = t.dataType;
			s.inputs.push_back(in);
			return true;
		}
		const bool buffer = has(a, "air.buffer") || has(a, "air.indirect_buffer"), texture = has(a, "air.texture"), sampler = has(a, "air.sampler");
		if (!buffer && !texture && !sampler) return true;       // a varying, a position, a thread's number ...
		StageArgument arg;
		arg.conditional = conditional;
		if (!has(a, "air.location_index")) return m.fail("a resource without a location");
		if (!integer(after(a, "air.location_index"), arg.index)) return true;           // [[texture(an expression)]]
		if (!integer(after(a, "air.location_index", 1), arg.count) || !arg.count) return m.fail("a resource without a count");
		(void)str(after(a, "air.arg_name"), arg.name);
		arg.used = !has(a, "air.arg_unused");
		arg.access = has(a, "air.read_write") ? ReadWrite : has(a, "air.write") ? WriteOnly : ReadOnly;
		if (buffer) {
			uint64_t space = 0;
			if (!integer(after(a, "air.address_space"), space)) return m.fail("a buffer without an address space");
			arg.kind = space == 3 ? BindThreadgroup : BindBuffer;
			if (!pointee(a, arg.type, 0)) return false;
		} else if (texture) {
			arg.kind = BindTexture;
			if (!str(after(a, "air.arg_type_name"), spelled) || !textureType(spelled, arg.type)) return m.fail("texture type " + spelled + " is not known");
		} else {
			arg.kind = BindSampler;
			arg.type.kind = Type::Sampler;
			arg.type.dataType = DTSampler;
		}
		s.arguments.push_back(arg);
		return true;
	}
	// the functions of all three stages; `only`: that one alone
	bool stages(std::vector<Stage> &out, const char *only)
	{
		for (const char *kind : {"air.vertex", "air.fragment", "air.kernel"}) {
			auto it = m.named.find(kind);
			if (it == m.named.end()) continue;
			for (uint64_t id : it->second) {
				const MD *entry = id < m.md.size() ? &m.md[(size_t)id] : nullptr, *fn = op(entry, 0), *args = op(entry, 2);
				if (!fn || fn->kind != MD::Value || fn->value >= m.values.size() || !args || args->kind != MD::Node)
					return m.fail(std::string(kind) + " entry without a function and its arguments");
				Stage s;
				s.name = m.values[(size_t)fn->value].name;
				if (only && s.name != only) continue;
				for (size_t i = 0; i < args->ops.size(); i++)
					if (!argument(op(args, i), s)) { m.error = s.name + ": argument " + std::to_string(i) + ": " + m.error; return false; }
				out.push_back(s);
			}
		}
		return true;
	}
};

}   // namespace detail

// The function `name` of a library (as reflectLibrary takes one). False and `error` when the library cannot be read, has no such
// vertex, fragment or kernel function, or describes one of its arguments in a way not known above.
static inline bool reflectStage(const void *data, size_t size, const char *name, Stage &out, std::string &error)
{
	std::vector<Slice> slices;
	std::vector<Stage> found;
	bool ok = false;
	if (!librarySlices(data, size, name, slices, error)) return false;
	for (size_t i = 0; !ok && i < slices.size(); i++) {
		found.clear();
		ok = true;
		for (const ModuleAt &at : slices[i]) {
			detail::Module m;
			detail::Reader r(m);
			detail::StageMeaning mean(m);
			ok = ok && r.run(at.data, at.size) && mean.stages(found, name);
			if (!m.error.empty()) error = m.error;
		}
	}
	if (!ok) return false;
	if (found.size() != 1) { error = std::string("no vertex, fragment or kernel function ") + name; return false; }
	out = found[0];
	return true;
}

static inline std::string describe(const Stage &s)
{
	static const char *const kinds[] = {"buffer", "threadgroup", "texture", "sampler"};
	std::string t = "stage " + s.name;
	for (const StageInput &i : s.inputs)
		t += "\n  attribute " + std::to_string(i.index) + " " + i.name + ":" + std::to_string(i.dataType) + (i.conditional ? " conditional" : "");
	for (const StageArgument &a : s.arguments) {
		t += std::string("\n  ") + kinds[a.kind] + " " + std::to_string(a.index) + (a.count > 1 ? "+" + std::to_string(a.count) : "") + " " + a.name +
		     " access " + std::to_string(a.access) + (a.used ? "" : " unused") + (a.conditional ? " conditional" : "");
		if (a.kind <= BindThreadgroup) t += " size " + std::to_string(a.type.size) + " align " + std::to_string(a.type.align);
		t += " = " + describe(a.type);
	}
	return t;
}

}   // namespace airreflect
