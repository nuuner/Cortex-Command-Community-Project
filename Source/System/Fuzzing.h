#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	/// Feeds made-up input to everything that reads what the other machine in a multiplayer game sends, for -fuzz and -fuzz-replay.
	/// -fuzz needs a build made with -Dfuzzing=true, which links libFuzzer. -fuzz-replay runs the files in a folder through a target in any build.
	class Fuzzing {

	public:
		/// Asks for a target to be fuzzed or replayed.
		/// @param target The target's name.
		/// @param args For -fuzz, libFuzzer's arguments. For -fuzz-replay, the folder of inputs.
		/// @param replay Whether to replay the folder rather than fuzz.
		/// @param command For -fuzz, the game's path and its own arguments, which the jobs that libFuzzer's -fork starts are run with.
		static void Request(const std::string& target, std::vector<std::string> args, bool replay, std::vector<std::string> command = {});

		/// Tells whether a target was asked for.
		/// @return Whether one was.
		static bool IsRequested() { return !s_Target.empty(); }

		/// Runs a target that needs no game, once the data modules are loaded.
		/// @return The exit code, or -1 if the target needs a game, which then starts.
		static int RunAfterDataLoad();

		/// Runs a target that needs a game, at the start of each simulation update.
		static void BeginSimUpdate();

		/// Runs one input through a target.
		/// @param target The target's name.
		/// @param data The input.
		/// @param size How long it is.
		/// @return 0, as libFuzzer wants.
		static int RunOne(std::string_view target, const uint8_t* data, size_t size);

		/// Saves something that the other machine sent as a starting input for fuzzing, if CCCP_FUZZ_SEEDS names a folder. Only the first 200 of each target are kept.
		/// @param target The target it's for.
		/// @param data What was sent.
		static void SaveSeed(std::string_view target, std::string_view data);

	private:
		static std::string s_Target; //!< The target asked for, or empty.
		static std::vector<std::string> s_Args; //!< libFuzzer's arguments, or the folder to replay.
		static bool s_Replay; //!< Whether to replay rather than fuzz.
		static std::vector<std::string> s_Command; //!< The game's path and its own arguments, for -fork's jobs.

		/// Runs libFuzzer on s_Target, or replays every file in the folder through it.
		/// @return The exit code.
		static int FuzzOrReplayEach();
	};
} // namespace RTE
