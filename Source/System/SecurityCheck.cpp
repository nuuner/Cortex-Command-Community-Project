#include "SecurityCheck.h"

#include "UntrustedInput.h"
#include "RebuildPacket.h"
#include "Constants.h"
#include "InputScheme.h"
#include "MovableObject.h"
#include "PresetMan.h"
#include "Reader.h"
#include "Scene.h"
#include "Writer.h"

#include <SDL3/SDL.h>

#include <bit>
#include <cmath>
#include <iostream>
#include <list>
#include <memory>
#include <sstream>
#include <string>

using namespace RTE;

bool SecurityCheck::s_Requested = false;

std::string SecurityCheck::CopyText(const std::string& type, const std::string& presetName) {
		const SceneObject* preset = nullptr;
		if (presetName.empty()) {
			std::list<Entity*> presets;
			g_PresetMan.GetAllOfType(presets, type, g_PresetMan.GetModuleID("Base.rte"));
			preset = presets.empty() ? nullptr : dynamic_cast<const SceneObject*>(presets.front());
		} else {
			preset = dynamic_cast<const SceneObject*>(g_PresetMan.GetEntityPreset(type, presetName));
		}
		if (!preset) {
			return "";
		}
		std::unique_ptr<SceneObject> copy(dynamic_cast<SceneObject*>(preset->Clone()));
		auto stream = std::make_unique<std::ostringstream>();
		std::ostringstream* text = stream.get();
		Writer writer(std::move(stream));
		Scene().SaveSceneObject(writer, copy.get(), false, true);
		return text->str();
}

namespace {
	struct ReadCopyResult {
		std::unique_ptr<Entity> entity; //!< What was read, or nullptr if the class wasn't there.
		bool failed = false; //!< Whether the reader failed.
		std::string failure; //!< Why it failed.
	};

	// Reads an object's text as MovableMan::ApplySyncObjects does: the class name, then the rest into a new object of that class.
	ReadCopyResult ReadCopy(const std::string& text, bool strict) {
		Reader reader(std::make_unique<std::istringstream>(text), g_PresetMan.GetFullModulePath(c_UserScriptedSavesModuleName) + "/SecurityCheck.ini", true, nullptr, false);
		if (strict) {
			reader.SetStrict();
		}
		std::string className;
		reader >> className;
		const Entity::ClassInfo* classInfo = Entity::ClassInfo::GetClass(className);
		ReadCopyResult result;
		result.entity.reset(classInfo && classInfo->IsConcrete() ? classInfo->NewInstance() : nullptr);
		if (result.entity) {
			result.entity->Create(reader, false);
		}
		result.failed = reader.HasFailed();
		result.failure = reader.GetFailure();
		return result;
	}
} // namespace

bool SecurityCheck::CheckStrictReading() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	// Each case has to fail for its own reason, and not for an earlier mistake in the text.
	auto failsWith = [](const std::string& text, std::string_view reason) {
		ReadCopyResult result = ReadCopy(text, true);
		return result.failed && result.failure.find(reason) != std::string::npos;
	};
	const std::string pixel = CopyText("MOPixel");
	const std::string rotating = CopyText("MOSRotating");
	// An Activity isn't a SceneObject, so this is written as a save names its preset.
	const std::string activity = "GAScripted\n\tCopyOf = Duel";
	const std::string human = CopyText("AHuman");
	expect("copy texts to change", !pixel.empty() && !rotating.empty() && !human.empty());

	expect("include", failsWith(pixel + "\n\tIncludeFile = Base.rte/Index.ini", "IncludeFile"));
	const std::string outsidePath = "Base.rte/../../attack-test/attack.lua";
	ReadCopyResult outside = ReadCopy(pixel + "\n\tScriptPath = " + outsidePath, true);
	const MovableObject* outsideObject = dynamic_cast<const MovableObject*>(outside.entity.get());
	expect("script outside", outside.failed && outside.failure.find("inside a loaded module") != std::string::npos && outsideObject && !outsideObject->HasScript(g_PresetMan.GetFullModulePath(outsidePath)) && !outsideObject->HasScript(outsidePath));
	expect("script not Lua", failsWith(pixel + "\n\tScriptPath = Base.rte/Index.ini", ".lua inside a loaded module"));
	expect("sprite outside", failsWith(rotating + "\n\tSpriteFile = ContentFile\n\t\tFilePath = Base.rte/../../a.png", "inside a loaded module"));
	const std::string hugeNumber = pixel + "\n\tPosition = Vector\n\t\tX = 1e30\n\t\tY = 0";
	expect("huge number", failsWith(hugeNumber, "out of bounds"));
	expect("not a number", failsWith(pixel + "\n\tPosition = Vector\n\t\tX = nan\n\t\tY = 0", "umber"));
	expect("custom number", failsWith(pixel + "\n\tAddCustomValue = NumberValue\n\t\tk = 1e999", "too big"));
	expect("team", failsWith(pixel + "\n\tTeam = 1000", "team"));
	expect("class name", failsWith(activity + "\n\tLuaClassName = a;b", "Lua name"));
	ReadCopyResult realCopy = ReadCopy(human, true);
	expect("real copy", realCopy.entity && !realCopy.failed);
	if (realCopy.failed) {
		std::cerr << "  because: " << realCopy.failure << std::endl;
	}
	ReadCopyResult lenient = ReadCopy(hugeNumber, false);
	const MovableObject* lenientObject = dynamic_cast<const MovableObject*>(lenient.entity.get());
	expect("lenient unchanged", !lenient.failed && lenientObject && lenientObject->GetPos().GetX() == 1e30F);
	return allPassed;
}

bool SecurityCheck::CheckControlSchemeFields() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	auto roundTrips = [](const InputScheme& scheme) {
		std::string line = scheme.ToFixedFields();
		InputScheme readBack;
		return !line.empty() && readBack.FromFixedFields(line) && readBack.ToFixedFields() == line;
	};

	for (int preset = InputScheme::PresetArrowKeys; preset < InputScheme::InputPresetCount; ++preset) {
		InputScheme scheme;
		scheme.SetDevice(preset <= InputScheme::PresetWASDKeys ? InputDevice::DEVICE_KEYB_ONLY : (preset == InputScheme::PresetMouseWASDKeys ? InputDevice::DEVICE_MOUSE_KEYB : InputDevice::DEVICE_GAMEPAD_1));
		scheme.SetPreset(static_cast<InputScheme::InputPreset>(preset));
		expect("control scheme preset " + std::to_string(preset) + " round trip", roundTrips(scheme));
	}
	InputScheme custom;
	custom.SetDevice(InputDevice::DEVICE_MOUSE_KEYB);
	custom.SetPreset(InputScheme::NoPreset);
	custom.SetJoystickDeadzoneType(DeadZoneType::SQUARE);
	custom.SetJoystickDeadzone(0.25F);
	for (int element = 0; element < InputElements::INPUT_COUNT; ++element) {
		InputMapping& mapping = custom.GetInputMappings()->at(element);
		mapping.SetKey(SDL_SCANCODE_A + element);
		mapping.SetMouseButton(element % MouseButtons::MAX_MOUSE_BUTTONS - 1);
		mapping.SetJoyButton(element % SDL_GAMEPAD_BUTTON_COUNT);
		if (element % 2 == 1) {
			mapping.SetDirection(element % SDL_GAMEPAD_AXIS_COUNT, element % 4 < 2 ? JoyDirections::JOYDIR_ONE : JoyDirections::JOYDIR_TWO);
		}
	}
	expect("control scheme without a preset round trip", roundTrips(custom));

	const std::string line = custom.ToFixedFields();
	std::vector<std::string> fields;
	for (size_t start = 0; start <= line.size();) {
		size_t end = std::min(line.find(' ', start), line.size());
		fields.emplace_back(line.substr(start, end - start));
		start = end + 1;
	}
	auto join = [](const std::vector<std::string>& parts) {
		std::string joined;
		for (const std::string& part: parts) {
			joined += (joined.empty() ? "" : " ") + part;
		}
		return joined;
	};
	auto refused = [&custom, &line](const std::string& changed) {
		InputScheme scheme;
		scheme.Create(custom);
		return !scheme.FromFixedFields(changed) && scheme.ToFixedFields() == line;
	};
	auto withField = [&fields, &join](size_t field, const std::string& value) {
		std::vector<std::string> changed = fields;
		changed[field] = value;
		return join(changed);
	};
	expect("control scheme field count", fields.size() == 5 + 6 * InputElements::INPUT_COUNT);
	if (fields.size() == 5 + 6 * InputElements::INPUT_COUNT) {
		expect("control scheme field missing", refused(join(std::vector<std::string>(fields.begin(), fields.end() - 1))));
		std::vector<std::string> extra = fields;
		extra.emplace_back("0");
		expect("control scheme field extra", refused(join(extra)));
		expect("control scheme device", refused(withField(0, std::to_string(InputDevice::DEVICE_COUNT))));
		expect("control scheme key", refused(withField(5, std::to_string(SDL_SCANCODE_COUNT))));
		expect("control scheme gamepad button", refused(withField(7, "-2")));
		expect("control scheme deadzone nan", refused(withField(3, std::to_string(std::bit_cast<uint32_t>(NAN)))));
		expect("control scheme deadzone 2", refused(withField(3, std::to_string(std::bit_cast<uint32_t>(2.0F)))));
		expect("control scheme 1e999", refused(withField(5, "1e999")));
		expect("control scheme x", refused(withField(6, "x")));
		expect("control scheme double space", refused(withField(6, " 0")));
	}
	expect("control scheme empty", refused(""));
	return allPassed;
}

bool SecurityCheck::Run() {
	// Every check runs, so that all failing cases are printed.
	bool untrustedInputPassed = UntrustedInput::Check();
	bool strictReadingPassed = CheckStrictReading();
	bool rebuildPacketPassed = RebuildPacket::Check();
	bool controlSchemePassed = CheckControlSchemeFields();
	bool allPassed = untrustedInputPassed && strictReadingPassed && rebuildPacketPassed && controlSchemePassed;
	if (allPassed) {
		std::cerr << "Security check passed." << std::endl;
	}
	return allPassed;
}
