#pragma once

#include "Constants.h"
#include "InputMapping.h"
#include "Vector.h"

#include "SDL3/SDL_joystick.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace RTE {

	/// What this machine's input does in one simulation update that is yet to apply it.
	struct PendingInputUpdate {
		Vector MouseMotion; //!< The mouse's relative motion in the update, summed.
		std::optional<Vector> MousePosition; //!< Where the mouse was last in the update, in window pixels, if it moved.
		std::array<bool, InputElements::INPUT_COUNT> Pressed{}; //!< The input elements pressed in the update.
		std::array<bool, InputElements::INPUT_COUNT> Released{}; //!< The input elements released in the update.
		std::array<bool, InputElements::INPUT_COUNT> Held{}; //!< The input elements held at the end of the update.
		std::array<bool, MouseButtons::MAX_MOUSE_BUTTONS> MousePressed{}; //!< The mouse buttons pressed in the update. Controller reads these directly for a mouse player's primary and secondary presses.
		std::array<bool, MouseButtons::MAX_MOUSE_BUTTONS> MouseReleased{}; //!< The mouse buttons released in the update.
	};

	/// Reads this machine's input that the simulation hasn't applied yet, so that the drawing side can show what it will do.
	/// It follows the same rules as UInputMan for which input elements are held, so that what it says matches what the simulation will see.
	class PendingInput {

	public:
		/// Works out what each pending update's input lines do to the local player's input elements.
		/// @param linesPerUpdate The input lines of each pending update, in order, as InputRecorder::EventToLine writes them.
		/// @param device The device the player's input scheme uses.
		/// @param mappings The player's input mappings.
		/// @param joystick The player's joystick, whose lines are read when the device is a gamepad. Other joysticks' lines are left out.
		/// @param heldAtStart Which input elements the simulation has held before the first pending update.
		/// @return One entry per pending update.
		static std::vector<PendingInputUpdate> Read(const std::vector<std::vector<std::string>>& linesPerUpdate, InputDevice device, const std::array<InputMapping, InputElements::INPUT_COUNT>& mappings, SDL_JoystickID joystick, const std::array<bool, InputElements::INPUT_COUNT>& heldAtStart);

		/// Reads the local player's pending input in a lockstep game.
		/// @return One entry per pending update, or none when lockstep isn't active.
		static std::vector<PendingInputUpdate> ReadLocal();

		/// Checks Read against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool Check();
	};
} // namespace RTE
