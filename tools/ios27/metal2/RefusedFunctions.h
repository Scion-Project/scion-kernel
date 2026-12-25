// SPDX-License-Identifier: MIT
// tools/ios27/metal2/RefusedFunctions.h: the functions that -[MTLLibrary newFunctionWithName:] has refused in this process
// (NativeBridgeMetalFrontend.mm). Plain C++17; host test tests/refused-functions-test.sh.
//
// To refuse a function costs as much as to make one: the whole module is read before it is known that the function needs
// constants or uses something the compiler does not have, up to 0.4 s for the largest libraries. VFX and SceneKit ask for the
// same refused functions again for every material. What a function is refused for lies in the library's bytes, which are the key
// (their SHA-256, then the name), so that a second library object made of the same bytes is answered as well.
//
// After danstronics' NativeBridgeMetalFrontend.mm (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026), which
// remembers refusals and functions in one table; a function made is the runtime's to give out again, not this table's.
#pragma once
#include <mutex>
#include <string>
#include <unordered_set>

class SweetRefusedFunctions {
public:
	// The table is emptied when it is full: it is a saving, and a process that asks for more names than this has another trouble.
	static constexpr size_t Most = 1024;

	static std::string key(const void *hash, size_t size, const char *name)
	{
		return std::string((const char *)hash, size) + name;
	}
	bool has(const std::string &key)
	{
		std::lock_guard<std::mutex> lock(_mutex);
		return _keys.count(key) != 0;
	}
	void add(const std::string &key)
	{
		std::lock_guard<std::mutex> lock(_mutex);
		if (_keys.size() >= Most) _keys.clear();
		_keys.insert(key);
	}

private:
	std::mutex _mutex;
	std::unordered_set<std::string> _keys;
};
