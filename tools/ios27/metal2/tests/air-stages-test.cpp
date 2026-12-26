// tools/ios27/metal2/tests/air-stages-test.cpp: host test of AirStages.h (run air-stages-test.sh).
//   1. the hand-written module (air-stages/module.ll, as bytes in air-stages/fixture.h) reads as air-stages/expected.txt says.
//      Those lines are what a real device reports for the same functions: stage-reflection-test.sh compares the two on a Mac.
//   2. a description that is not of the known shape is refused with the reason, never guessed at
//   3. no prefix and no single damaged byte makes the reader crash or hang (run under the sanitizers by the script)
#include "../AirStages.h"
#include "air-stages/fixture.h"
#include <cstdio>
#include <fstream>
#include <iterator>

using namespace airreflect;
static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static const char *const names[] = {"vs", "fs", "buffers", "textures", "set", "sets", "fv"};

// the module with one of its metadata strings replaced by another of the same length
static std::vector<unsigned char> with(const std::string &from, const std::string &to)
{
	std::vector<unsigned char> v(fx_stages, fx_stages + sizeof fx_stages);
	unsigned count = 0;
	for (size_t i = 0; i + from.size() <= v.size(); i++)
		if (!memcmp(v.data() + i, from.data(), from.size())) { memcpy(v.data() + i, to.data(), to.size()); count++; }
	CHECK(count == 1 && from.size() == to.size(), "\"%s\" is in the module %u times, the test expects once", from.c_str(), count);
	return v;
}

int main(int, char **argv)
{
	std::ifstream f(argv[1]);
	std::string expected((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()), all;
	for (const char *name : names) {
		Stage s;
		std::string error;
		bool ok = reflectStage(fx_stages, sizeof fx_stages, name, s, error);
		CHECK(ok, "%s: refused: %s", name, error.c_str());
		all += describe(s) + "\n";
	}
	CHECK(all == expected, "the module reads as\n%s\nexpected\n%s", all.c_str(), expected.c_str());

	static const struct { const char *name, *from, *to, *error; } refused[] = {
		{"vs", "air.location_index", "air.locatiom_index", "vs: argument 4: a resource without a location"},
		{"vs", "air.arg_type_size", "air.arg_tipe_size", "vs: argument 4: buffer of U without a size and an alignment"},
		{"vs", "air.address_space", "air.adress__space", "vs: argument 4: a buffer without an address space"},
		{"fs", "texture2d<half, sample>", "texture2d<hulf, sample>", "fs: argument 2: texture type texture2d<hulf, sample> is not known"},
		{"set", "air.indirect_argument", "air.indirect_argumemt", "set: argument 0: struct Arg: air.indirect_argumemt where a member starts"},
		{"set", "air.sampler", "bir.sampler", "set: argument 0: an argument buffer's member that is no buffer, texture or sampler"},
	};
	for (auto &r : refused) {
		std::vector<unsigned char> v = with(r.from, r.to);
		Stage s;
		std::string error;
		bool ok = reflectStage(v.data(), v.size(), r.name, s, error);
		CHECK(!ok && error == r.error, "%s: with %s the reader said %s \"%s\", expected the refusal \"%s\"", r.name, r.to, ok ? "yes" : "no", error.c_str(), r.error);
	}
	{       // the stride of an array, which describe() does not print: float4 c[3] and Light lights[2] of U
		Stage s;
		std::string error;
		CHECK(reflectStage(fx_stages, sizeof fx_stages, "vs", s, error) && s.arguments[0].type.members[2].type->size == 16 &&
		      s.arguments[0].type.members[4].type->size == 32, "the strides of U: %s", error.c_str());
	}
	{       // how many ids an argument buffer's struct takes, and one element of its arrays, which describe() does not print either
		Stage s;
		std::string error;
		const bool ok = reflectStage(fx_stages, sizeof fx_stages, "sets", s, error);
		CHECK(ok, "sets: %s", error.c_str());
		const Type set = ok ? s.arguments[0].type : Type();
		auto ids = [&](size_t i) { return ok ? set.members[i].type->ids : 0; };
		CHECK(set.argumentBuffer && set.ids == 32 && ids(2) == 1 && ids(4) == 2 && ids(7) == 2 && ids(8) == 2 && ids(9) == 1, "ids: %u, of the arrays %u %u %u %u",
		      (unsigned)set.ids, (unsigned)ids(2), (unsigned)ids(7), (unsigned)ids(8), (unsigned)ids(9));
		CHECK(ok && set.members[2].type->size == 8 && set.members[12].type->size == 8 && set.members[7].type->size == 32, "strides in an argument buffer");
		CHECK(ok && set.members[0].type->access == "read_write" && set.members[6].type->access == "read" && !set.members[0].type->element->argumentBuffer &&
		      set.members[10].type->element->argumentBuffer, "what its pointers lead to");
	}
	Stage none;
	std::string error;
	CHECK(!reflectStage(fx_stages, sizeof fx_stages, "absent", none, error) && error == "no vertex, fragment or kernel function absent", "absent: %s", error.c_str());
	CHECK(!reflectStage(nullptr, 0, "vs", none, error), "no data");
	{       // a member of a type this does not know is named and typeless, and what follows it is still right
		std::vector<unsigned char> v = with("half3x3", "quad3x3");
		Stage s;
		CHECK(reflectStage(v.data(), v.size(), "buffers", s, error) && s.arguments.size() == 11 && s.arguments[0].type.members[0].type->members[9].type->dataType == DTNone &&
		      s.arguments[0].type.members[0].type->members[10].offset == 120, "a member of an unknown type: %s", error.c_str());
	}

	unsigned read = 0;
	for (const char *name : {"vs", "buffers"}) {
		for (size_t n = 0; n < sizeof fx_stages; n++) {
			std::vector<unsigned char> v(fx_stages, fx_stages + n);     // its own allocation: a read past the end is a sanitizer report
			Stage s;
			read += reflectStage(v.data(), v.size(), name, s, error);
		}
		std::vector<unsigned char> v(fx_stages, fx_stages + sizeof fx_stages);
		for (size_t i = 0; i < v.size(); i++)
			for (unsigned char x : {(unsigned char)0xff, (unsigned char)0x01, (unsigned char)0x80}) {
				v[i] ^= x;
				Stage s;
				read += reflectStage(v.data(), v.size(), name, s, error);
				v[i] ^= x;
			}
	}
	if (failures) { printf("air-stages-test: %d FAILED\n", failures); return 1; }
	printf("air-stages-test: 7 functions read as a device reports them, 6 refusals, every prefix and damaged byte (%u still read)\n", read);
	return 0;
}
