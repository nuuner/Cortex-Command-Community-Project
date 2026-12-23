#include "PortableMathCheck.h"

#include "DeterminismChecker.h"

#include "lua.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <string>
#include <vector>

using namespace RTE;

namespace {
	// The combined hashes of all the functions' results, the same on every platform. They only change along with the inputs or functions below, or PortableMath itself.
	constexpr uint64_t c_ExpectedCpp = 0x824f17061bd8f01c;
	constexpr uint64_t c_ExpectedLua = 0x494ccfe82430516f;

	std::vector<double> MakeInputs() {
		std::vector<double> inputs = {0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 2.0, 10.0, 0x1p-30, -0x1p-30, 0x1p-1022, 0x1p52, 0x1p100, -0x1p100, 700.0, -700.0, 800.0, -800.0};
		uint64_t state = 1;
		while (inputs.size() < 10000) {
			state = state * 6364136223846793005ULL + 1442695040888963407ULL;
			// From integers and powers of two, so that the inputs themselves are exact. Most are of the sizes that angles and distances have.
			double value = static_cast<double>(static_cast<int64_t>(state) >> 11) * 0x1p-52;
			inputs.push_back(value * static_cast<double>(1 << (inputs.size() % 12)));
		}
		return inputs;
	}

	void AddResult(StateHasher& hasher, double value) {
		// Processors set the sign and payload of not-a-number differently, and nothing in the game looks at them.
		hasher.Add(std::isnan(value) ? ~uint64_t(0) : std::bit_cast<uint64_t>(value));
	}

	/// The hash of one function's results, which also goes into the combined one.
	class Results {
	public:
		template <typename Function> void AddFunction(const std::string& name, size_t count, Function&& resultAt) {
			StateHasher hasher;
			for (size_t i = 0; i < count; ++i) {
				AddResult(hasher, resultAt(i));
			}
			m_Total.Add(hasher.GetHash());
			m_Report += std::format("  {} {:016x}\n", name, hasher.GetHash());
		}

		bool Matches(const char* what, uint64_t expected) const {
			if (m_Total.GetHash() == expected) {
				return true;
			}
			std::cout << std::format("FAILED: {} math came out as {:016x} instead of {:016x}:\n{}", what, m_Total.GetHash(), expected, m_Report) << std::flush;
			return false;
		}

	private:
		StateHasher m_Total;
		std::string m_Report;
	};

	bool CheckCpp(const std::vector<double>& inputs) {
		Results results;
		// Volatile, so that the compiler can't work any of it out by itself.
		auto one = [&](const std::string& name, auto function) {
			results.AddFunction(name, inputs.size(), [&](size_t i) { volatile double x = inputs[i]; return function(double(x)); });
			results.AddFunction(name + "f", inputs.size(), [&](size_t i) { volatile float x = static_cast<float>(inputs[i]); return static_cast<double>(function(float(x))); });
		};
		auto two = [&](const std::string& name, auto function) {
			results.AddFunction(name, inputs.size(), [&](size_t i) { volatile double x = inputs[i], y = inputs[inputs.size() - 1 - i]; return function(double(x), double(y)); });
			results.AddFunction(name + "f", inputs.size(), [&](size_t i) { volatile float x = static_cast<float>(inputs[i]), y = static_cast<float>(inputs[inputs.size() - 1 - i]); return static_cast<double>(function(float(x), float(y))); });
		};
		one("sin", [](auto x) { return std::sin(x); });
		one("cos", [](auto x) { return std::cos(x); });
		one("tan", [](auto x) { return std::tan(x); });
		one("asin", [](auto x) { return std::asin(x); });
		one("acos", [](auto x) { return std::acos(x); });
		one("atan", [](auto x) { return std::atan(x); });
		one("exp", [](auto x) { return std::exp(x); });
		one("log", [](auto x) { return std::log(x); });
		one("log2", [](auto x) { return std::log2(x); });
		one("log10", [](auto x) { return std::log10(x); });
		one("sinh", [](auto x) { return std::sinh(x); });
		one("cosh", [](auto x) { return std::cosh(x); });
		one("tanh", [](auto x) { return std::tanh(x); });
		// Compilers turn the two of the same angle into one call of another function.
		one("sin and cos", [](auto x) { return std::sin(x) * 3 + std::cos(x); });
		// These are exact by the standard, so they only have to not get broken.
		one("sqrt", [](auto x) { return std::sqrt(x); });
		one("floor", [](auto x) { return std::floor(x); });
		one("round", [](auto x) { return std::round(x); });
		two("atan2", [](auto x, auto y) { return std::atan2(x, y); });
		two("pow", [](auto x, auto y) { return std::pow(x, y); });
		two("fmod", [](auto x, auto y) { return std::fmod(x, y); });
		return results.Matches("C++", c_ExpectedCpp);
	}

	bool CheckLua(const std::vector<double>& inputs, bool useJIT) {
		constexpr const char* script = R"lua(
			local inputs, useJIT = ...
			if useJIT then jit.on() else jit.off() end
			local count = #inputs
			local names, results = {}, {}
			-- A chunk of its own for each function, so that each gets compiled by itself.
			local function run(name, expression)
				local loop = loadstring("local inputs, count = ... local out = {} for i = 1, count do local x, y = inputs[i], inputs[count + 1 - i] out[i] = " .. expression .. " end return out")
				names[#names + 1] = name
				results[#results + 1] = loop(inputs, count)
			end
			for _, name in ipairs({"sin", "cos", "tan", "asin", "acos", "atan", "exp", "log", "log10", "sinh", "cosh", "tanh", "sqrt", "floor"}) do
				run(name, "math." .. name .. "(x)")
			end
			-- Only the compiled one gives negative zero, which adding zero gets rid of.
			run("ceil", "math.ceil(x) + 0")
			run("atan2", "math.atan2(x, y)")
			run("fmod", "math.fmod(x, y)")
			run("pow", "math.pow(x, y)")
			for _, expression in ipairs({"x ^ y", "x ^ 2", "x ^ 3", "x ^ -1", "x ^ 0.5", "2 ^ x", "x % y", "math.log(x, 2)"}) do
				run(expression, expression)
			end
			return names, results
		)lua";
		lua_State* state = luaL_newstate();
		luaL_openlibs(state);
		bool loaded = luaL_loadstring(state, script) == 0;
		if (loaded) {
			lua_createtable(state, static_cast<int>(inputs.size()), 0);
			for (size_t i = 0; i < inputs.size(); ++i) {
				lua_pushnumber(state, inputs[i]);
				lua_rawseti(state, -2, static_cast<int>(i + 1));
			}
			lua_pushboolean(state, useJIT);
			loaded = lua_pcall(state, 2, 2, 0) == 0;
		}
		if (!loaded) {
			std::cout << "FAILED: the Lua math check didn't run: " << lua_tostring(state, -1) << std::endl;
			lua_close(state);
			return false;
		}
		Results results;
		for (int function = 1; function <= static_cast<int>(lua_objlen(state, 1)); ++function) {
			lua_rawgeti(state, 1, function);
			lua_rawgeti(state, 2, function);
			results.AddFunction(lua_tostring(state, 3), inputs.size(), [&](size_t i) {
				lua_rawgeti(state, 4, static_cast<int>(i + 1));
				double value = lua_tonumber(state, -1);
				lua_pop(state, 1);
				return value;
			});
			lua_settop(state, 2);
		}
		lua_close(state);
		return results.Matches(useJIT ? "compiled Lua" : "interpreted Lua", c_ExpectedLua);
	}
} // namespace

bool PortableMathCheck::Check() {
	const std::vector<double> inputs = MakeInputs();
	bool cppPassed = CheckCpp(inputs);
	bool interpretedPassed = CheckLua(inputs, false);
	bool compiledPassed = CheckLua(inputs, true);
	return cppPassed && interpretedPassed && compiledPassed;
}
