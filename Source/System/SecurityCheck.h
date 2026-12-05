#pragma once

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
	};
} // namespace RTE
