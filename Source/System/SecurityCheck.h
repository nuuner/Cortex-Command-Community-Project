#pragma once

#include <string>

namespace RTE {

	/// Runs the checks that what the other machine in a multiplayer game sends can't run code or touch files here, for -check-security. They need the data modules loaded.
	class SecurityCheck {

	public:
		/// Asks for the checks to run once the data modules are loaded, instead of the game.
		static void Request() { s_Requested = true; }

		/// Tells whether the checks were asked for.
		/// @return Whether they were.
		static bool IsRequested() { return s_Requested; }

		/// Runs every check, printing each case that fails.
		/// @return Whether all of them passed.
		static bool Run();

	private:
		static bool s_Requested; //!< Whether the checks were asked for.

		/// Writes a copy of a preset as a correction sends it to the other machine.
		/// @param type The preset's class.
		/// @param presetName The preset's name, or empty for the first one of that class in Base.rte.
		/// @return The text, or empty if there is no such preset.
		static std::string CopyText(const std::string& type, const std::string& presetName = "");

		/// Checks that strict reading refuses what the other machine shouldn't be able to send, and still reads a real copy.
		/// @return Whether all the cases passed.
		static bool CheckStrictReading();

		/// Checks that a control scheme survives being written as fixed fields and read back, and that lines out of range are refused.
		/// @return Whether all the cases passed.
		static bool CheckControlSchemeFields();

		/// Checks that messages over the datagram size split into pieces that join back, and that pieces from the other machine can't break the joining.
		/// @return Whether all cases passed.
		static bool CheckFragments();
		/// Checks that the lobby server's replies are read as the server writes them and nothing else, and that the requests are formed as the server reads them.
		/// @return Whether all cases passed.
		static bool CheckLobbyServerMessages();

		/// Checks that input lines from the other machine with huge or non-number mouse values change nothing.
		/// @return Whether every case passed.
		static bool CheckInputLines();

		/// Checks, in the master Lua state, that the stock scripts' parser reads what SaveLoadHandler writes as loadstring did, and refuses anything else.
		/// @return Whether all the cases passed.
		static bool CheckLiteralParser();

		/// Checks that the Lua states are locked down the way a multiplayer game leaves them: no system libraries, bytecode or file writing. Run last, since it locks this process down.
		/// @return Whether all the cases passed.
		static bool CheckLockDown();

		/// Checks that names with comment marks or "=" in them survive a save to Settings.ini and a load, with the setting after them intact.
		/// @return Whether all the cases passed.
		static bool CheckSettingsNames();
	};
} // namespace RTE
