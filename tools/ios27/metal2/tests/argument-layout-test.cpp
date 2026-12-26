// tools/ios27/metal2/tests/argument-layout-test.cpp: host test of ArgumentLayout.h (run argument-layout-test.sh). The numbers are those
// of a real device's encoder (Apple M1, macOS 27.0.1); argument-encoder-test.sh asks it again, on a Mac.
#include "../AirStages.h"
#include "../ArgumentLayout.h"
#include "air-stages/fixture.h"
#include <cstdio>

using namespace airreflect;
static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// "3b0 5t8 ...": every id with its kind and its byte, then length and alignment
static std::string words(const ArgumentLayout &l, uint64_t most)
{
	std::string s;
	for (uint64_t id = 0; id < most; id++) {
		uint64_t at = 0;
		const ArgumentPlace *p = l.find(id, &at);
		if (p) s += std::to_string(id) + "btsc"[p->kind] + std::to_string(at) + (p->set ? "* " : " ");
	}
	return s + std::to_string(l.size) + "/" + std::to_string(l.align);
}
static void is(const char *what, const std::string &got, const std::string &wanted) { CHECK(got == wanted, "%s:\n   %s\n   expected\n   %s", what, got.c_str(), wanted.c_str()); }

static std::string wants(const std::vector<ArgumentWanted> &w)
{
	ArgumentLayout l;
	std::string error;
	return layoutOfDescriptors(w, l, error) ? words(l, 64) : "refused: " + error;
}

int main()
{
	Stage s;
	std::string error;
	CHECK(reflectStage(fx_stages, sizeof fx_stages, "sets", s, error) && s.arguments.size() == 2, "sets: %s", error.c_str());
	if (failures) return 1;
	const ArgumentLayout sets = layoutOfSet(s.arguments[0].type);
	is("the set of sample.metal's sets()", words(sets, 64),
	   "3b0 5t8 6t16 7t24 10c32 11c48 12c64 13s80 14b88 15c96 16c112 17c128 18c144 19t160 20c168 21t176 22c184 23c192 24c196 25c200 26b208* 27c216 28b224 29b232 30s240 31s248 256/16");
	uint64_t at;
	const ArgumentPlace *deeper = sets.find(26, &at);
	if (deeper && deeper->set) is("the set it leads to", words(layoutOfSet(*deeper->set), 64), "0t0 1b8 2s16 24/8");

	is("descriptors", wants({{0, DTPointer}, {1, DTTexture, 3}, {4, DTFloat}, {5, DTFloat + 3}, {6, DTFloat + 2}, {7, DTHalf}, {8, DTSampler}, {9, DTFloat, 4}, {20, DTFloat2x2 + 8}}),
	   "0b0 1t8 2t16 3t24 4c32 5c48 6c64 7c80 8s88 9c96 10c100 11c104 12c108 20c112 176/16");
	is("in the order given, not that of the indices", wants({{7, DTPointer}, {2, DTTexture}}), "2t8 7b0 16/8");
	is("a block of numbers aligned to 64", wants({{0, DTPointer}, {1, DTFloat, 0, 64}, {2, DTFloat}}), "0b0 1c64 2c68 72/8");
	is("a length rounded up", wants({{0, DTPointer}, {1, DTFloat}}), "0b0 1c8 16/8");
	is("matrices", wants({{0, DTHalf}, {1, DTFloat2x2 + 2}, {2, DTHalf2x2 + 2}, {3, DTChar + 2}, {4, DTFloat2x2 + 4}}), "0c0 1c16 2c48 3c64 4c80 128/16");
	is("no arguments", wants({}), "0/0");
	is("an index twice", wants({{1, DTTexture, 4}, {3, DTFloat}}), "refused: index 3 is given twice");
	is("a render pipeline", wants({{2, 78}}), "refused: index 2 is of data type 78");
	is("an alignment that is none", wants({{2, DTFloat, 0, 48}}), "refused: index 2 is aligned to 48");
	is("too many", wants({{2, DTFloat, 1ull << 60}}), "refused: index 2 has 1152921504606846976 elements");
	if (failures) { printf("argument-layout-test: %d FAILED\n", failures); return 1; }
	printf("argument-layout-test: a function's argument buffer, the one inside it, and lists of descriptors lie as on a real device; 4 refusals\n");
	return 0;
}
