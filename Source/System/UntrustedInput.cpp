#include "UntrustedInput.h"

#include "ConsoleMan.h"
#include "PresetMan.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

using namespace RTE;

namespace {
	bool EndsWithIgnoringCase(std::string_view text, std::string_view ending) {
		return text.size() >= ending.size() && std::equal(ending.begin(), ending.end(), text.end() - static_cast<std::ptrdiff_t>(ending.size()), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
	}
} // namespace

bool UntrustedInput::IsPlainLuaIdentifier(std::string_view name) {
	static constexpr std::array<std::string_view, 22> keywords{"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
	auto isNameCharacter = [](char character) { return std::isalnum(static_cast<unsigned char>(character)) || character == '_'; };
	return !name.empty() && name.size() <= 128 && !std::isdigit(static_cast<unsigned char>(name[0])) && std::all_of(name.begin(), name.end(), isNameCharacter) && std::find(keywords.begin(), keywords.end(), name) == keywords.end();
}

bool UntrustedInput::IsRunnableLuaClassName(std::string_view luaClassName) {
	if (IsPlainLuaIdentifier(luaClassName)) {
		return true;
	}
	g_ConsoleMan.PrintString("ERROR: \"" + std::string(luaClassName.substr(0, 64)) + "\" isn't a Lua class name, so its script isn't run.");
	return false;
}

bool UntrustedInput::IsSafeModulePath(std::string_view path, std::string_view requiredExtension) {
	std::string generic(path);
	std::replace(generic.begin(), generic.end(), '\\', '/');
	if (generic.empty() || generic.front() == '/' || generic.find(':') != std::string::npos || (!requiredExtension.empty() && !EndsWithIgnoringCase(generic, requiredExtension))) {
		return false;
	}
	std::vector<std::string_view> parts;
	for (std::string_view rest = generic;;) {
		size_t slash = rest.find('/');
		parts.push_back(rest.substr(0, slash));
		if (slash == std::string_view::npos) {
			break;
		}
		rest.remove_prefix(slash + 1);
	}
	if (parts.front() == "Data" || parts.front() == "Mods" || parts.front() == "Userdata") {
		parts.erase(parts.begin());
	}
	if (parts.size() < 2 || !EndsWithIgnoringCase(parts.front(), ".rte") || g_PresetMan.GetModuleID(std::string(parts.front())) < 0) {
		return false;
	}
	return std::none_of(parts.begin(), parts.end(), [](std::string_view part) { return part.empty() || part == "." || part == ".."; });
}

bool UntrustedInput::IsSafeFloat(float value) {
	return std::isfinite(value) && std::abs(value) <= c_FloatLimit;
}

bool UntrustedInput::IsSafeDouble(double value) {
	return std::isfinite(value) && std::abs(value) <= c_DoubleLimit;
}

bool UntrustedInput::Check() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};

	expect("plain identifiers", IsPlainLuaIdentifier("Duel") && IsPlainLuaIdentifier("_x1") && IsPlainLuaIdentifier(std::string(128, 'a')));
	for (std::string_view bad: {"", "1a", "a b", "a;b", "a.b", "a\n", "end", "goto", "nil"}) {
		expect("not an identifier: " + std::string(bad), !IsPlainLuaIdentifier(bad));
	}
	expect("identifier too long", !IsPlainLuaIdentifier(std::string(129, 'a')));

	for (std::string_view good: {"Base.rte/Actors/a.png", "Data/Base.rte/a.lua", "Base.rte\\Scripts\\a.lua"}) {
		expect("module path: " + std::string(good), IsSafeModulePath(good));
	}
	for (std::string_view bad: {"", "Base.rte", "/etc/passwd", "C:/a.lua", "C:a.lua", "\\\\server\\a.lua", "Base.rte/../../a.lua", "../a.lua", "Base.rte/./a.lua", "Base.rte//a.lua", "NotLoaded.rte/a.lua", "Data/../Base.rte/a.lua"}) {
		expect("not a module path: " + std::string(bad), !IsSafeModulePath(bad));
	}
	expect("script extension", IsSafeModulePath("Base.rte/a.LUA", ".lua") && !IsSafeModulePath("Base.rte/Index.ini", ".lua"));

	expect("float limits", IsSafeFloat(1.0e7F) && IsSafeFloat(-1.0e7F) && !IsSafeFloat(2.0e7F) && !IsSafeFloat(NAN) && !IsSafeFloat(INFINITY));
	expect("double limits", IsSafeDouble(1.0e15) && !IsSafeDouble(1.0e16) && !IsSafeDouble(NAN));
	return allPassed;
}
