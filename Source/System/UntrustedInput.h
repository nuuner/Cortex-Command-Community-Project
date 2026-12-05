#pragma once

#include <string_view>

namespace RTE {

	/// Checks for what comes from the other machine in a multiplayer game, which can be anything a modified game sends: names that get pasted into Lua, paths to files, and numbers.
	class UntrustedInput {

	public:
		static constexpr float c_FloatLimit = 1.0e7F; //!< The biggest float taken from the other machine. A float's steps are still under a full turn here, so angle loops end, and it is far inside an int.
		static constexpr double c_DoubleLimit = 1.0e15; //!< The biggest double taken from the other machine.

		/// Tells whether a name can be pasted into Lua code as a name and nothing else.
		/// @param name The name.
		/// @return Whether it is letters, digits and underscores, not starting with a digit, at most 128 long, and not a Lua keyword.
		static bool IsPlainLuaIdentifier(std::string_view name);

		/// Tells whether a Lua class name read from data can be pasted into Lua code, and says on the console why its script isn't run if not. Data from the other machine can name anything here.
		/// @param luaClassName The class name.
		/// @return Whether it is a plain Lua identifier.
		static bool IsRunnableLuaClassName(std::string_view luaClassName);

		/// Tells whether a path names a file inside one of the loaded modules.
		/// @param path The path, as written in data: with or without Data/, Mods/ or Userdata/ in front, with either kind of slash.
		/// @param requiredExtension What the path has to end in, ignoring case, or empty for anything.
		/// @return Whether the path starts with a loaded module's folder, goes into it, and has no empty, "." or ".." part, no leading slash and no drive.
		static bool IsSafeModulePath(std::string_view path, std::string_view requiredExtension = {});

		/// Tells whether a float from the other machine is a number and no bigger than c_FloatLimit either way.
		/// @param value The float.
		/// @return Whether it is safe to use.
		static bool IsSafeFloat(float value);

		/// Tells whether a double from the other machine is a number and no bigger than c_DoubleLimit either way.
		/// @param value The double.
		/// @return Whether it is safe to use.
		static bool IsSafeDouble(double value);

		/// Checks the above against cases with known answers, printing each one that fails.
		/// @return Whether all the cases passed.
		static bool Check();
	};
} // namespace RTE
