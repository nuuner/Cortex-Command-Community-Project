#include "PendingInput.h"

#include "InputScheme.h"
#include "NetLockstep.h"
#include "RTETools.h"
#include "UInputMan.h"

#include <cmath>
#include <format>
#include <map>
#include <iostream>

using namespace RTE;

namespace {
	/// A key or button as UInputMan keeps it: whether it is down, and whether an input event changed that in the current update.
	struct ButtonState {
		bool Down = false;
		bool Changed = false;
	};

	/// The same thresholds as UInputMan, which turn a stick axis into a digital direction with some give, so that it doesn't flicker about the edge.
	constexpr int c_AxisDigitalPressedThreshold = 16384;
	constexpr int c_AxisDigitalReleasedThreshold = 8192;

	/// Gets the digital direction a stick direction mapping stands for, as UInputMan::GetJoystickDirectionState reads it.
	int DigitalDirectionOf(const InputMapping& mapping) {
		return mapping.GetDirection() == JoyDirections::JOYDIR_ONE ? -1 : 1;
	}
} // namespace

std::vector<PendingInputUpdate> PendingInput::Read(const std::vector<std::vector<std::string>>& linesPerUpdate, InputDevice device, const std::array<InputMapping, InputElements::INPUT_COUNT>& mappings, SDL_JoystickID joystick, const std::array<bool, InputElements::INPUT_COUNT>& heldAtStart) {
	const bool usesKeyboard = device == InputDevice::DEVICE_KEYB_ONLY || device == InputDevice::DEVICE_MOUSE_KEYB;
	const bool usesMouse = device == InputDevice::DEVICE_MOUSE_KEYB;
	const bool usesGamepad = device >= InputDevice::DEVICE_GAMEPAD_1;
	// As UInputMan::GetInputElementState: a mouse player's aim up and down aren't read from the keyboard.
	auto readsKeyFor = [&](int element) { return usesKeyboard && !(usesMouse && (element == InputElements::INPUT_AIM_UP || element == InputElements::INPUT_AIM_DOWN)); };

	// Only the keys and buttons the mappings use matter, and each starts as held if an element it is mapped to is.
	std::map<int, ButtonState> keys;
	std::map<int, ButtonState> mouseButtons;
	std::map<int, ButtonState> joyButtons;
	std::map<int, int> axisDigital;
	std::map<int, int> axisValue;
	for (int element = 0; element < InputElements::INPUT_COUNT; ++element) {
		const InputMapping& mapping = mappings[element];
		if (readsKeyFor(element) && mapping.GetKey() != 0) {
			keys[mapping.GetKey()].Down |= heldAtStart[element];
		}
		if (usesMouse && mapping.GetMouseButton() > MouseButtons::MOUSE_NONE) {
			mouseButtons[mapping.GetMouseButton()].Down |= heldAtStart[element];
		}
		if (usesGamepad && mapping.GetJoyButton() >= 0) {
			joyButtons[mapping.GetJoyButton()].Down |= heldAtStart[element];
		}
		if (usesGamepad && mapping.JoyDirMapped()) {
			int& digital = axisDigital[mapping.GetAxis()];
			if (heldAtStart[element]) {
				digital = DigitalDirectionOf(mapping);
			}
		}
	}
	// A mouse player's primary and secondary presses are read from the left and right buttons directly.
	if (usesMouse) {
		mouseButtons[MouseButtons::MOUSE_LEFT];
		mouseButtons[MouseButtons::MOUSE_RIGHT];
	}

	auto applyEvent = [](std::map<int, ButtonState>& buttons, int button, bool down) {
		if (auto found = buttons.find(button); found != buttons.end()) {
			found->second.Changed = down != found->second.Down;
			found->second.Down = down;
		}
	};

	std::vector<PendingInputUpdate> updates;
	for (const std::vector<std::string>& lines: linesPerUpdate) {
		PendingInputUpdate& update = updates.emplace_back();
		for (auto* buttons: {&keys, &mouseButtons, &joyButtons}) {
			for (auto& [button, state]: *buttons) {
				state.Changed = false;
			}
		}
		std::map<int, int> axisChange;

		for (const std::string& line: lines) {
			unsigned int which = 0;
			int code = 0;
			int value = 0;
			float x = 0;
			float y = 0;
			float xRel = 0;
			float yRel = 0;
			// See InputRecorder::EventToLine for each kind of line.
			if (std::sscanf(line.c_str(), "k %u %d %d", &which, &code, &value) == 3) {
				applyEvent(keys, code, value != 0);
			} else if (std::sscanf(line.c_str(), "b %u %d %d", &which, &code, &value) == 3) {
				// UInputMan leaves out the buttons past the right one.
				if (usesMouse && code <= MouseButtons::MOUSE_RIGHT) {
					applyEvent(mouseButtons, code, value != 0);
				}
			} else if (std::sscanf(line.c_str(), "m %u %f %f %f %f", &which, &x, &y, &xRel, &yRel) == 5) {
				update.MouseMotion += Vector(xRel, yRel);
				update.MousePosition = Vector(x, y);
			} else if (std::sscanf(line.c_str(), "j b %u %d %d", &which, &code, &value) == 3) {
				if (usesGamepad && static_cast<SDL_JoystickID>(which) == joystick) {
					applyEvent(joyButtons, code, value != 0);
				}
			} else if (std::sscanf(line.c_str(), "j a %u %d %d", &which, &code, &value) == 3) {
				if (usesGamepad && static_cast<SDL_JoystickID>(which) == joystick && axisDigital.contains(code)) {
					axisValue[code] = value;
				}
			}
		}

		// As UInputMan::UpdateJoystickDigitalAxis, once per update with where each axis ended up.
		for (auto& [axis, digital]: axisDigital) {
			auto value = axisValue.find(axis);
			if (value == axisValue.end()) {
				continue;
			}
			int newDigital = digital != 0 && std::abs(value->second) > c_AxisDigitalReleasedThreshold ? digital : 0;
			if (value->second > c_AxisDigitalPressedThreshold) {
				newDigital = 1;
			} else if (value->second < -c_AxisDigitalPressedThreshold) {
				newDigital = -1;
			}
			axisChange[axis] = Sign(newDigital - digital);
			digital = newDigital;
		}

		// As UInputMan::GetInputElementState: an element is in a state if any of its device's mappings is.
		auto isHeld = [](const std::map<int, ButtonState>& buttons, int button) { auto found = buttons.find(button); return found != buttons.end() && found->second.Down; };
		auto isPressed = [](const std::map<int, ButtonState>& buttons, int button) { auto found = buttons.find(button); return found != buttons.end() && found->second.Down && found->second.Changed; };
		auto isReleased = [](const std::map<int, ButtonState>& buttons, int button) { auto found = buttons.find(button); return found != buttons.end() && !found->second.Down && found->second.Changed; };
		for (int element = 0; element < InputElements::INPUT_COUNT; ++element) {
			const InputMapping& mapping = mappings[element];
			bool held = false;
			bool pressed = false;
			bool released = false;
			if (readsKeyFor(element)) {
				held |= isHeld(keys, mapping.GetKey());
				pressed |= isPressed(keys, mapping.GetKey());
				released |= isReleased(keys, mapping.GetKey());
			}
			if (usesMouse) {
				held |= isHeld(mouseButtons, mapping.GetMouseButton());
				pressed |= isPressed(mouseButtons, mapping.GetMouseButton());
				released |= isReleased(mouseButtons, mapping.GetMouseButton());
			}
			if (usesGamepad) {
				held |= isHeld(joyButtons, mapping.GetJoyButton());
				pressed |= isPressed(joyButtons, mapping.GetJoyButton());
				released |= isReleased(joyButtons, mapping.GetJoyButton());
				if (mapping.JoyDirMapped()) {
					// As UInputMan::GetJoystickDirectionState, which only counts a release when the stick comes back to the middle.
					int direction = DigitalDirectionOf(mapping);
					int digital = axisDigital[mapping.GetAxis()];
					int change = axisChange.contains(mapping.GetAxis()) ? axisChange[mapping.GetAxis()] : 0;
					held |= digital == direction;
					pressed |= digital == direction && change == direction;
					released |= digital == 0 && change == -direction;
				}
			}
			update.Held[element] = held;
			update.Pressed[element] = pressed;
			update.Released[element] = released;
		}
		if (usesMouse) {
			for (int button = MouseButtons::MOUSE_LEFT; button < MouseButtons::MAX_MOUSE_BUTTONS; ++button) {
				update.MousePressed[button] = isPressed(mouseButtons, button);
				update.MouseReleased[button] = isReleased(mouseButtons, button);
			}
		}
	}
	return updates;
}

std::vector<PendingInputUpdate> PendingInput::ReadLocal() {
	if (!NetLockstep::IsParticipating(NetLockstep::GetLocalPlayer())) {
		return {};
	}
	int player = NetLockstep::GetLocalPlayer();
	InputScheme* scheme = g_UInputMan.GetControlScheme(player);
	std::array<bool, InputElements::INPUT_COUNT> heldAtStart{};
	for (int element = 0; element < InputElements::INPUT_COUNT; ++element) {
		heldAtStart[element] = g_UInputMan.ElementHeld(player, element);
	}
	return Read(NetLockstep::GetPendingLocalLines(), scheme->GetDevice(), *scheme->GetInputMappings(), g_UInputMan.GetGamepadID(scheme->GetDevice()), heldAtStart);
}

bool PendingInput::Check() {
	bool allPassed = true;
	auto expect = [&allPassed](const std::string& name, bool passed, const std::string& what) {
		if (!passed) {
			std::cerr << std::format("Instant input case {}: expected {}.", name, what) << std::endl;
			allPassed = false;
		}
	};
	using Lines = std::vector<std::vector<std::string>>;
	const std::array<bool, InputElements::INPUT_COUNT> nothingHeld{};

	InputScheme mouseScheme;
	mouseScheme.SetDevice(InputDevice::DEVICE_MOUSE_KEYB);
	mouseScheme.SetPreset(InputScheme::InputPreset::PresetMouseWASDKeys);
	const auto& mouseMappings = *mouseScheme.GetInputMappings();
	auto readMouse = [&](const Lines& lines, const std::array<bool, InputElements::INPUT_COUNT>& held) { return Read(lines, InputDevice::DEVICE_MOUSE_KEYB, mouseMappings, 0, held); };

	std::vector<PendingInputUpdate> updates = readMouse({{"b 0 3 1"}, {}, {"b 0 3 0"}}, nothingHeld);
	expect("right-click", updates.size() == 3 &&
	    updates[0].Pressed[InputElements::INPUT_PIEMENU_ANALOG] && updates[0].MousePressed[MouseButtons::MOUSE_RIGHT] && updates[0].Held[InputElements::INPUT_PIEMENU_ANALOG] &&
	    updates[1].Held[InputElements::INPUT_PIEMENU_ANALOG] && !updates[1].Pressed[InputElements::INPUT_PIEMENU_ANALOG] &&
	    updates[2].Released[InputElements::INPUT_PIEMENU_ANALOG] && updates[2].MouseReleased[MouseButtons::MOUSE_RIGHT] && !updates[2].Held[InputElements::INPUT_PIEMENU_ANALOG],
	    "the pie menu pressed in 0, held in 0 and 1, released in 2");

	// UInputMan only counts the last change of an update, so a tap within one is a release.
	updates = readMouse({{"k 0 20 1", "k 0 20 0"}}, nothingHeld);
	expect("q-tap", updates.size() == 1 && !updates[0].Pressed[InputElements::INPUT_PREV] && updates[0].Released[InputElements::INPUT_PREV] && !updates[0].Held[InputElements::INPUT_PREV],
	    "Prev. Body released in 0 and not pressed, not held at its end");

	std::array<bool, InputElements::INPUT_COUNT> nextHeld{};
	nextHeld[InputElements::INPUT_NEXT] = true;
	updates = readMouse({{}, {"k 0 8 0"}}, nextHeld);
	expect("held-at-start", updates.size() == 2 && updates[0].Held[InputElements::INPUT_NEXT] && !updates[0].Released[InputElements::INPUT_NEXT] && updates[1].Released[InputElements::INPUT_NEXT] && !updates[1].Held[InputElements::INPUT_NEXT],
	    "Next Body held in 0 and released in 1");

	updates = readMouse({{"m 0 10 20 1.5 -2", "m 0 12 19 2 -1"}}, nothingHeld);
	expect("mouse", updates.size() == 1 && updates[0].MouseMotion == Vector(3.5F, -3.0F) && updates[0].MousePosition && *updates[0].MousePosition == Vector(12.0F, 19.0F),
	    "motion (3.5, -3) and position (12, 19)");

	InputScheme padScheme;
	padScheme.SetDevice(InputDevice::DEVICE_GAMEPAD_1);
	padScheme.SetPreset(InputScheme::InputPreset::PresetGenericDualAnalog);
	updates = Read({{"j a 7 0 -30000"}, {"j a 9 0 30000"}, {"j a 7 0 0"}}, InputDevice::DEVICE_GAMEPAD_1, *padScheme.GetInputMappings(), 7, nothingHeld);
	expect("stick", updates.size() == 3 && updates[0].Pressed[InputElements::INPUT_L_LEFT] && updates[0].Held[InputElements::INPUT_L_LEFT] && updates[1].Held[InputElements::INPUT_L_LEFT] &&
	    updates[2].Released[InputElements::INPUT_L_LEFT] && !updates[2].Held[InputElements::INPUT_L_LEFT],
	    "the left stick held left in 0 and 1, released in 2, with joystick 9 left out");

	// Updates that got no input still count, as real time moves with each of them.
	std::map<long long, std::vector<std::string>> inputLines = {{12, {"k 1 4 1"}}, {14, {"k 1 4 0"}}};
	Lines laidOut = NetLockstep::LayOutPendingLines(inputLines, 11, 16, {"m 0 1 1 1 1"});
	expect("pending-lines-gaps", laidOut == Lines{{}, {"k 1 4 1"}, {}, {"k 1 4 0"}, {}, {"m 0 1 1 1 1"}}, "one entry for each of updates 11 to 16, the quiet ones empty");
	laidOut = NetLockstep::LayOutPendingLines({}, 11, 11, {});
	expect("pending-lines-none", laidOut == Lines{{}}, "just the current entry");

	return allPassed;
}
