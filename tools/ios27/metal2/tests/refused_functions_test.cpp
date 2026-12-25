// SPDX-License-Identifier: MIT
// tools/ios27/metal2/tests/refused_functions_test.cpp: host test of RefusedFunctions.h (run refused-functions-test.sh).
#include "RefusedFunctions.h"
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

static int failures;
#define CHECK(c, what) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

int main()
{
	unsigned char one[32], two[32];
	memset(one, 0, sizeof one);             // zero bytes in the hash are part of the key
	memset(two, 0, sizeof two);
	two[31] = 1;
	auto key = [](const unsigned char *hash, const char *name) { return SweetRefusedFunctions::key(hash, 32, name); };

	SweetRefusedFunctions table;
	CHECK(!table.has(key(one, "f")), "a function nobody asked for is refused");
	table.add(key(one, "f"));
	CHECK(table.has(key(one, "f")), "a refusal is forgotten");
	CHECK(!table.has(key(two, "f")), "another library's function of the same name is refused");
	CHECK(!table.has(key(one, "g")) && !table.has(key(one, "")) && !table.has(key(one, "ff")), "another function of the same library is refused");

	for (size_t i = 0; i < SweetRefusedFunctions::Most * 5 / 2; i++) {
		const std::string k = key(two, std::to_string(i).c_str());
		table.add(k);
		CHECK(table.has(k), "the refusal just added is gone");
	}
	size_t kept = 0;
	for (size_t i = 0; i < SweetRefusedFunctions::Most * 5 / 2; i++) kept += table.has(key(two, std::to_string(i).c_str()));
	CHECK(kept <= SweetRefusedFunctions::Most, "the table grows without an end");
	CHECK(kept >= SweetRefusedFunctions::Most / 2, "a table that holds next to nothing");

	SweetRefusedFunctions shared;
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; t++)
		threads.emplace_back([&, t] {
			for (int i = 0; i < 3000; i++) {
				shared.add(key(one, std::to_string(t * 10000 + i).c_str()));
				(void)shared.has(key(one, std::to_string(i).c_str()));
			}
		});
	for (std::thread &t : threads) t.join();

	if (failures) return 1;
	printf("refused-functions-test: kept by library and name, bounded, asked from four threads\n");
	return 0;
}
