#include "SecurityCheck.h"

#include "UntrustedInput.h"
#include "RebuildPacket.h"
#include "Constants.h"
#include "ContentFile.h"
#include "FrameMan.h"
#include "GUI.h"
#include "InputRecorder.h"
#include "InputScheme.h"
#include "NetFragments.h"
#include "NetLinks.h"
#include "NetBoundary.h"
#include "NetFrames.h"
#include "NetMatch.h"
#include "NetRecovery.h"
#include "TerrainSync.h"
#include "UInputMan.h"
#include "LuaMan.h"
#include "MovableObject.h"
#include "MovableMan.h"
#include "MOPixel.h"
#include "DeterminismChecker.h"
#include "PresetMan.h"
#include "Reader.h"
#include "Scene.h"
#include "SettingsMan.h"
#include "SoundContainer.h"
#include "Writer.h"

#include "allegro.h"
#include <SDL3/SDL.h>

#include "NetLobbyServer.h"
#include "NetLockstep.h"
#include "NetRules.h"
#include "NetRoster.h"
#include "NetLobby.h"
#include "NetRoutes.h"
#include "GameActivity.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <list>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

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
		if (auto* pixel = dynamic_cast<MOPixel*>(copy.get())) {
			pixel->SetColorIndex(231);
		}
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
	SoundContainer loop;
	loop.SetLoopSetting(-1);
	loop.AddPlayingChannel(1);
	expect("mixer alone cannot start a simulation loop", !loop.IsPlayingForScript(true) && loop.IsPlayingForScript(false));
	loop.PlayIfIdle(Vector());
	loop.RemovePlayingChannel(1);
	expect("losing a mixer channel cannot stop a simulation loop", loop.IsPlayingForScript(true) && !loop.IsPlayingForScript(false));
	loop.Stop();
	expect("stop works without a mixer channel", !loop.IsPlayingForScript(true));
	expect("copy texts to change", !pixel.empty() && !rotating.empty() && !human.empty());

	auto colored = ReadCopy(pixel, true);
	auto* restored = dynamic_cast<MOPixel*>(colored.entity.get());
	expect("runtime pixel color", pixel.find("ColorIndex = ") != std::string::npos && !colored.failed && restored && restored->GetColorIndex() == 231);
	expect("named pixel hash and guest-only particle", restored && MovableMan::CheckParticleSync(*restored));
	if (restored) {
		DeterminismChecker::KeepHistory(true);
		DeterminismChecker::StartHistoryUpdate(42);
		for (int i = 0; i < 257; ++i) {
			DeterminismChecker::RecordDraws(*restored, "Update", 2);
		}
		DeterminismChecker::RecordParticles(std::deque<MovableObject*>(257, restored), {restored});
		std::ostringstream history;
		DeterminismChecker::WriteHistory(history, 42, "");
		DeterminismChecker::KeepHistory(false);
		const auto text = history.str();
		auto has = [&](std::string_view value) { return text.find(value) != std::string::npos; };
		expect("bounded object draws", has("draws at update 42: 256 truncated") && has("Lockstep draw: Update "));
		expect("bounded particle history includes spawns", has("particles at update 42: 256 truncated") && has("MOPixel new pos") && has("color 231 "));
	}
	expect("invalid pixel color", failsWith(pixel + "\n\tColorIndex = 256", "out of bounds"));
	expect("include", failsWith(pixel + "\n\tIncludeFile = Base.rte/Index.ini", "IncludeFile"));
	const std::string outsidePath = "Base.rte/../../attack-test/attack.lua";
	ReadCopyResult outside = ReadCopy(pixel + "\n\tScriptPath = " + outsidePath, true);
	const MovableObject* outsideObject = dynamic_cast<const MovableObject*>(outside.entity.get());
	expect("script outside", outside.failed && outside.failure.find("inside a loaded module") != std::string::npos && outsideObject && !outsideObject->HasScript(g_PresetMan.GetFullModulePath(outsidePath)) && !outsideObject->HasScript(outsidePath));
	expect("script not Lua", failsWith(pixel + "\n\tScriptPath = Base.rte/Index.ini", ".lua inside a loaded module"));
	expect("sprite outside", failsWith(rotating + "\n\tSpriteFile = ContentFile\n\t\tFilePath = Base.rte/../../a.png", "inside a loaded module"));
	ReadCopyResult woundCopy = ReadCopy(rotating + "\n\tEntryWound = AEmitter\n\t\tCopyOf = Dent Metal Light\n\t\tPresetName = Security Check Wound", true);
	expect("wound not a preset", !woundCopy.failed && !g_PresetMan.GetEntityPreset("AEmitter", "Security Check Wound"));
	expect("sound outside",failsWith(rotating + "\n\tGibSound = SoundContainer\n\t\tAddSound = Base.rte/../../a.ogg", "inside a loaded module"));
	expect("sound file outside", failsWith(rotating + "\n\tGibSound = SoundContainer\n\t\tAddSound = ContentFile\n\t\t\tFilePath = Base.rte/../../a.ogg", "inside a loaded module"));
	const std::string hugeNumber = pixel + "\n\tPosition = Vector\n\t\tX = 1e30\n\t\tY = 0";
	expect("huge number", failsWith(hugeNumber, "out of bounds"));
	// Stock data and the gold slider go this high, and a copy or a rebuild writes these out for every object and team.
	expect("unbreakable pin", !ReadCopy(rotating + "\n\tPinStrength = 99999999", true).failed);
	expect("unbreakable joint", !ReadCopy(human + "\n\tHead = Attachable\n\t\tCopyOf = Null Attachable\n\t\tJointStrength = 99999999", true).failed);
	expect("infinite gold", !ReadCopy(activity + "\n\tTeam1Funds = 1e+09", true).failed);
	expect("huge pin", failsWith(rotating + "\n\tPinStrength = 1e30", "out of bounds"));
	expect("grenade launcher impulse", !ReadCopy(rotating + "\n\tGibImpulseLimit = 9999999999", true).failed);
	expect("gold past an int", failsWith(activity + "\n\tTeam1Funds = 1e12", "out of bounds"));
	// A layer left over from a refused rebuild must not stand in for the next one's, which has its own size.
	const std::string layerPath = g_PresetMan.GetFullModulePath(c_UserScriptedSavesModuleName) + "/Save Security Check.png";
	ContentFile::ManuallyLoadDataPNG(layerPath, SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_INDEX8));
	ContentFile::ManuallyLoadDataPNG(layerPath, SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_INDEX8));
	BITMAP* layer = ContentFile(layerPath.c_str()).GetAsBitmap();
	expect("stale layer", layer && layer->w == 8);
	expect("huge degree offset", failsWith(human + "\n\tHead = Attachable\n\t\tCopyOf = Null Attachable\n\t\tInheritedRotAngleDegOffset = 1e20", "out of bounds"));
	expect("not a number", failsWith(pixel + "\n\tPosition = Vector\n\t\tX = nan\n\t\tY = 0", "umber"));
	expect("custom number", failsWith(pixel + "\n\tAddCustomValue = NumberValue\n\t\tk = 1e999", "too big"));
	expect("team", failsWith(pixel + "\n\tTeam = 1000", "team"));
	expect("class name", failsWith(activity + "\n\tLuaClassName = a;b", "Lua name"));
	ReadCopyResult realCopy = ReadCopy(human, true);
	expect("real copy", realCopy.entity && !realCopy.failed);
	if (auto* actor = dynamic_cast<Actor*>(realCopy.entity.get())) {
		actor->SetTeam(Activity::TeamOne);
		g_MovableMan.AddActorToTeamRoster(actor);
		expect("unregistered actor kept off team roster", g_MovableMan.GetTeamRoster(Activity::TeamOne)->empty());
		g_MovableMan.RemoveActorFromTeamRoster(actor);
	}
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

namespace {
	// Raises an error that lists the failing cases, so they come back through GetLastError.
	const std::string c_LiteralParserCases = R"lua(
local failures = {};
local function expect(name, passed)
	if not passed then
		failures[#failures + 1] = name;
	end
end
local function deepEqual(a, b)
	if type(a) ~= "table" or type(b) ~= "table" then
		return a == b;
	end
	for key, value in pairs(a) do
		if not deepEqual(value, b[key]) then
			return false;
		end
	end
	for key in pairs(b) do
		if a[key] == nil then
			return false;
		end
	end
	return true;
end

local loaded, LiteralParser = pcall(require, "Activities/Utility/LiteralParser");
if not loaded then
	error("Security check failed: LiteralParser loads: " .. tostring(LiteralParser));
end
local SaveLoadHandler = require("Activities/Utility/SaveLoadHandler");

local tables = {
	{},
	{1, -2.5, 0.1, 1e-7, 123456789},
	{a = 1, ["a key"] = "x"},
	{nested = {deeper = {true, false}}},
	{text = "quote \" backslash \\ newline \n nul \0 high \200"},
	{v = "Vector(1.5,-2)", b = "Box(0,0,10,20)"},
};
for index, original in ipairs(tables) do
	local serialized = SaveLoadHandler:SerializeTable(original);
	expect("same table " .. index, deepEqual(LiteralParser.Parse(serialized), loadstring("return " .. serialized)()));
end
expect("inf and nan read as nil", deepEqual(LiteralParser.Parse("{['a'] = inf, ['b'] = nan, ['c'] = 1,}"), {c = 1}));

local function nested(count)
	return string.rep("{[1] = ", count) .. "{}" .. string.rep("}", count);
end
local rejected = {
	['os.execute("x")'] = 'os.execute("x")',
	["(function() end)()"] = "(function() end)()",
	["{[1] = os}"] = "{[1] = os}",
	["{a = 1}"] = "{a = 1}",
	["{['a'] = print}"] = "{['a'] = print}",
	["string.dump(function() end)"] = "string.dump(function() end)",
	["bytecode"] = string.dump and string.dump(function() end) or "",
	["{} junk"] = "{} junk",
	["{"] = "{",
	["-inf"] = "{['a'] = -inf,}",
	["300 nested tables"] = nested(300),
};
for name, text in pairs(rejected) do
	expect("rejected " .. name, LiteralParser.Parse(text) == nil);
end
expect("150 nested tables", LiteralParser.Parse(nested(150)) ~= nil);

expect("vector with code", LiteralParser.ParseVector("Vector(1,2); os.exit()") == nil);
expect("vector with a name", LiteralParser.ParseVector("Vector(a,2)") == nil);
local vector = LiteralParser.ParseVector("Vector(1.5,-2)");
expect("vector", vector ~= nil and vector.X == 1.5 and vector.Y == -2);
local box = LiteralParser.ParseBox("Box(0,0,10,20)");
expect("box", box ~= nil and box.Width == 10 and box.Height == 20);
expect("box with code", LiteralParser.ParseBox("Box(0,0,10,20) or os.exit()") == nil);

if #failures > 0 then
	error("Security check failed: " .. table.concat(failures, "\nSecurity check failed: "));
end
)lua";
} // namespace

bool SecurityCheck::CheckInputLines() {
	// Two of these would add up to infinity, and then NaN in the aim and the cursor.
	for (const char* line: {"m 0 0 0 3e38 3e38", "m 0 0 0 3e38 3e38", "m 0 3e38 nan 0 0", "w 0 3e38", "w 0 3e38"}) {
		InputRecorder::ApplyLine(line);
	}
	Vector motion = g_UInputMan.GetMouseMovement();
	Vector position = g_UInputMan.GetAbsoluteMousePosition();
	bool passed = true;
	if (!motion.IsZero() || !position.IsZero() || g_UInputMan.MouseWheelMoved() != 0) {
		std::cerr << "Security check failed: huge mouse lines" << std::endl;
		passed = false;
	}
	// Chat text is checked through one helper. Cyrillic is written as byte escapes so that it is UTF-8 on every compiler.
	auto chatCase = [&](const std::string& input, const std::string& expected) {
		if (NetLockstep::CleanChatText(input) != expected) {
			std::cerr << "Security check failed: chat text clean" << std::endl;
			passed = false;
		}
	};
	std::string zhe = "\xd0\xb6";
	std::string hundredZhe;
	std::string eightyZhe;
	for (int i = 0; i < 100; ++i) {
		hundredZhe += zhe;
		if (i < 80) {
			eightyZhe += zhe;
		}
	}
	std::string mixed = "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82" ", \xd2\x91\xd0\xb0\xd0\xb2\xd0\xbe" "! \xd0\x8e\xd1\x81\xd1\x91" " ok";
	// ASCII behaves as before, and mixed text survives.
	chatCase(std::string("a\tb\r\0", 5) + std::string(100, 'x'), "ab" + std::string(78, 'x'));
	chatCase(mixed, mixed);
	// 100 letters are cut to 80 letters.
	chatCase(hundredZhe, eightyZhe);
	// Letters outside the 76 are dropped: a with caron, a CJK character and a Serbian letter.
	chatCase("a\xc4\x8d" "b\xe4\xb8\xad" "c\xd1\x92" "d", "abcd");
	// Malformed UTF-8 is dropped: a lone lead byte at the end, a lone continuation byte, an overlong A and a raw high byte.
	chatCase("ab\xd0", "ab");
	chatCase("a\x80" "b", "ab");
	chatCase("a\xc1\x81" "b", "ab");
	chatCase("a\xff" "b", "ab");
	// Each letter is drawn as one slot byte through the table: Zhe is 138, u is the Latin y (121) and ka is 171.
	std::string drawn = NetLockstep::ChatToFontSlots("\xd0\x96\xd1\x83\xd0\xba" "a");
	if (drawn.size() != 4 || static_cast<unsigned char>(drawn[0]) != 138 || static_cast<unsigned char>(drawn[1]) != 121 || static_cast<unsigned char>(drawn[2]) != 171 || drawn[3] != 'a') {
		std::cerr << "Security check failed: chat letters to font slots" << std::endl;
		passed = false;
	}
	// A full-width word and the next message must both fit in the measured chat rows.
	auto* font = g_FrameMan.GetSmallFont(true);
	const int row = font->GetFontHeight();
	const std::string full(68, 'W');
	const int width = font->CalculateWidth('W') * 68;
	if (row <= 0 || font->CalculateWidth("A\n" + full + "\nB") != width ||
	    font->CalculateHeight(full + "\nNext", width) != 2 * row ||
	    font->CalculateHeight(full + "  \nNext", width) != 2 * row ||
	    font->CalculateHeight(full + "  \n\nNext", width) != 3 * row ||
	    font->CalculateHeight(std::string(69, 'W') + "\nNext", width) != 3 * row ||
	    font->CalculateHeight("P1 Sam: " + std::string(80, 'W') + "\nP2 Kim: hi", width) != 4 * row ||
	    font->CalculateHeight("WW", 1) != 2 * row) {
		std::cerr << "Lobby chat wrapping failed" << std::endl;
		passed = false;
	}
	return passed;
}

bool SecurityCheck::CheckLiteralParser() {
	LuaStateWrapper& master = g_LuaMan.GetMasterScriptState();
	master.SetLuaPath("Base.rte/Activities/Utility/LiteralParser.lua");
	if (master.RunScriptString(c_LiteralParserCases, false) != 0) {
		std::cerr << master.GetLastError() << std::endl;
		master.ClearErrors();
		return false;
	}
	return true;
}

static bool CheckNetworkRules() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: network rules " << name << std::endl;
			allPassed = false;
		}
	};

	auto preset = [](const std::string& name) {
		return dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset("GAScripted", "Base.rte/" + name));
	};
	const GameActivity* skirmish = preset("Skirmish Defense");
	const GameActivity* brain = preset("Brain vs Brain");
	const GameActivity* wave = preset("Wave Defense");
	const GameActivity* tutorial = preset("Tutorial Mission");
	const GameActivity* aiBattle = preset("AI Battle");
	// CopyOf clones a loaded preset, just as a mod would.
	auto duelCopy = ReadCopy("GAScripted\n\tCopyOf = Base.rte/Duel\n\tPresetName = Renamed", true);
	auto modCopy = ReadCopy("GAScripted\n\tCopyOf = Base.rte/Skirmish Defense\n\tMaxPlayerSupport = 3", true);
	const GameActivity* renamed = dynamic_cast<GameActivity*>(duelCopy.entity.get());
	const GameActivity* mod = dynamic_cast<GameActivity*>(modCopy.entity.get());
	expect("presets", skirmish && brain && wave && tutorial && aiBattle && renamed && mod && !duelCopy.failed && !modCopy.failed);
	if (!allPassed) {
		return false;
	}

	expect("renamed", NetRules::Capacity(*renamed) == 2);
	expect("new preset name", renamed->GetPresetName() == "Renamed");
	expect("limits", NetRules::Capacity(*mod) == 3 && NetRules::Capacity(*skirmish) == 4);
	expect("sharing", NetRules::Error(*brain, 15, {0, 0, 1, 1}, 0).empty());
	expect("locked CPU", !NetRules::Error(*wave, 3, {0, 1, -1, -1}, 1).empty());
	expect("excluded", !NetRules::Capacity(*tutorial) && !NetRules::Capacity(*aiBattle));

	auto saved = std::make_unique<std::ostringstream>();
	const auto* text = saved.get();
	Writer writer(std::move(saved));
	renamed->Activity::Save(writer);
	expect("saved team limit", text->str().find("MaxNetworkPlayersPerTeam = 1") != std::string::npos);

	auto capacityOfCopy = [](const std::string& properties) {
		auto copy = ReadCopy("GAScripted\n\tCopyOf = Base.rte/" + properties, true);
		const auto* activity = dynamic_cast<const GameActivity*>(copy.entity.get());
		return !copy.failed && activity ? NetRules::Capacity(*activity) : -1;
	};
	expect("zero removes limit", capacityOfCopy("Duel\n\tMaxNetworkPlayersPerTeam = 0") == 4);
	expect("four separate teams", capacityOfCopy("Skirmish Defense\n\tMaxNetworkPlayersPerTeam = 1") == 4);
	expect("no legal pair", capacityOfCopy("Wave Defense\n\tMaxNetworkPlayersPerTeam = 1") == 0);

	expect("single player", !NetRules::Error(*skirmish, 1, {0, -1, -1, -1}, 2).empty());
	expect("missing host", !NetRules::Error(*skirmish, 6, {-1, 0, 1, -1}, 0).empty());
	expect("over capacity", !NetRules::Error(*mod, 15, {0, 1, 2, 3}, 0).empty());
	expect("co-op", NetRules::Capacity(*wave) == 4 && NetRules::Error(*wave, 9, {1, -1, -1, 1}, 1).empty());
	expect("required CPU", !NetRules::Error(*wave, 3, {1, 1, -1, -1}, 0).empty());
	expect("optional CPUs", NetRules::Error(*skirmish, 3, {0, 0, -1, -1}, 6).empty());
	expect("per-team limit", !NetRules::Error(*renamed, 3, {0, 0, -1, -1}, 2).empty());
	expect("minimum teams", !NetRules::Error(*brain, 3, {0, 0, -1, -1}, 0).empty());
	expect("disabled team", !NetRules::Error(*brain, 3, {0, 2, -1, -1}, 0).empty());
	expect("disabled CPU", !NetRules::Error(*brain, 3, {0, 1, -1, -1}, 4).empty());
	expect("missing team", !NetRules::Error(*brain, 7, {0, 1, -1, -1}, 0).empty());
	expect("invalid masks", !NetRules::Error(*brain, 19, {0, 1, -1, -1}, 0).empty() && !NetRules::Error(*brain, 3, {0, 1, -1, -1}, 16).empty());

	NetLobby::Setup setup;
	setup.ActivityClass = "GAScripted";
	setup.ActivityPreset = "Base.rte/Duel";
	setup.ScenePreset = "Base.rte/Grasslands";
	setup.PlayerTeams[1] = 0;
	setup.CPUTeam = 1;
	NetLobby::Setup parsed;
	expect("parse before validation", parsed.FromText(setup.ToText()) && !parsed.HasPlayersOnTeams());
	parsed.ActivityPreset = "Base.rte/Brain vs Brain";
	expect("validate using local preset", parsed.HasPlayersOnTeams());
	setup.CPUTeam = 32;
	expect("reject out-of-range CPU", !parsed.FromText(setup.ToText()) && !setup.HasPlayersOnTeams());
	return allPassed;
}

static bool CheckPermissions() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: match permissions " << name << std::endl;
			allPassed = false;
		}
	};
	NetRoster roster;
	expect("pair", roster.Join(22, 4) == 1);
	for (auto action: {MatchAction::Resume, MatchAction::Restart, MatchAction::End, MatchAction::Kick}) {
		expect("pair unauthorized", !roster.Allows(1, action, 0, 1));
	}
	expect("group", roster.Join(33, 4) == 2 && roster.Join(44, 4) == 3);
	for (auto action: {MatchAction::Resume, MatchAction::Restart, MatchAction::End, MatchAction::Kick}) {
		expect("unauthorized", !roster.Allows(1, action, 2, 3));
	}
	expect("owner", roster.Allows(2, MatchAction::Resume, 2, -1));
	expect("override", roster.Allows(0, MatchAction::Resume, 2, -1));
	expect("first pause", roster.Allows(1, MatchAction::Pause, -1, -1) && !roster.Allows(1, MatchAction::Pause, 2, -1));
	expect("leave", roster.Allows(3, MatchAction::Leave, 2, -1));
	expect("guest target", roster.Allows(0, MatchAction::Kick, 2, 3) && !roster.Allows(0, MatchAction::Kick, 2, 0));
	roster.Leave(3);
	for (int slot: {-1, 3, 4, 32}) {
		expect("absent", !roster.Allows(slot, MatchAction::Pause, -1, -1) && !roster.Allows(0, MatchAction::Kick, -1, slot));
	}
	return allPassed;
}

// A successful UDP send can return before the loopback socket becomes readable.
// Wait for the event under test, keeping the sender and receiver progressing.
template <typename Step>
static bool PumpUntil(Step step) {
	using namespace std::chrono_literals;
	const auto deadline = NetLinks::Clock::now() + 1s;
	do {
		if (step()) {
			return true;
		}
		std::this_thread::sleep_for(1ms);
	} while (NetLinks::Clock::now() < deadline);
	return false;
}

static bool CheckRoster() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: network roster " << name << std::endl;
			allPassed = false;
		}
	};
	const auto* activity = dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset("GAScripted", "Base.rte/Brain vs Brain"));
	const auto* duel = dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset("GAScripted", "Base.rte/Duel"));
	expect("presets", activity && duel);
	if (!allPassed) {
		return false;
	}
	const GameActivity& brain = *activity;
	NetRoster roster;
	const uint64_t oldSession = 22;
	expect("host", roster.occupied == 1 && roster.Join(0, 4) == -1 && !roster.CanStart(brain));
	expect("capacity", roster.Join(oldSession, 2) == 1 && roster.Join(33, 2) == -1);
	expect("join", roster.Join(33, 4) == 2 && roster.Join(44, 4) == 3);
	InputScheme controls;
	controls.SetDevice(InputDevice::DEVICE_KEYB_ONLY);
	controls.SetPreset(InputScheme::PresetArrowKeys);
	const std::string scheme = controls.ToFixedFields();
	for (int slot = 0; slot < 4; ++slot) {
		expect("compatible", roster.SetPlayer(slot, "Player" + std::to_string(slot), scheme, true));
	}
	NetLobby::Setup setup;
	setup.ActivityClass = "GAScripted";
	setup.ActivityPreset = "Base.rte/Brain vs Brain";
	setup.ScenePreset = "Base.rte/Grasslands";
	setup.PlayerTeams = {0, 0, 1, 1};
	expect("setup", roster.SetSetup(setup, brain));
	expect("owner", roster.TechOwner(0) == 0 && roster.TechOwner(1) == 2 && roster.TechOwner(-1) == -1 && roster.TechOwner(2) == -1);
	expect("unknown tech", !roster.RequestTech(33, 1, "MissingFaction.rte", brain));
	expect("tech", !roster.RequestTech(oldSession, 0, "-All-", brain) && !roster.RequestTech(44, 1, "-All-", brain) && roster.RequestTech(33, 1, "-All-", brain));
	const uint64_t rev = roster.revision;
	expect("ready", roster.Ready(oldSession, rev, true) && roster.Ready(33, rev, true) && !roster.CanStart(brain) && roster.Ready(44, rev, true) && roster.CanStart(brain));
	expect("no-op requests", roster.RequestTech(33, 1, "-All-", brain) && roster.RequestTeam(44, 1, brain) && roster.CanStart(brain));
	expect("reject malformed scheme", !roster.SetPlayer(3, "Player3", "invalid", true) && roster.GetPlayer(3).scheme == scheme && roster.GetPlayer(3).device == InputDevice::DEVICE_KEYB_ONLY);
	expect("retry", roster.Join(33, 4) == 2 && roster.Ready(44, rev, true) && roster.revision == rev && roster.ready == 14);
	NetRoster copied;
	const auto snapshot = roster.Snapshot();
	expect("verified snapshot", copied.ReadSnapshot(snapshot) && copied.CanStart(brain) && copied.Snapshot() == snapshot);
	expect("hidden sessions", copied.GetPlayer(1).session == 0 && copied.GetPlayer(3).session == 0);
	expect("malformed snapshots", !copied.ReadSnapshot("15" + snapshot.substr(2)) && !copied.ReadSnapshot(snapshot.substr(0, 100)) && copied.Snapshot() == snapshot);
	const auto previous = roster.GetSetup();
	setup.ActivityPreset = "Base.rte/Duel";
	expect("wrong preset", !roster.SetSetup(setup, brain) && roster.GetSetup() == previous);
	expect("too small", !roster.SetSetup(setup, *duel) && roster.GetSetup() == previous && roster.CanStart(brain));
	NetRoster duelRoster;
	setup.PlayerTeams = {0, 1, -1, -1};
	expect("duel teams", duelRoster.Join(22, 2) == 1 && duelRoster.SetSetup(setup, *duel));
	const auto duelRevision = duelRoster.revision;
	expect("full Duel team", !duelRoster.RequestTeam(22, 0, *duel) && duelRoster.revision == duelRevision && duelRoster.GetSetup().PlayerTeams[1] == 1);
	expect("full", roster.Join(55, 4) == -1);
	roster.Leave(1);
	expect("reuse", roster.Join(55, 4) == 1 && roster.occupied == 15);
	expect("stale", !roster.Ready(oldSession, rev, true) && !roster.Ready(55, rev, true));
	expect("reset", !roster.CanStart(brain) && roster.ready == 0);
	expect("cleared slot", roster.revision == rev + 2 && roster.GetSetup().PlayerTeams[1] == -1 && roster.GetPlayer(1).name.empty() && roster.GetPlayer(1).acknowledged == 0);
	expect("former owner", !roster.Ready(oldSession, roster.revision, true) && !roster.RequestTeam(oldSession, 1, brain));
	expect("own team", !roster.RequestTeam(55, 2, brain) && roster.RequestTeam(55, 1, brain) && roster.TechOwner(1) == 1 && roster.GetSetup().PlayerTeams == Teams{0, 1, 1, 1});
	expect("incompatible", roster.Ready(33, roster.revision, true) && roster.Ready(44, roster.revision, true) && roster.Ready(55, roster.revision, true) && !roster.CanStart(brain));
	roster.Leave(1);
	roster.Leave(2);
	const uint64_t sparse = roster.revision;
	expect("sparse", roster.occupied == 9 && roster.TechOwner(1) == 3 && roster.Ready(44, sparse, true) && roster.CanStart(brain));
	expect("sparse snapshot", copied.ReadSnapshot(roster.Snapshot()) && copied.CanStart(brain) && copied.GetPlayer(1).name.empty());
	expect("withdraw", roster.Ready(44, sparse, false) && !roster.CanStart(brain) && roster.Ready(44, sparse, true));
	expect("unchanged", roster.SetPlayer(3, "Player3", scheme, true) && roster.SetSetup(roster.GetSetup(), brain) && roster.revision == sparse && roster.CanStart(brain));
	controls.SetPreset(InputScheme::PresetWASDKeys);
	expect("scheme", roster.SetPlayer(3, "Player3", controls.ToFixedFields(), true) && roster.revision == sparse + 1 && !roster.CanStart(brain) && roster.ready == 0);
	setup = roster.GetSetup();
	setup.FogOfWar = !setup.FogOfWar;
	expect("options", roster.Ready(44, roster.revision, true) && roster.SetSetup(setup, brain) && roster.revision == sparse + 2 && roster.ready == 0);
	expect("unassigned", roster.RequestTeam(44, -1, brain) && roster.Ready(44, roster.revision, true) && !roster.CanStart(brain));
	setup = roster.GetSetup();
	setup.CPUs = 2;
	expect("CPU excluded", roster.SetSetup(setup, brain) && !roster.RequestTeam(44, 1, brain));
	expect("co-op", roster.RequestTeam(44, 0, brain) && roster.Ready(44, roster.revision, true) && roster.CanStart(brain));
	NetLobby::Setup parsed;
	expect("published setup", parsed.FromText(roster.GetSetup().ToText()) && parsed.Occupied == 9 && parsed.Revision == roster.revision && parsed.CPUs == 2 && parsed.HasPlayersOnTeams());

	// Both guests have received slots but neither has supplied its identity.
	// Use only loopback replies, without pumping the announcement socket.
	expect("start pending lobby", NetLobby::StartHosting());
	std::string cyrillic;
	for (size_t i = 0; i < NetLockstep::c_ChatMaxLength; ++i) {
		cyrillic += "\xd0\xb6";
	}
	expect("lobby chat counts characters", NetLobby::CanSendChat(cyrillic) && !NetLobby::CanSendChat(cyrillic + "a"));
	expect("reject malformed lobby chat", !NetLobby::CanSendChat("a\xd0") && !NetLobby::CanSendChat("a\nb") && !NetLobby::CanSendChat("  "));
	NetLobby::SetHostedSetup(setup);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	NetLinks first(1, NetSocket::OpenUDP()), second(2, NetSocket::OpenUDP()), third(3, NetSocket::OpenUDP()), extra(1, NetSocket::OpenUDP());
	auto bindGuest = [&](int fd) {
		address.sin_port = 0;
		socklen_t size = sizeof(address);
		expect("pending endpoint", fd >= 0 && bind(fd, reinterpret_cast<sockaddr*>(&address), size) == 0 &&
		       getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) == 0);
	};
	sockaddr_in client{};
	auto receive = [&]() -> std::string {
		char data[128];
		socklen_t size = sizeof(client);
		if (!NetSocket::WaitToReceive(extra.Socket(), 200)) {
			return {};
		}
		const int n = NetSocket::ReceiveNow(extra.Socket(), data, sizeof(data), reinterpret_cast<sockaddr*>(&client), &size);
		return n > 0 ? std::string(data, n) : "";
	};
	const auto lobby = NetLobby::GetLANID();
	const auto stale = lobby == 1 ? 2 : 1;
	auto hello = [&](int nonce, uint64_t id) {
		NetLobby::HandleHostSide(std::format("L hello\n{}\n{}\n{}", NetLobby::c_SimVersion, nonce, id), address);
	};
	bindGuest(extra.Socket());
	NetLobby::HandleHostSide(std::format("L probe\n{}\n111", stale), address);
	NetLobby::HandleHostSide(std::format("L probe\n{}\n222", lobby), address);
	expect("only the current LAN lobby answers probes without taking a seat", receive() == "L path\n222" && NetLobby::GetRoster().occupied == 1);
	NetLobby::HandleHostSide(std::format("L hello\n{}\n332\n-", NetLobby::c_SimVersion), address);
	expect("LAN admission requires a lobby ID", NetLobby::GetRoster().occupied == 1);
	hello(333, stale);
	expect("a stale LAN listing cannot reserve a seat", receive() == "L reply\n333\nexpired" && NetLobby::GetRoster().occupied == 1);
	const auto extraAddress = address;
	bindGuest(first.Socket());
	hello(1 + first.Socket(), lobby);
	bindGuest(second.Socket());
	hello(1 + second.Socket(), lobby);
	const auto pending = NetLobby::GetRoster().GetSetup();
	expect("pending identities", !NetLobby::HasPeer() && pending.Occupied == 7);
	expect("pending capacity", !NetLobby::CanSelect(duel) && !NetLobby::CanSelect(nullptr) && NetLobby::CanSelect(activity));
	setup.ActivityPreset = duel->GetModuleAndPresetName();
	NetLobby::SetHostedSetup(setup);
	expect("pending setup", NetLobby::GetRoster().GetSetup() == pending && NetLobby::GetSetup().ActivityPreset == pending.ActivityPreset &&
	       NetLobby::GetError().find("cannot fit") != std::string::npos);
	const auto oldSlot = NetLobby::GetRoster().GetPlayer(2).session;
	NetLobby::Kick(2);
	hello(1 + second.Socket(), lobby);
	expect("kicked guest's delayed hello stays revoked", NetLobby::GetRoster().occupied == 3);
	hello(1000 + second.Socket(), lobby);
	expect("manual rejoin at the same endpoint", NetLobby::GetRoster().occupied == 7 && NetLobby::GetRoster().GetPlayer(2).session != oldSlot);
	bindGuest(third.Socket());
	hello(1 + third.Socket(), lobby);
	address = extraAddress;
	const int nonce = 1 + extra.Socket();
	const auto full = std::format("L reply\n{}\nfull", nonce);
	hello(nonce, lobby);
	expect("LAN full reply", receive() == full && NetLobby::GetRoster().occupied == 15);
	// Lose the first rejection, then retry after a slot opens.
	NetLobby::Kick(3);
	hello(nonce, lobby);
	expect("LAN full retry cannot claim a freed slot", receive() == full && NetLobby::GetRoster().occupied == 7);
	NetLobby::Leave();

	// One host on two interfaces, and another with the same name and game port.
	const auto listing = std::format("CCCPLAN1\n{}\n0\nPlayer\nDuel\nHills\n{}\n1\n2\n", ntohs(address.sin_port), NetLobby::c_SimVersion);
	sockaddr_in other = address;
	other.sin_addr.s_addr = htonl(INADDR_LOOPBACK + 1);
	NetLobby::HandleAnnouncement(listing + "0", address);
	NetLobby::HandleAnnouncement(listing + "42extra", address);
	expect("reject invalid LAN identifiers", NetLobby::GetGames().empty());
	NetLobby::HandleAnnouncement(listing + "42", other);
	NetLobby::HandleAnnouncement(listing + "42", address);
	NetLobby::HandleAnnouncement(listing + "42", other);
	expect("one listing per LAN host", NetLobby::GetGames().size() == 1 && NetLobby::GetGames().front().Addresses.size() == 2);
	NetLobby::HandleAnnouncement(listing + "43", other);
	expect("same-name LAN hosts stay separate", NetLobby::GetGames().size() == 2);
	using namespace std::chrono_literals;
	if (!NetLobby::GetGames().empty()) {
		expect("join multi-interface host", NetLobby::Join(NetLobby::GetGames().front()));
		const auto start = std::chrono::steady_clock::now();
		NetLobby::Update(start);
		const auto probe = receive();
		constexpr std::string_view prefix = "L probe\n42\n";
		expect("check reachability before reserving a seat", probe.starts_with(prefix));
		if (probe.starts_with(prefix)) {
			auto reply = [&](int fd, const std::string& text) {
				sendto(fd, text.data(), static_cast<int>(text.size()), 0, reinterpret_cast<sockaddr*>(&client), sizeof(client));
			};
			const auto answer = "L path\n" + probe.substr(prefix.size());
			reply(first.Socket(), answer);
			reply(extra.Socket(), "L path\n0");
			NetLobby::Update(start);
			expect("ignore wrong endpoint and challenge", !NetSocket::WaitToReceive(extra.Socket(), 10));
			reply(extra.Socket(), answer);
			// Hold the clock at the probe deadline while loopback delivers the reply.
			const auto confirmed = start + 3s;
			std::string request;
			expect("join the responding interface with the selected LAN ID", PumpUntil([&] {
				NetLobby::Update(confirmed);
				if (NetSocket::WaitToReceive(extra.Socket(), 0)) {
					request = receive();
				}
				return request.starts_with("L hello\n");
			}) && request.ends_with("\n42"));
			NetLobby::Update(confirmed + 3s);
			expect("LAN join gets a full reply window after probing", NetLobby::IsJoined() && receive() == request);
			NetLobby::Update(confirmed + 3001ms);
			expect("LAN retries after probing expire", !NetLobby::IsJoined());
		}
	}
	NetLobby::Leave();

	// A stalled menu can delay the first update longer than the entire LAN timeout.
	NetLobby::Game game{42, ntohs(address.sin_port)};
	game.Addresses.push_back({address.sin_addr.s_addr, std::chrono::steady_clock::now()});
	game.Version = NetLobby::c_SimVersion;
	expect("start LAN join", NetLobby::Join(game));
	const auto firstUpdate = std::chrono::steady_clock::now() + 4s;
	NetLobby::Update(firstUpdate);
	expect("delayed first LAN request", NetLobby::IsJoined() && receive().ends_with("\n42"));
	NetLobby::Update(firstUpdate + 3s);
	expect("LAN join gets the full reply window", NetLobby::IsJoined());
	NetLobby::Update(firstUpdate + 3001ms);
	expect("LAN retries do not extend the timeout", !NetLobby::IsJoined() && !NetLobby::GetError().empty());
	NetLobby::Leave();
	return allPassed;
}

static bool CheckFrames() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: network frames " << name << std::endl;
			allPassed = false;
		}
	};
	std::array<Lines, 4> burst;
	for (int p = 0; p < 4; ++p) {
		burst[p] = {std::string(6999, 'a' + p), std::to_string(p)};
	}
	NetFrames q(15, 31);
	auto submit = [&](int slot, Tick tick, const Lines& lines) {
		return q.Submit(slot, {tick, lines, slot ? 0 : 3});
	};
	for (int p: {3, 0, 2}) {
		submit(p, 31, burst[p]);
	}
	expect("gap", !q.Commit());
	expect("repeat", submit(3, 31, burst[3]) && !submit(3, 31, {}));
	expect("empty", submit(1, 31, {}));
	auto f = q.Commit();
	expect("once", f && f->tick == 31 && f->inputs[3] == burst[3] && !q.Commit());
	expect("immutable", !submit(1, 31, burst[1]) && submit(3, 31, burst[3]));
	if (!allPassed) {
		return false;
	}

	// P2 and P3 leave with input queued for both the next and a later tick.
	for (int p: {0, 1, 2, 3}) {
		submit(p, 33, burst[p]);
	}
	expect("next only", !q.Commit() && q.Next() == 32);
	submit(1, 32, burst[1]);
	submit(2, 32, burst[2]);
	for (int p: {2, 1, 1, 0, -1, 4}) {
		q.Remove(p);
	}
	expect("removed", !submit(1, 32, {}) && submit(0, 32, {}) && submit(3, 32, burst[3]));
	auto departure = q.Commit();
	auto later = q.Commit();
	expect("departure", departure && departure->tick == 32 && departure->active == 9 && departure->removed == 6 && departure->inputs[1].empty() && departure->inputs[2].empty());
	expect("future", later && later->tick == 33 && later->active == 9 && !later->removed && later->inputs[1].empty() && later->inputs[2].empty() && later->inputs[3] == burst[3]);
	expect("frozen", f->active == 15 && !f->removed && f->inputs[2] == burst[2]);
	expect("window", !submit(-1, 34, {}) && !submit(4, 34, {}) && submit(0, 153, {}) && !submit(0, 154, {}));
	const Lines oversized{std::string(7000, 'a'), "b"};
	expect("bounds", !submit(0, 34, oversized) && !submit(0, 34, Lines(1001, "x")) && NetFrames::Encode(Contribution{34, oversized}).empty());

	// Send three maximum-size contributions on the same logical link.
	std::vector<std::string> records;
	for (Tick tick = 31; tick <= 33; ++tick) {
		records.push_back(NetFrames::Encode(Contribution{tick, burst[0], 3}));
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(34567);
	const int fd = NetSocket::OpenUDP();
	NetLinks sender(0, fd), receiver(3);
	expect("bind", fd >= 0 && sender.Bind(3, address, 11) && receiver.Bind(0, address, 11));
	std::vector<std::string> wire;
	sender.SetSender([&](int, const sockaddr_in&, std::string_view datagram) {
		// Withhold an input fragment even if a slow run sent a heartbeat.
		if (datagram.starts_with("CCL2") && datagram.size() >= NetFragments::c_LinkHeaderBytes && static_cast<uint8_t>(datagram[6]) == static_cast<uint8_t>(NetLinks::Channel::Input)) {
			wire.emplace_back(datagram);
		}
		return true;
	});
	for (const auto& record: records) {
		expect("queue", sender.Send(3, record));
	}
	sender.Pump();
	sender.Pump();
	expect("multiple groups", wire.size() > NetFragments::c_MaxPieces);
	if (!allPassed) {
		return false;
	}
	NetFrames guest(9, 31);
	for (size_t i = 0; i + 1 < wire.size(); ++i) {
		receiver.Accept(0, wire[i]);
	}
	for (size_t i = 0; i + 1 < records.size(); ++i) {
		auto packet = receiver.Take();
		expect("partial", packet && packet->payload == records[i] && guest.Accept(*packet) && !guest.Commit());
	}
	expect("last fragment withheld", !receiver.Take() && receiver.Accept(0, wire.back()));
	auto finalPacket = receiver.Take();
	expect("ordered", finalPacket && guest.Accept(*finalPacket) && guest.Next() == 31);
	for (Tick tick = 31; tick <= 33; ++tick) {
		expect("local", guest.Submit(3, {tick, {}}));
		auto frame = guest.Commit();
		expect("once", frame && frame->inputs[0] == burst[0] && guest.Accept({0, records[tick - 31]}) && !guest.Commit());
	}

	NetFrames host(13, 31);
	const auto input = NetFrames::Encode(Contribution{31, burst[3]});
	expect("sender", !input.empty() && !host.Accept({0, input}) && !host.Accept({1, input}) && !host.Accept({3, records.back()}));
	expect("malformed", !host.Accept({3, input.substr(0, input.size() - 1)}) && !host.Accept({3, input + "x"}) && !host.Accept({3, ""}));
	// A count of 1,001 zero-length lines and one 7,001-byte line are well formed but over the limits.
	const std::string header = input.substr(0, 11);
	expect("wire bounds", !host.Accept({3, header + "\x03\xe9" + std::string(2002, '\0')}) && !host.Accept({3, header + std::string("\0\1\x1b\x59", 4) + std::string(7001, 'a')}));
	Tick accepted = -1;
	expect("invalid receipt", !host.Accept({3, input + "x"}, &accepted) && accepted == -1);
	expect("guest input", host.Accept({3, input}, &accepted) && accepted == 31 && host.Accept({2, NetFrames::Encode(Contribution{31, {}})}) && host.Submit(0, {31, {}, 3}));
	auto bound = host.Commit();
	expect("link identity", bound && bound->inputs[3] == burst[3] && bound->inputs[2].empty());
	return allPassed;
}

static bool CheckMeshFrames() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: mesh frames " << name << std::endl;
			allPassed = false;
		}
	};
	NetFrames q(13, 31);
	auto send = [&q](int slot, const Contribution& input) {
		return q.Accept({slot, NetFrames::Encode(input)});
	};
	const Contribution host{31, {"move"}, 5, 3};
	const Contribution chat{31, {"chat hello", "jump"}};
	expect("timing owner", !send(3, host) && !send(0, chat) && !send(1, chat));
	expect("timing bounds", NetFrames::Encode(Contribution{31, {}, 31, 3}).empty() && NetFrames::Encode(Contribution{31, {}, 1, 4}).empty());
	expect("future window", send(0, {150, {}, 30}) && !send(0, {151, {}, 1}));
	expect("local validation", !q.Submit(3, host) && !q.Submit(0, chat) && !q.Submit(2, {31, Lines(1001)}));
	expect("host", q.Submit(0, host) && send(0, host));
	Tick accepted = -1;
	expect("reject malformed receipt", !q.Accept({3, "bad"}, &accepted) && accepted == -1);
	expect("duplicate", q.Accept({3, NetFrames::Encode(chat)}, &accepted) && accepted == 31 && send(3, chat));
	expect("conflicts", !send(3, {31, {"chat different"}}) && !send(0, {31, {"move"}, 6, 3}));
	expect("incomplete", !q.Commit());
	const auto empty = NetFrames::Encode(Contribution{31, {}});
	expect("malformed", !q.Accept({2, empty + "x"}) && !q.Accept({2, empty.substr(0, empty.size() - 1)}));
	const auto header = empty.substr(0, empty.size() - 2);
	expect("oversized", !q.Accept({2, header + "\x03\xe9" + std::string(2002, '\0')}) &&
	                    !q.Accept({2, header + std::string("\0\1\x1b\x59", 4) + std::string(7001, 'a')}));
	expect("local bounds", NetFrames::Encode(Contribution{31, Lines(1001)}).empty() && NetFrames::Encode(Contribution{31, {std::string(7001, 'a')}}).empty());
	expect("explicit empty", !q.Commit() && send(2, {31, {}}) && !q.Applied(31));
	auto frame = q.Commit();
	expect("ordered", frame && frame->tick == 31 && frame->active == 13 && frame->delay == 5 && frame->slowSlot == 3 &&
	                  frame->inputs[0] == host.lines && frame->inputs[2].empty() && frame->inputs[3] == chat.lines);
	expect("once", q.Applied(31) && !q.Commit());
	if (!allPassed) {
		return false;
	}
	const Frame original = *q.Applied(31);
	auto changed = original;
	changed.inputs[3][0] = "chat goodbye";
	expect("chat digest", NetFrames::Digest(changed) != NetFrames::Digest(original));
	changed.inputs[3] = {"chat hellojump"};
	expect("line boundaries", NetFrames::Digest(changed) != NetFrames::Digest(original));
	changed = original;
	++changed.delay;
	expect("timing digest", NetFrames::Digest(changed) != NetFrames::Digest(original));
	changed = original;
	changed.slowSlot = 2;
	expect("slow slot digest", NetFrames::Digest(changed) != NetFrames::Digest(original));
	changed = original;
	changed.active = 15;
	expect("active digest", NetFrames::Digest(changed) != NetFrames::Digest(original));
	changed = original;
	++changed.tick;
	expect("tick digest", NetFrames::Digest(changed) != NetFrames::Digest(original));
	expect("retained conflict", send(3, chat) && !send(3, {31, {}}) && !send(0, {31, {"move"}, 5, 2}));

	q.Remove(3, "left");
	q.Remove(2, "timeout");
	q.ResetPending(7);
	expect("rebuild", send(0, {32, {}, 1}));
	auto departure = q.Commit();
	expect("boundary", departure && departure->epoch == 7 && departure->removed == 12 && departure->reasons[2] == "timeout" && departure->reasons[3] == "left");
	if (!allPassed) {
		return false;
	}
	changed = *departure;
	++changed.epoch;
	expect("epoch digest", NetFrames::Digest(changed) != NetFrames::Digest(*departure));
	changed = *departure;
	changed.reasons[2] = "left";
	expect("reason digest", NetFrames::Digest(changed) != NetFrames::Digest(*departure));
	changed = *departure;
	changed.removed = 4;
	expect("removed digest", NetFrames::Digest(changed) != NetFrames::Digest(*departure));
	for (Tick tick = 33; tick <= 150; ++tick) {
		expect("history", send(0, {tick, {}, 1}) && q.Commit());
	}
	expect("retained edge", q.Applied(31) && send(3, chat) && !send(3, {31, {}}) && q.Applied(150) && q.Applied(150)->reasons[2].empty());
	expect("eviction", send(0, {151, {}, 1}) && q.Commit() && !q.Applied(31) && q.Applied(32));
	expect("obsolete", send(0, {31, {}, 1}) && q.Next() == 152 && !q.Commit());
	return allPassed;
}

static bool CheckMeshBoundary() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: mesh boundary " << name << std::endl;
			allPassed = false;
		}
	};
	NetBoundary b;
	b.Begin(1, 13);
	expect("wait for P4", b.Report(0, 1, 104) && b.Report(2, 1, 106) && !b.Target());
	expect("first unapplied", b.Report(3, 1, 105) && b.Target() == 106);
	expect("immutable reports", !b.Report(3, 1, 106) && !b.Report(1, 1, 106));

	NetFrames p1(15, 104), p3(15, 104), p4(15, 104);
	for (auto* frames: {&p1, &p3, &p4}) {
		for (Tick tick = 104; tick <= 107; ++tick) {
			expect("timing", frames->Submit(0, {tick, {}, 5, 2}));
			expect("survivors", frames->Submit(2, {tick, {"chat"}}) && frames->Submit(3, {tick, {}}));
			if (tick != 105 || frames == &p3) {
				expect("departing guest", frames->Submit(1, {tick, {"original"}}));
			}
		}
	}
	expect("uneven progress", p3.Commit() && p3.Commit() && p4.Commit() && p1.Next() == 104 && p4.Next() == 105);
	expect("no invented input", p1.Commit() && !p1.Commit() && !p4.Commit());
	const auto original = p3.Record(1, 105);
	expect("repair through host", !original.empty() && p1.Accept({1, original}) && p4.Accept({1, p1.Record(1, 105)}));
	expect("reject conflict", !p1.Submit(1, {105, {"changed"}}) && !p3.Submit(0, {105, {}, 6, 2}));
	expect("catch up", p1.Commit() && p4.Commit());
	for (Tick tick: {104, 105}) {
		const auto digest = NetFrames::Digest(*p3.Applied(tick));
		expect("identical history", p1.Applied(tick) && p4.Applied(tick) && NetFrames::Digest(*p1.Applied(tick)) == digest && NetFrames::Digest(*p4.Applied(tick)) == digest);
	}
	expect("arrive", !b.Arrive(0, 105, 91) && b.Arrive(0, 106, 91) && b.Arrive(2, 106, 91) && !b.Complete());
	expect("no early release", !b.Release(1, 106, 13));
	auto revised = b;
	revised.Begin(2, 9);
	expect("announced target cannot retreat", revised.Report(0, 2, 104) && revised.Report(3, 2, 105) && revised.Target() == 106);
	revised = b;
	revised.Begin(2, 5);
	expect("P4 gone", !revised.Report(3, 1, 105) && revised.Report(0, 2, 106) && revised.Report(2, 2, 106) && revised.Target() == 106);
	expect("new agreement", revised.Arrive(2, 106, 92) && revised.Arrive(0, 106, 91) && revised.Complete() && revised.Divergent() == 4);
	expect("all arrived", b.Arrive(3, 106, 91) && b.Complete() && !b.Divergent());
	expect("one release", !b.Release(0, 106, 13) && b.Release(1, 106, 13) && !b.Release(1, 106, 13));
	for (auto* frames: {&p1, &p3, &p4}) {
		frames->Remove(1, "left the game");
		auto first = frames->Commit();
		auto later = frames->Commit();
		expect("late repair", frames->Record(1, 105) == original && frames->Accept({1, original}) && !frames->Submit(1, {105, {"wrong"}}));
		expect("exactly one removal", first && first->tick == 106 && first->active == 13 && first->removed == 2 && first->inputs[1].empty() &&
		       later && !later->removed && later->inputs[1].empty() && later->inputs[2] == Lines{"chat"});
	}
	return allPassed;
}

// Start directly after launch to isolate the control and history paths.
namespace RTE {
	bool CheckReconnect() {
		using namespace std::chrono_literals;
		bool passed = true;
		auto expect = [&](std::string_view name, bool ok) {
			if (!ok) {
				std::cerr << "Reconnect check failed: " << name << std::endl;
				passed = false;
			}
		};
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = htons(34560);
		NetMatch host(NetLinks(), 3, 0, 42), guest(NetLinks(1), 3, 1, 42);
		expect("bind", host.Links().Bind(1, address, 11, 42) && guest.Links().Bind(0, address, 11, 42));
		for (auto* match: {&host, &guest}) {
			match->m_Agreement = "ready";
			match->m_Loaded = match->m_ControlPeers;
			match->m_InitialDelay = 3;
			match->Submit(1, {match == &host ? "P1" : "P2"}, 1, 77, false);
		}
		host.Links().SetSender([&](int, const sockaddr_in&, std::string_view wire) { return guest.Links().Accept(0, wire); });
		std::string proof;
		guest.Links().SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			if (wire.find("back ") != wire.npos) {
				proof = wire;
			}
			return host.Links().Accept(1, wire);
		});
		auto pump = [&] {
			host.Pump();
			host.Links().Flush();
			guest.Pump();
			guest.Links().Flush();
		};
		const auto start = NetLinks::Clock::now();
		host.CheckConnections(start, start + 2s);
		expect("short hitch", !host.Reconnecting());
		host.CheckConnections(start, start + 3s);
		expect("reserved", host.ReconnectSeconds(1, start + 3s) == 30 && !host.Take());
		const auto reply = std::format("back {:016x}", host.m_Reservations[1].challenge);
		host.Control({1, std::format("back {:016x}", host.m_Reservations[1].challenge == 1 ? 2 : 1)});
		expect("wrong challenge", host.Reconnecting());
		for (int i = 0; i < 12; ++i) {
			pump();
		}
		expect("verified link", !host.Reconnecting() && !guest.ReconnectSeconds(1, start + 4s));
		expect("stopped before applying input", host.AtBoundary() && guest.AtBoundary() && !host.Take() && !guest.Take());
		guest.Control({0, "recovering 0a"});
		guest.NoteProgress(90);
		expect("local transfer does not replace group progress", guest.RecoveryPercent() == 10);
		guest.ExpectResume(false, 0);
		host.Resume(42, 0, {});
		for (int i = 0; i < 8; ++i) {
			pump();
		}
		expect("release", guest.Released());
		guest.Resume(42, 0, {});
		const auto a = host.Take(), b = guest.Take();
		expect("original slot and input exactly once", a && b && a->active == 3 && a->inputs[1] == Lines{"P2"} &&
		       NetFrames::Digest(*a) == NetFrames::Digest(*b) && !host.Take() && !guest.Take());
		expect("no protocol errors", host.Error().empty() && guest.Error().empty());
		NetRecovery transfer(0), receiver(0);
		transfer.Begin(2, 3, 0);
		receiver.Begin(2, 3, 0);
		expect("start transfer", transfer.Request(2, std::make_shared<const std::string>(2000, 'x')) && transfer.Percent() == 0);
		expect("send first half", !transfer.Pump(host.Links(), true, 1) && transfer.Percent() == 50);
		host.Links().Flush();
		expect("receive first half", !receiver.Pump(guest.Links(), false) && receiver.Percent() == 50);
		host.Reserve(1, start);
		host.Control({1, reply});
		expect("old reply ignored", host.Reconnecting());
		host.ContinueWithout(1);
		expect("confirmed removal", !host.Guests() && !host.Reconnecting());
		expect("revoked session", !proof.empty() && !host.Links().Accept(1, proof));
		NetMatch timed(NetLinks(), 3, 0, 42);
		timed.m_InitialDelay = 3;
		timed.m_Loaded = 2;
		timed.Reserve(1, start - 31s);
		const auto deadline = timed.m_Reservations[1].until;
		const auto answer = std::format("back {:016x}", timed.m_Reservations[1].challenge);
		timed.Control({1, answer, deadline});
		expect("exclusive deadline", timed.Reconnecting());
		timed.Control({1, answer, deadline - 1ms});
		expect("on-time reply processed late", !timed.Reconnecting());

		NetMatch queued(NetLinks(), 3, 0, 42);
		NetLinks sender(1);
		queued.m_InitialDelay = 3;
		queued.m_Loaded = 2;
		queued.Reserve(1, start);
		expect("queue bind", queued.Links().Bind(1, address, 11, 42) && sender.Bind(0, address, 11, 42));
		sender.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return queued.Links().Accept(1, wire); });
		expect("enqueue proof", sender.Send(0, std::format("back {:016x}", queued.m_Reservations[1].challenge), NetLinks::Channel::Control));
		sender.Flush();
		queued.CheckConnections(start, start + 30s);
		expect("drain before timeout", queued.Guests() == 2 && !queued.Reconnecting());

		const auto outage = NetLinks::Clock::now();
		guest.CheckConnections(outage, outage + 3s);
		guest.Control({0, "hold 1 1e", outage + 15s});
		expect("delayed hold respects local outage", guest.ReconnectSeconds(1, outage + 15s) == 18);
		guest.Control({0, "hold 1 0c", outage + 16s});
		guest.Control({0, "hold 1 1e", outage + 17s});
		expect("host can only shorten countdown", guest.ReconnectSeconds(1, outage + 17s) == 11);
		expect("valid countdown messages", guest.Error().empty());
		NetMatch delayed(NetLinks(), 3, 0, 42);
		delayed.m_InitialDelay = 3;
		delayed.CheckConnections(start, start + 6s);
		delayed.CheckConnections(start, start + 35s + 1ms);
		expect("silence limit respects reservation", !delayed.WaitStatus(start, start + 35s + 1ms, 35s).silent);
		guest.Control({0, "free 1"});
		guest.Control({0, delayed.m_Outgoing[1].back().second, outage + 18s});
		expect("refresh remaining second", guest.ReconnectSeconds(1, outage + 18s) == 1);
		delayed.m_Finishing = true;
		expect("final comparison still times out", delayed.WaitStatus(start, start + 36s, 10s).silent);
		NetRecovery slow(0);
		slow.Begin(2, 7, 0);
		expect("start parallel transfers", slow.Request(6, std::make_shared<const std::string>("V")));
		const auto sent = NetLinks::Clock::now();
		expect("hold during transfer", slow.Stalled(2, sent + 53s) < 0);
		expect("only unreserved link expires", slow.Stalled(2, sent + 61s) == 2);
		slow.Remove(2);
		expect("resume with remaining time", slow.Stalled(0, sent + 76s) < 0);
		expect("still bounded after return", slow.Stalled(0, sent + 84s) == 1);
		NetMatch group(NetLinks(), 15, 0, 42);
		group.m_InitialDelay = 3;
		group.CheckConnections(start, start + 3s);
		group.DropGuest(1, "left the game");
		group.ContinueWithout(2);
		group.CheckConnections(start, start + 32s);
		expect("independent slots", group.Guests() == 8 && group.ReconnectSeconds(3, start + 32s) == 1);
		group.CheckConnections(start, start + 33s);
		expect("expired", !group.Guests() && !group.Reconnecting() && group.DepartureReason(3) == "timed out");
		return passed;
	}

	bool CheckMatchRepair() {
		using namespace std::chrono_literals;
		bool allPassed = true;
		auto expect = [&](std::string_view name, bool passed) {
			if (!passed) {
				std::cerr << "Security check failed: mesh repair " << name << std::endl;
				allPassed = false;
			}
		};
		// Dropping P2 during a rebuild makes the online snapshot due on
		// the same pump that must release the rebuilt P3 into epoch one.
		{
			NetMatch rebuilding(NetLinks(), 7, 0, 42);
			NetLinks survivor(2);
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			address.sin_port = htons(34560);
			auto& links = rebuilding.Links();
			expect("rebuild admission", links.Bind(1, address, 11, 42) && links.Bind(2, address, 22, 42) && survivor.Bind(0, address, 22, 42));
			uint64_t revision = 0;
			rebuilding.Mesh().SetRequest([&](Mask, const std::array<uint64_t, 3>&, uint64_t) { return ++revision; });
			expect("initial pair offers", rebuilding.Mesh().Load(links));
			rebuilding.m_Agreement = "ready";
			rebuilding.m_InitialDelay = 3;
			rebuilding.DropGuest(1, "left the game");
			rebuilding.m_Boundary = 1;
			auto& stop = rebuilding.m_Stop;
			expect("rebuild stop", stop.Report(2, 1, 1) && stop.Arrive(0, 1, 77) && stop.Arrive(2, 1, 77));
			survivor.ExpectRelease(1);
			links.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
				survivor.AcceptFrom(address, wire);
				return true;
			});
			rebuilding.Resume(42, 1, {});
			rebuilding.Pump();
			links.Flush();
			using Channel = NetLinks::Channel;
			const auto first = survivor.Take(Channel::Control);
			expect("resume precedes renewal", rebuilding.Error().empty() && !survivor.AwaitingRelease() && first && first->payload == "resume");
			bool renewed = false;
			while (auto message = survivor.Take(Channel::Control)) {
				renewed |= message->payload == "renew 0000000000000002";
			}
			expect("renewal delivered after resume", renewed);
		}
		NetMatch coordinator(NetLinks(), 15, 0, 42);
		coordinator.m_Compared[3] = 1;
		expect("first gap", coordinator.RepairControl(3, "gap", 1, 1, {}));
		coordinator.Repair();
		// P4 received P2's original directly, then requested P3's record.
		expect("second gap", coordinator.RepairControl(3, "gap", 1, 2, {}));
		coordinator.Repair();
		const auto first = std::string(1, char(3)) + NetFrames::Encode(Contribution{1, {"P2"}});
		const auto second = std::string(1, char(3)) + NetFrames::Encode(Contribution{1, {"P3"}});
		expect("wrong donor", !coordinator.RepairControl(2, "copy", 1, 1, first));
		expect("late first donor", coordinator.RepairControl(1, "copy", 1, 1, first) && coordinator.m_Frames.Has(1, 1));
		expect("second donor", coordinator.RepairControl(2, "copy", 1, 2, second) && coordinator.m_Frames.Has(2, 1));
		expect("conflicting retry", !coordinator.RepairControl(1, "copy", 1, 1, second));

		NetMatch host(NetLinks(0, NetSocket::OpenUDP()), 7, 0, 42);
		NetMatch guest(NetLinks(2, NetSocket::OpenUDP()), 7, 2, 42);
		auto bindLocal = [](NetMatch& match, NetMatch& peer) {
			match.m_Loaded = match.m_ControlPeers;
			match.m_InitialDelay = 3;
			match.m_Agreement = "ready";
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socklen_t size = sizeof(address);
			const int socket = match.Links().Socket();
			return socket >= 0 && !bind(socket, reinterpret_cast<sockaddr*>(&address), size) &&
			       !getsockname(socket, reinterpret_cast<sockaddr*>(&address), &size) && peer.Links().Bind(match.m_Local, address, 33, 42);
		};
		if (!bindLocal(host, guest) || !bindLocal(guest, host)) {
			expect("loopback bind", false);
			return false;
		}
		host.Submit(1, {"P1"}, 1, 77, false);
		guest.Submit(1, {"P3"}, 1, 77, false);
		expect("only P3 has final P2", guest.m_Frames.Submit(1, {1, {"P2"}}));
		std::optional<Frame> final;
		PumpUntil([&] {
			host.Pump();
			guest.Pump();
			final = guest.Take();
			return final.has_value();
		});
		if (!final || host.Take()) {
			expect("leading terminal tick", false);
			return false;
		}
		std::thread finishing([&]() { guest.Finish(0); });
		const auto until = NetLinks::Clock::now() + 2s;
		while (!host.m_Finished && NetLinks::Clock::now() < until) {
			host.Pump();
			std::this_thread::sleep_for(1ms);
		}
		expect("P3 finished before drop", host.m_Finished == 4);
		host.DropGuest(1, "left the game");
		std::optional<Frame> repaired;
		while (!repaired && host.Error().empty() && NetLinks::Clock::now() < until) {
			host.Pump();
			repaired = host.Take();
			std::this_thread::sleep_for(1ms);
		}
		if (repaired) {
			host.Finish(0);
		} else {
			host.Leave();
		}
		finishing.join();
		expect("terminal repair", repaired && NetFrames::Digest(*final) == NetFrames::Digest(*repaired));
		expect("final handshake without another tick", host.Error().empty() && guest.Error().empty() && host.Next() == 2 && guest.Next() == 2 &&
		       host.m_Finished == 4 && guest.m_Finished == 1 && !host.m_Frames.Removed() && !guest.m_Frames.Removed());
		return allPassed;
	}
}

static bool CheckMatchWaits() {
	using namespace std::chrono_literals;
	using Clock = NetLinks::Clock;
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: match wait " << name << std::endl;
			allPassed = false;
		}
	};
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(34567);
	NetLinks links;
	NetLinks guest(1, NetSocket::OpenUDP());
	expect("bind", links.Bind(1, address, 11) && guest.Bind(0, address, 11));
	address.sin_port = htons(34568);
	expect("second peer", links.Bind(2, address, 22));
	const auto silentSince = links.LastHeard(2);
	std::this_thread::sleep_for(2ms);
	// P2 delivers a real fragmented record. P3 sends nothing.
	guest.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return links.Accept(1, wire); });
	expect("transfer", guest.Send(0, NetFrames::Encode(Contribution{1, {std::string(5000, 'a')}})));
	guest.Pump();
	expect("received", links.LastHeard(1) > silentSince);
	NetMatch match(std::move(links), 7, 0, 0);
	match.Loaded(42);
	match.ConfirmTerrain();
	expect("premature confirmation ignored", !match.ReleasedForPlay());
	const auto start = silentSince - 130s;
	expect("live links can stall", match.WaitStatus(start, Clock::now(), 10s).stalled);
	match.Pump();
	const auto live = match.WaitStatus(start, Clock::now(), 10s);
	expect("progress after long wait", !live.silent && !live.stalled && match.Error().empty());
	const auto quiet = match.WaitStatus(start, silentSince + 10s + 1ms, 10s);
	expect("P2 cannot mask silent P3", quiet.silent && quiet.slot == 2 && !quiet.stalled);
	expect("loading grace", !match.WaitStatus(start, silentSince + 11s, 120s).silent);

	match.DropGuest(2, "gone");
	match.ConfirmTerrain();
	expect("departure cancels launch", !match.Error().empty() && !match.ReleasedForPlay());

	// The input and control channels may overtake each other. Hold just the
	// start release, then consume P1's first input without returning P2's.
	enum class Fault { Load, Hash, Final, Boundary };
	for (auto fault: {Fault::Load, Fault::Hash, Fault::Final, Fault::Boundary}) {
		const bool mismatch = fault == Fault::Load;
		NetLinks hostLink(0, NetSocket::OpenUDP()), guestLink(1, NetSocket::OpenUDP());
		expect("Duel bind", hostLink.Bind(1, address, 11, 42) && guestLink.Bind(0, address, 11, 42));
		NetMatch host(std::move(hostLink), 3, 0, 42), player(std::move(guestLink), 3, 1, 42);
		std::string release;
		int releases = 0;
		int verificationAttempts = 0;
		const auto scope = TerrainSync::LaunchScope(42, 0, 1);
		const auto initial = TerrainSync::LaunchDigest({}, 77);
		const auto verification = scope + "V" + initial;
		bool hold = true;
		host.Links().SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			// A synchronous probe round trip can take zero clock ticks on release builds.
			if (wire.starts_with("CCP1")) {
				std::this_thread::sleep_for(10us);
			}
			if (hold && wire.ends_with("start 3 05")) {
				++releases;
				release = wire;
			} else {
				player.Links().Accept(0, wire);
			}
			return true;
		});
		player.Links().SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			if (wire.starts_with("CCL2") && wire[6] == static_cast<char>(NetLinks::Channel::Recovery) &&
			    wire.ends_with(verification) && ++verificationAttempts == 1) {
				return true; // Simulate network loss after a successful local send.
			}
			// Suppress the whole normal input stream. Only exact repairs on
			// the control channel can get P1 through this stop.
			if (fault != Fault::Boundary || !wire.starts_with("CCL2") || wire[6] != 0) {
				host.Links().Accept(1, wire);
			}
			return true;
		});
		host.SetTarget(5);
		host.Loaded(42);
		player.Loaded(mismatch ? 43 : 42);
		expect("launch agreement or rejection", PumpUntil([&] {
			host.Pump();
			player.Pump();
			return !host.Error().empty() || (host.LaunchAgreementComplete() && player.LaunchAgreementComplete());
		}));
		if (mismatch) {
			expect("different load cancels", !host.ReleasedForPlay() && !host.Error().empty() && !player.ReleasedForPlay());
			continue;
		}
		expect("loaded waits for terrain", host.LaunchAgreementComplete() && player.LaunchAgreementComplete() && !host.ReleasedForPlay() && release.empty());
		if (fault == Fault::Hash) {
			NetRecovery sender(0), receiver(0);
			sender.Begin(0, 3, 0);
			receiver.Begin(0, 3, 0);
			TerrainSync::LaunchGuest guest({}, scope, initial);
			const auto descriptor = scope + "D" + initial;
			expect("terrain descriptor", guest.Answer(descriptor, 77) == descriptor);
			expect("request verification", sender.Request(2, std::make_shared<const std::string>(verification)) &&
			       !sender.Pump(host.Links(), true));
			host.Pump();
			player.Pump();
			expect("receive verification", !receiver.Pump(player.Links(), false));
			const auto reply = guest.Answer(receiver.Take(0), 77);
			expect("send verification", guest.Verified() && reply == verification && receiver.Reply(reply) &&
			       !receiver.Pump(player.Links(), false));
			player.ConfirmTerrain();
			player.Pump();
			host.Pump();
			expect("lost terrain acknowledgment holds roster", verificationAttempts == 1 && !sender.Pump(host.Links(), true) &&
			       sender.Take(1).empty() && !host.ReleasedForPlay() && !player.ReleasedForPlay() && !releases);
			// Only NetLinks retries. Do not issue another application request.
			const auto until = Clock::now() + 2s;
			std::string retried;
			while (retried.empty() && Clock::now() < until) {
				std::this_thread::sleep_for(1ms);
				player.Pump();
				host.Pump();
				if (sender.Pump(host.Links(), true)) {
					break;
				}
				retried = sender.Take(1);
			}
			expect("retransmitted verification", verificationAttempts == 2 && retried == verification && !releases);
			if (retried == verification) {
				host.ConfirmTerrain();
			}
		} else {
			player.ConfirmTerrain();
			host.ConfirmTerrain();
		}
		host.Pump();
		expect("single launch release", releases == 1);
		expect("release before Submit", host.ReleasedForPlay() && !release.empty() && !player.ReleasedForPlay());
		host.Submit(1, {"host"}, 1, 77, false);
		host.Pump();
		player.Pump();
		expect("no early Take", !player.Take() && player.Next() == 1 && player.RequestLoadCancellation());
		player.Pump();
		host.Pump();
		expect("crossed cancellation", host.Error().empty() && host.ReleasedForPlay());
		hold = false;
		expect("deliver release", player.Links().Accept(0, release));
		player.Pump();
		expect("release applies delay", player.ReleasedForPlay() && player.Delay() == 5 && !player.RequestLoadCancellation());
		const Lines own{"guest"};
		player.Submit(1, own, 1, 77, false);
		const auto first = player.Take();
		expect("own input without echo", first && first->inputs[1] == own && first->inputs[0] == Lines{"host"});
		expect("repeat release", host.Links().Send(1, "start 3 05", NetLinks::Channel::Control));
		host.Pump();
		player.Pump();
		expect("idempotent release", player.Error().empty() && player.Next() == 2 && !player.Take());
		host.Pump();
		if (!first) {
			continue;
		}
		if (fault == Fault::Boundary) {
			expect("P1 behind", !host.Take() && player.Next() == 2 && host.Next() == 1);
			player.Submit(2, own, 2, 88, false);
			host.Freeze();
			auto pump = [&]() {
				for (int round = 0; round < 12; ++round) {
					host.Pump();
					player.Pump();
				}
			};
			pump();
			const auto repaired = host.Take();
			expect("catch up by exact repair", repaired && NetFrames::Digest(*repaired) == NetFrames::Digest(*first) && !host.Take());
			host.Submit(2, {"next"}, 2, 88, false);
			pump();
			expect("both stopped", host.AtBoundary() && player.AtBoundary() && !host.Take() && !player.Take());
			player.ExpectResume(false, 0);
			host.Resume(42, 0, {});
			pump();
			expect("numbered release", player.Released() && host.Error().empty() && player.Error().empty());
			player.Resume(42, 0, {});
			std::this_thread::sleep_for(260ms);
			pump();
			const auto second = host.Take();
			const auto other = player.Take();
			expect("ordinary origin repair", second && other && NetFrames::Digest(*second) == NetFrames::Digest(*other));
			continue;
		}
		auto altered = *first;
		altered.inputs[1].emplace_back("Say\thello");
		const auto digest = NetFrames::Digest(altered);
		if (fault == Fault::Hash) {
			expect("consume first", host.Take().has_value());
			host.Submit(2, {}, 2, 77, false);
			expect("different preceding input", player.Links().Send(0, std::format("hash {:016x} {:016x}0{:016x}", 2, 77, digest), NetLinks::Channel::Control));
			player.Pump();
			host.Pump();
		} else {
			expect("different final input", player.Links().Send(0, std::format("done {:016x} {:016x}", 1, digest), NetLinks::Channel::Control));
			player.Pump();
			host.Pump();
			expect("finish can overtake final Take", host.Error().empty() && host.Take().has_value());
			host.Finish(0);
		}
		expect("input conflict distinct from simulation mismatch", host.Error().starts_with("Input digest mismatch") && !host.DifferingUpdates());
	}
	Lines mouse{"m 0 20 30 1 2"};
	expect("delay shrink retains mouse", NetLockstep::SampleLines(mouse, true).empty() && mouse.size() == 1);
	mouse.emplace_back("m 0 23 34 3 4");
	expect("delayed mouse applied once", NetLockstep::SampleLines(mouse, false) == Lines{"m 0 23 34 4 6"} && mouse.empty());
	return allPassed;
}

static bool CheckGroupLaunch() {
	using namespace std::chrono_literals;
	bool allPassed = true;
	auto expect = [&](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: group launch " << name << std::endl;
			allPassed = false;
		}
	};
	enum class Launch { Healthy, Sparse, Mismatch, CancelEarly, CancelLate };
	for (auto test: {Launch::Healthy, Launch::Sparse, Launch::Mismatch, Launch::CancelEarly, Launch::CancelLate}) {
		const Mask active = test == Launch::Healthy ? 15 : test == Launch::Sparse ? 13 : 7;
		const bool cancel = test == Launch::Mismatch;
		std::array<std::optional<NetMatch>, 4> matches;
		std::array<sockaddr_in, 4> addresses{};
		std::array<NetLinks, 4> links{NetLinks(0, NetSocket::OpenUDP()), NetLinks(1, NetSocket::OpenUDP()),
		                              NetLinks(2, NetSocket::OpenUDP()), NetLinks(3, NetSocket::OpenUDP())};
		for (int slot = 0; slot < 4; ++slot) {
			if (!(active & (1 << slot))) {
				continue;
			}
			auto& address = addresses[slot];
			address.sin_family = AF_INET;
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socklen_t size = sizeof(address);
			auto* endpoint = reinterpret_cast<sockaddr*>(&address);
			expect("loopback", !bind(links[slot].Socket(), endpoint, size) && !getsockname(links[slot].Socket(), endpoint, &size));
			if (slot) {
				expect("admission", links[0].Bind(slot, address, slot, 42) && links[slot].Bind(0, addresses[0], slot, 42));
			}
		}
		// In the sparse group both guests can reach only P1.
		if (active == 13) {
			for (int guest: {2, 3}) {
				links[guest].SetSender([&](int socket, const sockaddr_in& endpoint, std::string_view wire) {
					return endpoint.sin_port != addresses[0].sin_port ||
					       sendto(socket, wire.data(), static_cast<int>(wire.size()), 0, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == static_cast<int>(wire.size());
				});
			}
		}
		for (int slot = 0; slot < 4; ++slot) {
			if (active & (1 << slot)) {
				matches[slot].emplace(std::move(links[slot]), active, slot, 42);
				matches[slot]->Loaded(cancel && slot == 2 ? 99 : 77);
			}
		}
		// P2's request races P1's release. In the late case P1 has
		// committed but P2 has not pumped the release yet.
		if (test == Launch::CancelEarly) {
			expect("early request", matches[1]->RequestLoadCancellation());
			matches[1]->Pump();
		}
		bool crossed = false;
		expect("group release or rejection", PumpUntil([&] {
			for (auto& match: matches) {
				if (match) {
					match->Pump();
					if (match->LaunchAgreementComplete()) {
						match->ConfirmTerrain();
					}
					if (test == Launch::CancelLate && !crossed && matches[0]->ReleasedForPlay()) {
						crossed = matches[1]->RequestLoadCancellation();
					}
				}
			}
			return !matches[0]->Error().empty() || std::all_of(matches.begin(), matches.end(), [](const auto& m) { return !m || m->ReleasedForPlay(); });
		}));
		if (test == Launch::CancelEarly) {
			expect("cancel before release", matches[0]->Error().find("could not load") != std::string::npos &&
			       !matches[0]->ReleasedForPlay() && !matches[0]->Take());
			continue;
		}
		if (test == Launch::CancelLate) {
			expect("cancel after release", crossed && matches[0]->ReleasedForPlay());
		}
		if (cancel) {
			expect("failed load", !matches[0]->Error().empty() && !matches[0]->ReleasedForPlay() && !matches[1]->ReleasedForPlay());
			continue;
		}
		int pairCount = 0;
		for (int a = 0; a < 4; ++a) {
			if (matches[a]) {
				expect("released", matches[a]->ReleasedForPlay() && matches[a]->Error().empty());
				for (int b = a + 1; b < 4; ++b) {
					if (matches[b] && matches[a]->RTTMS(b) && matches[b]->RTTMS(a)) {
						++pairCount;
					}
				}
			}
		}
		expect("all active pairs", (active == 15 && pairCount == 6) || (active == 13 && pairCount == 3 && !matches[0]->RTTMS(1)) || (active == 7 && pairCount == 3));
		if (active == 13) {
			expect("forwarded pair", !matches[2]->Links().DirectEndpoint(3) && !matches[3]->Links().DirectEndpoint(2));
		}
		for (int slot = 0; slot < 4; ++slot) {
			if (matches[slot]) {
				matches[slot]->Submit(1, {std::to_string(slot)}, 1, 23, false);
			}
		}
		std::array<std::optional<Frame>, 4> frames;
		expect("all origins", PumpUntil([&] {
			for (size_t slot = 0; slot < matches.size(); ++slot) {
				if (auto& match = matches[slot]) {
					match->Pump();
					if (!frames[slot]) {
						frames[slot] = match->Take();
					}
				}
			}
			return std::count_if(frames.begin(), frames.end(), [](const auto& frame) { return frame.has_value(); }) == std::popcount(active);
		}));
		for (const auto& frame: frames) {
			if (frame) {
				expect("origin inputs", frame->active == active && frame->inputs[2] == Lines{"2"} && frame->inputs[3] == (active == 7 ? Lines{} : Lines{"3"}));
			}
		}
		if (active == 15) {
			NetMesh paths(0, active, 42);
			paths.Pump(matches[0]->Links());
			for (int slot = 1; slot < 4; ++slot) {
				auto report = "paths " + std::string(9, '\0');
				for (int other = 0; other < 4; ++other) {
					report[7 + 2 * other] = slot != other;
				}
				report.back() = 1;
				expect("late report", paths.Report({slot, report, NetLinks::Clock::now() - 3s}) && !paths.Confirmed() && !paths.TakeStall());
				report.back() = 0;
				expect("new report", paths.Report({slot, report}));
			}
			expect("all fresh", paths.Confirmed());
		}
	}
	return allPassed;
}

static bool CheckRecovery() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: group recovery " << name << std::endl;
			allPassed = false;
		}
	};
	expect("correction packets", NetLockstep::CheckCorrectionPackets());
	NetRecovery recovery(2);
	recovery.Begin(401, 15, 12);
	recovery.Verdict(1, 2, true);
	recovery.Remove(2);
	recovery.Verdict(3, 1, true);
	expect("old verdict", !recovery.CanResume());
	recovery.Verdict(3, 2, true);
	expect("survivors", recovery.CanResume());
	recovery.Begin(500, 11, 2);
	recovery.Verdict(1, 2, true);
	expect("matching guests must verify too", !recovery.CanResume());
	recovery.Verdict(3, 2, false);
	expect("failed verification", !recovery.CanResume());
	recovery.Remove(3);
	expect("failed guest removed", recovery.CanResume());
	NetFrames frames(15, 401);
	expect("pending", frames.Submit(2, {401, {"departing"}}) && frames.Submit(1, {401, {"stale"}}));
	frames.Remove(2);
	frames.ResetPending();
	expect("delay gap", frames.Submit(0, {401, {}, 3}) && frames.Submit(3, {401, {}}) && !frames.Commit());
	expect("replayed input", frames.Submit(1, {401, {"replayed"}}));
	auto next = frames.Commit();
	expect("one removal", next && next->tick == 401 && next->active == 11 && next->removed == 4 &&
	                      next->inputs[1] == Lines{"replayed"} && next->inputs[2].empty() && !frames.Commit());
	// P3 has already received P1's release. P2 must reject the direct
	// packet without acknowledging it, then accept the retry exactly once.
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(34567);
	NetLinks guest(1), host(0), origin(2);
	const int peer = 2;
	expect("epoch links", guest.Bind(0, address, 11, 42) && host.Bind(1, address, 11, 42, 1) &&
	       guest.BindPair(peer, 33, 42, 0) && guest.AddPath(peer, Route::Direct, address) &&
	       origin.BindPair(1, 33, 42, 0) && origin.AddPath(1, Route::Direct, address));
	guest.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return origin.AcceptFrom(address, wire); });
	origin.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return guest.AcceptFrom(address, wire); });
	guest.Flush();
	origin.Flush();
	guest.ExpectRelease(1);
	origin.SetScope(42, 1);
	std::string futureEpochPacket;
	origin.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
		if (wire.starts_with("CCL2") && wire.size() > NetFragments::c_LinkHeaderBytes) {
			futureEpochPacket = wire;
		}
		return true;
	});
	expect("send early action", origin.Send(1, NetFrames::Encode(Contribution{401, {"jump"}})));
	origin.Flush();
	expect("before P1 release", !futureEpochPacket.empty() && !guest.Accept(peer, futureEpochPacket) && !guest.Take());
	host.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return guest.Accept(0, wire); });
	expect("send release", host.Send(1, "resume", NetLinks::Channel::Control));
	host.Flush();
	expect("after P1 release", guest.Take(NetLinks::Channel::Control).value_or(NetLinks::Packet{}).payload == "resume" &&
	       guest.Accept(peer, futureEpochPacket) && !guest.Accept(peer, futureEpochPacket));
	NetFrames resumed(7, 401);
	resumed.ResetPending(1);
	auto action = guest.Take();
	expect("one delivery", action && resumed.Accept(*action) && !guest.Take());
	expect("other origins", resumed.Submit(0, {401, {}, 3}) && resumed.Submit(1, {401, {}}));
	auto applied = resumed.Commit();
	expect("one simulated action", applied && applied->inputs[peer] == Lines{"jump"} && !resumed.Commit());
	return allPassed;
}

// A timed probe can be direct or wrapped in a relay or forwarding header.
static bool IsTimedProbe(std::string_view packet) {
	if (packet.size() < NetFragments::c_LinkHeaderBytes) {
		return false;
	}
	const auto header = packet.substr(packet.size() - NetFragments::c_LinkHeaderBytes);
	return header.starts_with("CCP1") && header[7] >= 2;
}

static bool CheckMeshRoutes() {
	using namespace std::chrono_literals;
	bool allPassed = true;
	auto expect = [&](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: mesh routes " << name << std::endl;
			allPassed = false;
		}
	};
	const NetRoutes::Time start{};
	NetRoutes routes;
	routes.Sample(Route::Relay, 100, false, start);
	routes.Sample(Route::Direct, 100, false, start);
	expect("direct wins ties", routes.Choose(start, false) == Route::Direct && routes.RTTMS() == 100);
	expect("no routine duplication", !routes.Backup(start, false) && routes.Backup(start, true) == Route::Relay);
	for (int i = 1; i <= 2; ++i) {
		const auto now = start + i * 1s;
		routes.Sample(Route::Relay, 70, false, now);
		expect("two samples retain direct", routes.Choose(now, false) == Route::Direct);
	}
	const auto switched = start + 2100ms;
	routes.Sample(Route::Relay, 70, false, switched);
	expect("third improvement", routes.Choose(switched, false) == Route::Relay && routes.RTTMS() == 70);
	expect("brief overlap", routes.Backup(switched + 100ms, false) == Route::Direct &&
	       !routes.Backup(switched + 141ms, false) && !routes.Backup(switched + 501ms, false));
	expect("failure bypasses hold", routes.Choose(switched + 200ms, true) == Route::Direct);
	expect("stale routes", !routes.Backup(start + 10s, true));
	routes.Choose(start + 10s, false);
	expect("stale RTT", routes.RTTMS() == 0);

	NetRoutes setup;
	setup.Sample(Route::Host, 8, false, start);
	expect("forward while punching", setup.Choose(start, false, true) == Route::Host);
	setup.Sample(Route::Direct, 8, false, start + 10ms);
	expect("direct catches setup tie", setup.Choose(start + 10ms, false, true) == Route::Direct);
	NetRoutes playing;
	playing.Sample(Route::Host, 8, false, start);
	playing.Choose(start, false);
	playing.Sample(Route::Direct, 8, false, start + 10ms);
	expect("tie holds during play", playing.Choose(start + 10ms, false) == Route::Host);

	NetRoutes held;
	held.Sample(Route::Relay, 200, false, start);
	expect("only proven path", held.Choose(start, false) == Route::Relay);
	for (int i = 1; i <= 3; ++i) {
		held.Sample(Route::Direct, 175, false, start + i * 100ms);
	}
	expect("15 percent", held.Choose(start + 2s, false) == Route::Relay);
	for (int i = 1; i <= 3; ++i) {
		held.Sample(Route::Host, 130, false, start + 2s + i * 100ms);
	}
	expect("better host", held.Choose(start + 2300ms, false) == Route::Host);
	for (int i = 1; i <= 3; ++i) {
		held.Sample(Route::Direct, 40, false, start + 2300ms + i * 100ms);
	}
	expect("healthy hold", held.Choose(start + 2800ms, false) == Route::Host);

	NetRoutes capped;
	capped.Sample(Route::Direct, 300, false, start);
	capped.Sample(Route::Host, 350, false, start);
	expect("slow switch", capped.Choose(start, false) == Route::Direct && capped.Choose(start + 1s, true) == Route::Host);
	expect("overlap capped", capped.Backup(start + 1499ms, false) == Route::Direct && !capped.Backup(start + 1501ms, false));

	NetRoutes stalled;
	stalled.direct[0].proven = true;
	const auto beforeLoad = stalled.ProbeDue(Route::Direct, start);
	expect("late startup echo rejected", beforeLoad && !stalled.Echo(Route::Direct, beforeLoad, start + 3s));
	const auto afterLoad = stalled.ProbeDue(Route::Direct, start + 3s);
	expect("fresh startup measurement", afterLoad && stalled.Echo(Route::Direct, afterLoad, start + 3120ms) &&
	       stalled.Choose(start + 3120ms, false, true) == Route::Direct && stalled.RTTMS() == 120);

	// A pending admission probe was sent without the simulated match transport.
	NetLinks admission(0, NetSocket::OpenUDP());
	sockaddr_in endpoint{};
	endpoint.sin_family = AF_INET;
	endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	endpoint.sin_port = htons(34567);
	expect("admission link", admission.Bind(1, endpoint, 11, 42));
	std::string echo;
	admission.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
		if (wire.starts_with("CCP1")) {
			echo = wire;
			std::swap(echo[4], echo[5]);
			echo[7] = 3;
		}
		return true;
	});
	admission.Flush();
	admission.SetSender([](int, const sockaddr_in&, std::string_view) { return true; });
	expect("reject echo from previous sender", !echo.empty() && !admission.Accept(1, echo));

	// Both public and LAN addresses answered their original challenges.
	// Only the selected address disappears, leaving the other directly reachable.
	NetRoutes dual;
	dual.direct[0] = {endpoint, true};
	auto lan = endpoint;
	lan.sin_port = htons(34568);
	dual.direct[1] = {lan, true};
	dual.Sample(Route::Direct, 50, false, start);
	dual.Choose(start, false);
	const auto missing = dual.ProbeDue(Route::Direct, start);
	const auto retry = dual.ProbeDue(Route::Direct, start + 500ms);
	expect("one miss retains direct endpoint", missing && retry && dual.Direct() && dual.Direct()->sin_port == endpoint.sin_port);
	const auto alternate = dual.ProbeDue(Route::Direct, start + 1s);
	expect("two misses switch direct endpoint", alternate && dual.Direct() && dual.Direct()->sin_port == lan.sin_port);
	expect("new direct measurement", !dual.Echo(Route::Direct, retry, start + 1010ms) &&
	       dual.Echo(Route::Direct, alternate, start + 1020ms) && dual.Choose(start + 1020ms, false) == Route::Direct &&
	       dual.RTTMS() == 20 && dual.Direct() && dual.Direct()->sin_port == lan.sin_port);

	NetRoutes congested;
	congested.direct[0].proven = true;
	const auto unsent = congested.ProbeDue(Route::Direct, start);
	congested.ProbeUnsent(Route::Direct);
	expect("unsent probe has no pending echo or loss timeout", unsent && !congested.Echo(Route::Direct, unsent, start + 10ms) &&
	       congested.ProbeDue(Route::Direct, start + 250ms));

	NetRoutes probes;
	probes.viaHost = true;
	probes.direct[0].proven = true;
	const auto direct = probes.ProbeDue(Route::Direct, start);
	const auto forwarded = probes.ProbeDue(Route::Host, start);
	expect("scoped echo", direct && forwarded && direct != forwarded && !probes.Echo(Route::Direct, forwarded, start + 10ms) &&
	       probes.Echo(Route::Direct, direct, start + 50ms) && !probes.Echo(Route::Direct, direct, start + 51ms) &&
	       probes.Echo(Route::Host, forwarded, start + 100ms));
	expect("measured probe", probes.Choose(start + 100ms, false) == Route::Direct && probes.RTTMS() == 50);
	const auto standby = probes.ProbeDue(Route::Host, start + 250ms);
	expect("standby cadence", standby && probes.Echo(Route::Host, standby, start + 350ms) &&
	       !probes.ProbeDue(Route::Host, start + 1249ms) && probes.ProbeDue(Route::Host, start + 1250ms));
	NetRoutes active = probes;
	expect("active probe", active.ProbeDue(Route::Direct, start + 250ms));
	active.Delivered(Route::Direct);
	expect("active retry probe", active.ProbeDue(Route::Direct, start + 750ms));
	active.Delivered(Route::Direct);
	expect("ACKs keep active route without inventing RTT", active.ProbeDue(Route::Direct, start + 1250ms) &&
	       active.Choose(start + 1250ms, false) == Route::Direct && active.RTTMS() == 50);
	expect("ACKs cannot refresh stale RTT", active.Choose(start + 4100ms, false) == Route::Host);
	expect("probe timeout", probes.ProbeDue(Route::Direct, start + 250ms) && probes.ProbeDue(Route::Direct, start + 750ms) &&
	       probes.ProbeDue(Route::Direct, start + 1250ms) && probes.Choose(start + 1250ms, false) == Route::Host);

	// A single path slows down while redundant copies keep advancing the
	// input ACK, but cannot supply a send time. All new echoes take 600 ms.
	NetRoutes slowing;
	slowing.direct[0].proven = true;
	slowing.Sample(Route::Direct, 50, false, start);
	slowing.Choose(start, false);
	std::array<uint64_t, 61> delayed{};
	bool keptEstimate = true;
	int slowEchoes = 0;
	for (size_t step = 0; step < delayed.size(); ++step) {
		const auto now = start + step * 100ms;
		slowing.Delivered(Route::Direct);
		if (step >= 6 && slowing.Echo(Route::Direct, delayed[step - 6], now)) {
			++slowEchoes;
		}
		delayed[step] = slowing.ProbeDue(Route::Direct, now);
		slowing.Choose(now, false);
		keptEstimate &= slowing.RTTMS() > 0;
	}
	expect("slow echoes measured despite advancing ACKs", slowEchoes >= 2 && keptEstimate && slowing.RTTMS() == 600);
	// A valid measurement cancels timeout backoff. The next probe should
	// expire after two measured round trips even if delivery continues.
	expect("probe after slowdown", slowing.ProbeDue(Route::Direct, start + 8s));
	slowing.Delivered(Route::Direct);
	expect("measurement resets probe backoff", !slowing.ProbeDue(Route::Direct, start + 9199ms) && slowing.ProbeDue(Route::Direct, start + 9200ms));

	// Flush more often than the initial timeout while every host echo takes
	// 600 ms. There are no input acknowledgements to bootstrap this route.
	NetRoutes slow;
	slow.viaHost = true;
	slow.Sample(Route::Direct, 50, false, start);
	expect("fast initial path", slow.Choose(start, false) == Route::Direct);
	std::array<uint64_t, 19> pending{};
	int measured = 0;
	for (size_t step = 0; step < pending.size(); ++step) {
		const auto now = start + step * 100ms;
		pending[step] = slow.ProbeDue(Route::Host, now);
		if (step >= 6 && pending[step - 6] && slow.Echo(Route::Host, pending[step - 6], now)) {
			++measured;
		}
	}
	expect("slow standby measured", measured >= 2 && slow.Backup(start + 1800ms, true) == Route::Host);
	expect("slow standby failover", slow.Choose(start + 1800ms, true) == Route::Host && slow.RTTMS() == 600);
	return allPassed;
}

static bool CheckOnlineMesh() {
	bool allPassed = true;
	auto expect = [&](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: online mesh " << name << std::endl;
			allPassed = false;
		}
	};
	NetMesh mesh(1, 7, 42);
	const std::string wire = "CCO3 pair\n000000000000002a\n7\n0000000000000063\n2\naaaaaaaaaaaaaaaa\nbbbbbbbbbbbbbbbb\n127.0.0.1:34561\n127.0.0.1:34562";
	auto offer = NetLobbyServer::Parse(wire);
	auto server = offer.Public;
	server.sin_port = htons(34560);
	NetLinks links(1);
	expect("bind host", links.Bind(0, offer.Public, 88));
	links.SetService(server, false);
	links.ExpectMatch(42);
	expect("early notice before load", links.AcceptFrom(server, wire));
	links.SetScope(42, 0);
	NetLobbyServer::Reply notice;
	expect("early delivery", !links.TakeOffer(6, notice) && links.TakeOffer(7, notice));
	expect("reject spoof", !links.AcceptFrom(offer.LAN, wire) && !links.TakeOffer(7, notice));
	expect("no P1 binding", !mesh.AcceptOffer(offer));
	expect("P1 binding", mesh.Offer(2, 99, {}, 7));
	auto previousMatch = offer;
	previousMatch.Match = 41;
	expect("old offer", !mesh.AcceptOffer(previousMatch));
	auto stale = offer;
	stale.Revision = 6;
	expect("old revision", !mesh.AcceptOffer(stale));
	stale = offer;
	stale.PairID = 98;
	expect("reused slot", !mesh.AcceptOffer(stale));
	stale = offer;
	stale.PeerSlot = 3;
	expect("vacant slot", !mesh.AcceptOffer(stale));
	expect("current offer and retry", mesh.AcceptOffer(offer) && mesh.AcceptOffer(offer));
	expect("bind pair", links.BindPair(2, 99, 42, 0));
	links.AddOffer(2, notice);
	std::vector<sockaddr_in> probes;
	links.SetSender([&](int, const sockaddr_in& endpoint, std::string_view packet) {
		if (packet.starts_with("CCP1") && packet[5] == 2 && packet[7] == 0) {
			probes.push_back(endpoint);
		}
		return true;
	});
	links.Flush();
	expect("public and LAN probes", probes.size() == 2 && probes[0].sin_port == offer.Public.sin_port && probes[1].sin_port == offer.LAN.sin_port);
	const std::string relayed = "CCO3 relayed\naaaaaaaaaaaaaaaa";
	expect("reject spoofed relay notice", !links.AcceptFrom(offer.Public, relayed));
	expect("bind scoped relay", links.AcceptFrom(server, relayed));
	expect("renew revision", mesh.Renew("renew 0000000000000008") && !mesh.AcceptOffer(offer));
	notice.Revision = 8;
	notice.Token.assign(16, 'c');
	expect("replace expired credentials", mesh.AcceptOffer(notice));
	links.AddOffer(2, notice);
	expect("retired relay", !links.AcceptFrom(server, relayed));
	links.RemovePairs();
	expect("reject after return", !links.AcceptFrom(server, wire));
	// An online P1 must not provide unverified LAN addresses by stripping
	// the service revision from a binding.
	links.SetScope(43, 0);
	NetLinks host;
	expect("rebind host", host.Bind(1, offer.LAN, 88, 43));
	NetMesh rematch(1, 7, 43);
	host.SetSender([&](int, const sockaddr_in&, std::string_view packet) {
		return links.AcceptFrom(offer.Public, packet);
	});
	expect("stripped binding", host.Send(1, "pair 200000000000000637f00000112340000000000000000", NetLinks::Channel::Control));
	host.Flush();
	expect("no online downgrade", !rematch.Load(links));
	offer.Revision = 8;
	mesh.Revoke(2);
	expect("revoked slot", !mesh.AcceptOffer(offer));

	NetMesh authority(0, 7, 44);
	NetLinks hostLinks;
	expect("admitted guests", hostLinks.Bind(1, offer.Public, 10, 44) && hostLinks.Bind(2, offer.LAN, 11, 44));
	Mask snapshot = 0;
	std::array<uint64_t, 3> pairIDs{};
	authority.SetRequest([&](Mask active, const std::array<uint64_t, 3>& ids, uint64_t) {
		snapshot = active;
		pairIDs = ids;
		return uint64_t{1};
	});
	expect("frozen guest pair", authority.Load(hostLinks) && snapshot == 7 && pairIDs[0] && !pairIDs[1] && !pairIDs[2]);
	authority.Revoke(1);
	authority.Revoke(2);
	authority.Pump(hostLinks);
	expect("simultaneous departure closes pairs", snapshot == 1 && !pairIDs[0]);
	return allPassed;
}

static bool CheckMeshLinks() {
	bool allPassed = true;
	auto expect = [&](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: mesh links " << name << std::endl;
			allPassed = false;
		}
	};
	using Channel = NetLinks::Channel;
	auto address = [](int port) {
		sockaddr_in result{};
		result.sin_family = AF_INET;
		result.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		result.sin_port = htons(port);
		return result;
	};
	const auto server = address(34560), a = address(34561), b = address(34562);
	// A scoped probe cannot be echoed before the first load reaches the
	// guest. Drop that direct release and look for the same sequence via relay.
	{
		NetLinks host;
		const std::string token(16, 'c'), key(16, 'd');
		const auto header = NetLobbyServer::RelayHeader(token, key);
		expect("dual host paths", host.Bind(1, b, 55) && host.AddPath(1, Route::Relay, server) && host.SetRelay(1, token, key));
		std::vector<std::string> loads;
		host.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			if (wire.ends_with("load")) {
				loads.emplace_back(wire);
			}
			return true;
		});
		host.SetScope(92, 0);
		expect("queue release", host.Send(1, "load", Channel::Control));
		host.Flush();
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
		host.Flush();
		expect("release via alternate", loads.size() == 2 && loads[1] == header + loads[0]);

		bool directOK = false, relayOK = false;
		host.SetSender([&](int, const sockaddr_in& endpoint, std::string_view wire) {
			if (wire.ends_with("load")) {
				loads.emplace_back(wire);
			}
			return endpoint.sin_port == server.sin_port ? relayOK : directOK;
		});
		loads.clear();
		host.SetScope(93, 0);
		expect("queue local failure", host.Send(1, "load", Channel::Control));
		host.Flush();
		relayOK = true;
		host.Flush();
		expect("local failure preserves unsent sequence", loads.size() == 4 && loads[0] == loads[2] &&
		       loads[1] == header + loads[0] && loads[3] == loads[1]);
		loads.clear();
		directOK = true;
		relayOK = false;
		host.SetScope(94, 0);
		expect("queue failed relay retry", host.Send(1, "load", Channel::Control));
		host.Flush();
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
		host.Flush();
		expect("failed relay retry returns to direct", loads.size() == 3 && loads[1] == header + loads[0] && loads[2] == loads[0]);
	}
	// Prove two paths, drop the direct send and acknowledge the retry over
	// the service. Neither the retry nor its ACK can be an RTT observation.
	{
		NetLinks sender, receiver(1);
		const std::string token(16, '5'), key(16, 'a');
		const auto header = NetLobbyServer::RelayHeader(token, key);
		expect("alternate binding", sender.Bind(1, b, 55) && receiver.Bind(0, a, 55) &&
		       sender.AddPath(1, Route::Relay, server) && receiver.AddPath(0, Route::Relay, server) &&
		       sender.SetRelay(1, token, key) && receiver.SetRelay(0, token, key));
		std::vector<std::string> packets, echoes;
		bool probing = true;
		sender.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			if (probing || !IsTimedProbe(wire)) {
				packets.emplace_back(wire);
			}
			return true;
		});
		receiver.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
			if (probing || !IsTimedProbe(wire)) {
				echoes.emplace_back(wire);
			}
			return true;
		});
		sender.Flush();
		expect("direct and relay probes", packets.size() == 2 && receiver.AcceptFrom(a, packets[0]) &&
		       receiver.AcceptFrom(server, packets[1]) && echoes.size() == 2 && echoes[1].starts_with(header) &&
		       !sender.AcceptFrom(b, echoes[1].substr(header.size())) && sender.AcceptFrom(b, echoes[0]) &&
		       sender.AcceptFrom(server, echoes[1]));
		probing = false;
		packets.clear();
		echoes.clear();
		sender.ResetTraffic();
		expect("queue direct", sender.Send(1, "retry"));
		sender.Flush();
		const double rtt = sender.RTTMS(1);
		expect("single healthy path", rtt > 0 && packets.size() == 1 && packets.front().starts_with("CCL2") &&
		       sender.SentVia(1, Route::Direct).datagrams == 1 && sender.SentVia(1, Route::Relay).datagrams == 0);
		std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(std::max(25.0, 2 * rtt)));
		sender.Flush();
		expect("retry same sequence", packets.size() == 2 && packets.back() == header + packets.front() &&
		       receiver.AcceptFrom(server, packets.back()) && receiver.Take().value_or(NetLinks::Packet{}).payload == "retry");
		receiver.Flush();
		expect("alternate ACK", !echoes.empty() && echoes.back().starts_with(header + "CCL2") &&
		       sender.AcceptFrom(server, echoes.back()) && sender.RTTMS(1) == rtt);
	}
	NetLinks host, p2(1), p3(2);
	expect("host sessions", host.Bind(1, server, 11, 41) && host.Bind(2, server, 22, 41) &&
	       p2.Bind(0, server, 11, 41) && p3.Bind(0, server, 22, 41));
	const std::string first(16, '1'), second(16, '2'), key(16, 'a');
	expect("relayed host links", host.SetRelay(1, first, key) && p2.SetRelay(0, first, key) &&
	       host.SetRelay(2, second, key) && p3.SetRelay(0, second, key));
	expect("self and unknown", !p2.BindPair(1, 33, 41, 0) && !p2.BindPair(0, 33, 41, 0) &&
	       !p2.AddPath(2, Route::Direct, b) && !p2.Send(2, "unknown") && !p2.BindPair(2, 11, 41, 0));
	expect("pair", p2.BindPair(2, 33, 41, 0) && p3.BindPair(1, 33, 41, 0));
	expect("only bound host", p2.AddPath(2, Route::Host, server) && !p2.AddPath(2, Route::Host, b));
	expect("only input", !p2.Send(2, "load", Channel::Control) && !p2.Send(2, "fix", Channel::Recovery));
	size_t largest = 0;
	std::vector<std::string> outgoing, forwarded, replies, probes;
	auto capture = [&](std::vector<std::string>& packets) {
		return [&](int, const sockaddr_in&, std::string_view packet) {
			largest = std::max(largest, packet.size());
			(IsTimedProbe(packet) ? probes : packets).emplace_back(packet);
			return true;
		};
	};
	p2.SetSender(capture(outgoing));
	host.SetSender(capture(forwarded));
	p3.SetSender(capture(replies));
	expect("queue", p2.Send(2, std::string(7000, 'x')));
	p2.Flush();
	expect("forwarded pieces", outgoing.size() == 7);
	if (!allPassed) {
		return false;
	}
	const size_t inner = 44 + 12; // Service envelope, then forwarding magic and host session.
	if (outgoing.front().size() != 1200) {
		expect("full wrapped piece", false);
		return false;
	}
	const auto original = outgoing.front();
	const auto pairProbe = std::find_if(probes.begin(), probes.end(), [&](const auto& packet) { return packet.size() == inner + 37; });
	if (pairProbe == probes.end()) {
		expect("pair probe", false);
		return false;
	}
	const auto requestViaHost = *pairProbe;
	expect("source", !host.AcceptFrom(a, original));
	for (auto offset: {44, 55, 60, 61, 62, 73, 81}) {
		auto forged = original;
		forged[offset] ^= 1;
		expect("invalid forwarding", !host.AcceptFrom(server, forged));
	}
	auto nested = original;
	nested.replace(inner, 4, "CCF1");
	expect("no nested forwarding", !host.AcceptFrom(server, nested) && forwarded.empty());
	for (const auto& packet: outgoing) {
		expect("forward", host.AcceptFrom(server, packet));
	}
	expect("one hop", forwarded.size() == 7 && !host.Take());
	if (!allPassed) {
		return false;
	}
	const auto direct = original.substr(inner);
	expect("candidate", p2.AddPath(2, Route::Direct, b) && p3.AddPath(1, Route::Direct, a));
	expect("unproven", !p3.AcceptFrom(a, direct));
	outgoing.clear();
	p2.Flush();
	p3.Flush();
	auto challenge = [](const std::string& packet) { return packet.starts_with("CCP1") && packet.size() == 37 && !packet[7]; };
	const auto p2Challenge = std::find_if(outgoing.begin(), outgoing.end(), challenge);
	const auto p3Challenge = std::find_if(replies.begin(), replies.end(), challenge);
	expect("challenges", p2Challenge != outgoing.end() && p3Challenge != replies.end());
	if (!allPassed) {
		return false;
	}
	const auto request = *p2Challenge;
	expect("answer", p2.AcceptFrom(b, *p3Challenge) && p3.AcceptFrom(a, request));
	auto badNonce = outgoing.back();
	badNonce.back() ^= 1;
	expect("wrong nonce", !p3.AcceptFrom(a, badNonce) && !p3.AcceptFrom(a, direct));
	expect("prove", p3.AcceptFrom(a, outgoing.back()) && p2.AcceptFrom(b, replies.back()));
	expect("wrong source", !p3.AcceptFrom(server, direct) && !p3.AcceptFrom(b, direct));
	for (auto offset: {4, 5, 6, 9, 17, 25}) {
		auto invalid = direct;
		invalid[offset] ^= 1;
		expect("invalid pair header", !p3.AcceptFrom(a, invalid));
	}
	auto recovery = direct;
	recovery[6] = 2;
	expect("no pair recovery", !p3.AcceptFrom(a, recovery));
	for (size_t i = 0; i < forwarded.size(); ++i) {
		expect("incomplete", !p3.Take());
		expect("mixed route", i % 2 ? p3.AcceptFrom(a, forwarded[i].substr(inner)) : p3.AcceptFrom(server, forwarded[i]));
	}
	expect("replay", !p3.AcceptFrom(a, forwarded.back().substr(inner)));
	expect("once", p3.Take().has_value() && !p3.Take());
	expect("wire", largest <= 1200);
	replies.clear();
	p3.Flush();
	expect("end to end ack", replies.size() == 1 && p2.AcceptFrom(b, replies.front()));
	const std::string token(16, '3');
	expect("pair relay", p2.AddPath(2, Route::Relay, server) && p3.AddPath(1, Route::Relay, server) &&
	       p2.SetRelay(2, token, key) && p3.SetRelay(1, token, key));
	for (size_t i = 0; i < NetLinks::c_Window; ++i) {
		expect("one window", p2.Send(2, "next"));
	}
	outgoing.clear();
	p2.Flush();
	expect("direct input", !outgoing.empty() && outgoing.front().starts_with("CCL2") && p3.AcceptFrom(a, outgoing.front()) &&
	       p3.Take().value_or(NetLinks::Packet{}).payload == "next");
	// The relay and direct paths share their window even on the service
	// endpoint already in use for P1. The ACK goes back over the relay.
	const auto prefix = NetLobbyServer::RelayHeader(token, key);
	expect("parallel relay", outgoing.size() > 1 && p3.AcceptFrom(server, prefix + outgoing[1]) &&
	       !p3.AcceptFrom(a, outgoing[1]) && p3.Take().value_or(NetLinks::Packet{}).payload == "next" && !p3.Take());
	replies.clear();
	p3.Flush();
	expect("direct retry ack", replies.size() == 1 && p2.AcceptFrom(b, replies.front()));
	expect("relay duplicate", outgoing.size() > 1 && !p3.AcceptFrom(server, prefix + outgoing[1]));
	replies.clear();
	p3.Flush();
	expect("relay ack", replies.size() == 1 && replies.front().starts_with(prefix) && p2.AcceptFrom(server, replies.front()));
	const auto beforeProbe = p2.LastHeard(2);
	probes.clear();
	expect("forward probe", host.AcceptFrom(server, requestViaHost) && probes.size() == 1 &&
	       p3.AcceptFrom(server, probes[0]) && probes.size() == 2 && host.AcceptFrom(server, probes[1]) &&
	       probes.size() == 3 && p2.AcceptFrom(server, probes[2]) && !p2.AcceptFrom(server, probes[2]) &&
	       p2.LastHeard(2) == beforeProbe);
	expect("host traffic", p2.SentVia(2, Route::Host).datagrams >= 8 && p2.SentVia(2, Route::Host).bytes >= 7000);
	// A pending challenge must expire when P1 switches the epoch. Even a
	// response retagged with the new epoch must prove a fresh challenge.
	const auto other = address(34563);
	expect("second candidate", p3.AddPath(1, Route::Direct, other));
	replies.clear();
	p3.Flush();
	const auto pending = std::find_if(replies.begin(), replies.end(), challenge);
	if (pending == replies.end()) {
		expect("candidate challenge", false);
		return false;
	}
	auto staleEcho = *pending;
	std::swap(staleEcho[4], staleEcho[5]);
	staleEcho[7] = 1;
	staleEcho[28] = 1;
	p3.SetScope(41, 1);
	expect("fresh challenge on epoch change", !p3.AcceptFrom(other, staleEcho));
	host.RemovePairs();
	expect("cancel forwarding only", !host.AcceptFrom(server, original) && host.Send(1, "cancel", Channel::Control));
	host.SetScope(41, 0);
	host.Unbind(2);
	expect("departed target", !host.AcceptFrom(server, original));
	p3.RemovePairs();
	p3.SetScope(41, NetLinks::c_ReturnEpoch);
	expect("returned", !p3.AcceptFrom(a, direct) && !p3.AcceptFrom(server, forwarded.front()) && !p3.Send(1, "late") &&
	       !p3.BindPair(1, 33, 41, 0) && p3.Send(0, "back", Channel::Control));
	return allPassed;
}

static bool CheckLinks() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: network links " << name << std::endl;
			allPassed = false;
		}
	};
	using Channel = NetLinks::Channel;
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(34567);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sockaddr_in other = a;
	other.sin_port = htons(34568);
	NetLinks links;
	expect("bind", links.Bind(1, a, 11, 42, 3) && links.Bind(2, other, 22, 42, 3));
	expect("identity", !links.Bind(0, a, 11) && !links.Bind(3, a, 22) && !links.Bind(4, a, 33) && !links.Bind(3, a, 0));

	// An independent wire fixture. Sequence zero with no pieces is an acknowledgement.
	auto wire = [](int sender, uint64_t session, uint32_t seq, int index, int count, std::string_view bytes, Channel channel = Channel::Input, uint32_t ack = 0, int target = 0, uint64_t match = 42, uint32_t epoch = 3) {
		std::string packet = "CCL2";
		auto put = [&](uint64_t number, int width) {
			while (width > 0) {
				packet += static_cast<char>(number >> (8 * --width));
			}
		};
		put(sender, 1);
		put(target, 1);
		put(static_cast<uint8_t>(channel), 1);
		put(index, 1);
		put(count, 1);
		put(session, 8);
		put(match, 8);
		put(epoch, 4);
		put(seq, 4);
		put(ack, 4);
		packet += bytes;
		return packet;
	};
	// Guest-to-guest NetLinks normally filters recovery even earlier. Use
	// a host endpoint to admit an otherwise well-formed P2 packet, then
	// exercise the guest-side sender check inside NetRecovery itself.
	{
		NetLinks endpoint;
		NetRecovery receiver(3);
		receiver.Begin(0, 7, 0);
		const auto request = TerrainSync::LaunchScope(42, 3, 2) + "D" + TerrainSync::LaunchDigest({}, 77);
		uint32_t header[] = {1, static_cast<uint32_t>(request.size())};
		const std::string payload(reinterpret_cast<const char*>(header), sizeof(header));
		expect("non-host launch packet admitted", endpoint.Bind(1, a, 11, 42, 3) &&
		       endpoint.Accept(1, wire(1, 11, 1, 0, 1, payload + request, Channel::Recovery)));
		expect("reject non-host terrain sender", receiver.Pump(endpoint, false) == 1 &&
		       receiver.Take(0).empty() && receiver.Take(1).empty());
	}
	// A fast ACK from P2 must not let it consume every refill of the
	// shared upload budget while P3 and P4 have full recovery windows.
	{
		using namespace std::chrono_literals;
		NetLinks host;
		NetRecovery snapshots(3);
		snapshots.Begin(401, 15, 14);
		expect("three snapshots", snapshots.Request(14, std::make_shared<const std::string>(8 * 1024 * 1024, 's')));
		std::array<uint32_t, 4> delivered{};
		for (int slot = 1; slot < 4; ++slot) {
			expect("snapshot link", host.Bind(slot, a, slot * 11, 42, 3));
		}
		// P4's relay header makes its pieces slightly larger than P2's and P3's.
		const std::string token(16, 'c'), key(16, 'd');
		const auto relay = NetLobbyServer::RelayHeader(token, key);
		expect("relayed snapshot", host.SetRelay(3, token, key));
		host.SetSender([&](int, const sockaddr_in&, std::string_view packet) {
			if (packet.starts_with(relay)) {
				packet.remove_prefix(relay.size());
			}
			if (packet.size() > NetFragments::c_LinkHeaderBytes && packet[6] == static_cast<char>(Channel::Recovery)) {
				++delivered.at(static_cast<uint8_t>(packet[5]));
			}
			return true;
		});
		auto transfer = [&]() {
			const auto before = delivered;
			expect("snapshot pump", !snapshots.Pump(host, true));
			host.Flush();
			for (int slot = 1; slot < 4; ++slot) {
				if (delivered[slot] != before[slot]) {
					const auto ack = wire(slot, slot * 11, 0, 0, 0, "", Channel::Recovery, delivered[slot]);
					expect("snapshot ACK", host.Accept(slot, slot == 3 ? relay + ack : ack));
				}
			}
		};
		const auto start = NetLinks::Clock::now();
		transfer(); // Drain the initial burst before testing sustained progress.
		for (int round = 0; round < 3; ++round) {
			const auto before = delivered;
			// Allow for two full peer bursts if a delayed flush has ample credit.
			const auto target = host.BytesSent() + 48 * 1024;
			while (host.BytesSent() < target && NetLinks::Clock::now() - start < 3s) {
				std::this_thread::sleep_for(1ms);
				transfer();
			}
			expect("all snapshots keep advancing", host.BytesSent() >= target &&
			       delivered[1] > before[1] && delivered[2] > before[2] && delivered[3] > before[3]);
		}
		const double seconds = std::chrono::duration<double>(NetLinks::Clock::now() - start).count();
		expect("shared snapshot upload cap", host.BytesSent() <= (48 + 256 * seconds) * 1024);
	}
	// Bulk retries compete with the other guests for one uplink. An advancing
	// ack must not trigger an immediate burst of retries for every old piece.
	{
		NetLinks paced;
		expect("recovery fixture", paced.Bind(1, a, 11, 42, 3));
		std::array<int, 3> sent{};
		paced.SetSender([&](int, const sockaddr_in&, std::string_view packet) {
			if (packet.size() > NetFragments::c_LinkHeaderBytes) {
				++sent.at(static_cast<uint8_t>(packet[6]));
			}
			return true;
		});
		expect("queue recovery", paced.Send(1, "frame") && paced.Send(1, "pause", Channel::Control) &&
		       paced.Send(1, "first", Channel::Recovery) && paced.Send(1, "second", Channel::Recovery));
		paced.Flush();
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
		paced.Flush();
		expect("recovery retry pacing", sent == std::array<int, 3>{2, 2, 2});
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		paced.Flush();
		expect("retry lost recovery", sent[2] == 3 && paced.Accept(1, wire(1, 11, 0, 0, 0, "", Channel::Recovery, 1)));
		paced.Flush();
		expect("no recovery retry burst after ack", sent[2] == 3);
		expect("retry acknowledged", paced.Accept(1, wire(1, 11, 0, 0, 0, "", Channel::Input, 1)));
		paced.Flush();
		expect("ambiguous retry excluded", paced.RTTMS(1) == 0);
	}
	// Confirmations remain in the lobby until a release from the same
	// endpoint, guest session and expected match is accepted.
	NetLinks launch(3);
	expect("launch binding", launch.Bind(0, a, 17));
	const auto load = wire(0, 17, 1, 0, 1, "load", Channel::Control, 0, 3, 91, 0);
	expect("no unsolicited match", !launch.AcceptFrom(a, load));
	launch.ExpectMatch(91);
	expect("stale launch", !launch.AcceptFrom(other, load) && !launch.AcceptFrom(a, wire(0, 17, 1, 0, 1, "load", Channel::Control, 0, 3, 90, 0)));
	expect("launch scope", launch.AcceptFrom(a, load) && launch.Take(Channel::Control).value_or(NetLinks::Packet{}).payload == "load" &&
	       !launch.AcceptFrom(a, load) && !launch.AcceptFrom(a, wire(0, 17, 2, 0, 1, "bye", Channel::Control, 0, 3, 0, 0)));
	// P1 keeps sending valid heartbeats but no decision. Neither a fresh
	// heartbeat nor repeated Leave confirmations may prolong a guest's wait.
	{
		using namespace std::chrono_literals;
		NetMatch waiting(std::move(launch), 9, 3, 91);
		waiting.Loaded(42);
		const auto start = NetLinks::Clock::now();
		const auto heartbeat = wire(0, 17, 0, 0, 0, "", Channel::Control, 0, 3, 91, 0);
		expect("heartbeat before Leave", waiting.Links().AcceptFrom(a, heartbeat));
		const auto initial = waiting.WaitStatus(start, start + 11s, 120s);
		expect("allow ordinary loading", !initial.stalled && !initial.silent);
		expect("request Leave during load", waiting.RequestLoadCancellation());
		waiting.Pump();
		expect("heartbeat after Leave", waiting.Links().AcceptFrom(a, heartbeat) && waiting.RequestLoadCancellation());
		const auto grace = waiting.WaitStatus(start, start + 1s, 120s);
		const auto expired = waiting.WaitStatus(start, NetLinks::Clock::now() + 11s, 120s);
		expect("bounded Leave despite heartbeats", !grace.stalled && !expired.silent && expired.stalled &&
		       waiting.Error().empty() && !waiting.Take() && waiting.Next() == 1);
	}

	// One identified link answers the wrong request. The other reply must
	// survive, and only the failing link should owe another answer.
	NetLinks responders;
	expect("recovery guests", responders.Bind(1, a, 11, 42, 3) && responders.Bind(2, other, 22, 42, 3));
	auto reply = [&](int slot, uint32_t sequence, uint32_t id) {
		uint32_t header[] = {id, 1};
		std::string payload(reinterpret_cast<const char*>(header), sizeof(header));
		return responders.Accept(slot, wire(slot, slot * 11, sequence, 0, 1, payload + "Y", Channel::Recovery));
	};
	NetRecovery repair(3);
	repair.Begin(401, 7, 6);
	const auto request = std::make_shared<const std::string>("snapshot");
	expect("request both", repair.Request(6, request) && reply(1, 1, 2) && reply(2, 1, 1));
	expect("wrong reply number", repair.Pump(responders, true) == 1 && repair.RejectReply(1));
	expect("healthy reply retained", !repair.Pump(responders, true) && repair.Take(1) == "N" && repair.Take(2) == "Y");
	expect("retry only P2", repair.Request(2, request) && reply(1, 2, 2) && !repair.Pump(responders, true) && repair.Take(1) == "Y");
	expect("unsolicited reply", reply(2, 2, 1) && repair.Pump(responders, true) == 2 && !repair.RejectReply(2));
	// P2 replied first but then departed before P3 replied. Its answer
	// cannot influence the surviving group's correction request.
	NetRecovery::Replies answers;
	int round = 0;
	expect("request before departure", repair.Request(6, request));
	expect("discard departed reply", repair.Collect(6, answers, [&]() {
		if (++round == 1) {
			return reply(1, 3, 3) && !repair.Pump(responders, true);
		}
		repair.Remove(1);
		return round == 2 && reply(2, 3, 2) && !repair.Pump(responders, true);
	}) && answers[1].empty() && answers[2] == "Y");
	const std::string first(1107, 'a');
	const std::string original = first + "end";
	const auto a0 = wire(1, 11, 1, 0, 2, first);
	const auto a1 = wire(1, 11, 1, 1, 2, "end");
	const auto b = wire(2, 22, 1, 0, 1, "b");
	const auto stale = wire(1, 10, 2, 0, 1, "late");
	expect("half", links.Accept(1, a0) && !links.Take());
	expect("other", links.Accept(2, b) && links.Take().value_or(NetLinks::Packet{}).slot == 2);
	expect("complete", links.Accept(1, a1) && links.Take().value_or(NetLinks::Packet{}).payload == original);
	expect("old session", !links.Accept(1, stale));
	expect("duplicate", !links.Accept(1, a1) && !links.Accept(2, b) && !links.Take());
	expect("later sequence", links.Accept(1, wire(1, 11, 3, 0, 1, "third")) && !links.Take());
	const auto tail = wire(1, 11, 2, 1, 2, "tail");
	expect("reverse order", links.Accept(1, tail) && !links.Accept(1, tail) && !links.Take());
	expect("bad count", !links.Accept(1, wire(1, 11, 2, 0, 3, first)) && !links.Accept(1, wire(1, 11, 2, 0, 17, first)));
	expect("independent control", links.Accept(1, wire(1, 11, 1, 0, 1, "ctrl", Channel::Control)) && links.Take(Channel::Control).value_or(NetLinks::Packet{}).payload == "ctrl");
	expect("independent recovery", links.Accept(1, wire(1, 11, 1, 0, 1, "fix", Channel::Recovery)) && links.Take().value_or(NetLinks::Packet{}).payload == "fix");
	expect("oversize", !links.Accept(1, a0 + std::string(45, 'x')) && !links.Accept(1, wire(1, 11, 2, 0, 2, first + "x")));
	expect("window", !links.Accept(1, wire(1, 11, UINT32_MAX, 0, 1, "overflow")));
	const auto head = wire(1, 11, 2, 0, 2, first);
	for (int offset: {0, 4, 5, 6, 7, 8, 9, 17, 25, 33}) {
		auto invalid = head;
		invalid[offset] = static_cast<char>(255);
		expect("invalid header", !links.Accept(1, invalid));
	}
	expect("gap closed", links.Accept(1, head));
	auto gap = links.Take();
	auto later = links.Take();
	expect("ordered", gap && later && gap->payload == first + "tail" && later->payload == "third" && !links.Take());
	for (size_t i = 1; i <= NetLinks::c_Window; ++i) {
		expect("fill receive window", links.Accept(1, wire(1, 11, 3 + i, 0, 1, "full")));
	}
	const auto overflow = wire(1, 11, 4 + NetLinks::c_Window, 0, 1, "overflow");
	expect("bounded receive window", !links.Accept(1, overflow) && links.Take() && links.Accept(1, overflow));
	for (size_t i = 0; i < NetLinks::c_Window; ++i) {
		expect("drain window", links.Take().has_value());
	}
	expect("replacement", links.Accept(2, wire(2, 22, 2, 0, 1, "old")) && links.Bind(2, other, 23, 42, 3) && !links.Take() && !links.Accept(2, b));
	links.SetScope(42, 4);
	expect("old epoch", !links.Accept(1, a0) && !links.Take());
	NetLinks survivor(1);
	expect("recovery bind", survivor.Bind(0, a, 11, 42, 3));
	auto release = wire(0, 11, 1, 0, 1, "resume", Channel::Control);
	release[5] = 1;
	auto old = release;
	release[28] = 4;
	expect("unverified release", !survivor.Accept(0, release));
	survivor.ExpectRelease(4);
	expect("only a release changes scope", !survivor.Accept(0, release + "!"));
	expect("verified release", survivor.Accept(0, release) && survivor.Take(Channel::Control).has_value());
	expect("stale release", !survivor.Accept(0, old) && !survivor.Take());
	const auto returning = wire(0, 11, 1, 0, 1, "return", Channel::Control, 0, 1, 42, NetLinks::c_ReturnEpoch);
	expect("unsolicited return", !survivor.Accept(0, returning));
	survivor.ExpectReturn();
	expect("only scoped return", !survivor.Accept(0, wire(0, 11, 1, 0, 1, "resume", Channel::Control, 0, 1, 42, NetLinks::c_ReturnEpoch)) &&
	       !survivor.Accept(0, wire(0, 11, 1, 0, 1, "return", Channel::Control, 0, 1, 41, NetLinks::c_ReturnEpoch)) &&
	       !survivor.Accept(0, wire(0, 11, 2, 0, 1, "snapshot", Channel::Control, 0, 1, 42, NetLinks::c_ReturnEpoch)) && survivor.AwaitingRelease());
	expect("valid return", survivor.Accept(0, returning) && !survivor.AwaitingRelease() && !survivor.Accept(0, release));
	expect("maximum message", links.Send(1, std::string(16 * 1107, 'a')) && !links.Send(1, std::string(16 * 1107 + 1, 'a')));
	for (size_t i = 1; i < NetLinks::c_Window; ++i) {
		expect("fill window", links.Send(1, "input"));
	}
	expect("backpressure", !links.Send(1, "overflow") && links.Send(2, "other") && links.Send(1, "control", Channel::Control));
	links.Unbind(1);
	expect("removed", !links.Send(1, "gone") && !links.Accept(1, a0));

	// Use a real host socket and two loopback guests. Hold back the first message and lose
	// the first acknowledgement to check that neither gap retires an outstanding sequence.
	auto openLocal = [](sockaddr_in& address) {
		address = {};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int fd = NetSocket::OpenUDP();
		socklen_t size = sizeof(address);
		if (fd >= 0 && (bind(fd, reinterpret_cast<sockaddr*>(&address), size) || getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size))) {
			NetSocket::Close(fd);
		}
		return fd;
	};
	sockaddr_in hostAddress{};
	const int hostFD = openLocal(hostAddress);
	const int aFD = openLocal(a);
	const int bFD = openLocal(other);
	NetLinks host(0, hostFD), guest(1, aFD), second(2, bFD);
	expect("loopback sockets", hostFD >= 0 && aFD >= 0 && bFD >= 0);
	if (!allPassed) {
		return false;
	}
	expect("loopback bind", host.Bind(1, a, 11, 42, 3) && host.Bind(2, other, 22, 42, 3) && guest.Bind(0, hostAddress, 11, 42, 3) && second.Bind(0, hostAddress, 22, 42, 3));
	auto read = [](int fd) {
		char buffer[1201];
		while (NetSocket::WaitToReceive(fd, 200)) {
			const int size = NetSocket::ReceiveNow(fd, buffer, sizeof(buffer));
			if (size > 0 && !IsTimedProbe({buffer, static_cast<size_t>(size)})) {
				return std::string(buffer, size);
			}
		}
		return std::string();
	};
	const auto before = host.LastHeard(1);
	sendto(bFD, a0.data(), static_cast<int>(a0.size()), 0, reinterpret_cast<sockaddr*>(&hostAddress), sizeof(hostAddress));
	host.Pump();
	expect("wrong endpoint", host.LastHeard(1) == before && !host.Take());
	expect("queue peers", host.Send(1, original) && host.Send(1, "second") && host.Send(2, "other"));
	host.Pump();
	const auto lost = read(aFD);
	expect("wire size", lost.size() + 44 + 12 == 1200);
	expect("gap", guest.Accept(0, read(aFD)) && guest.Accept(0, read(aFD)) && !guest.Take());
	second.Pump();
	auto otherPacket = second.Take();
	expect("same pump", otherPacket && otherPacket->slot == 0 && otherPacket->payload == "other");
	expect("no premature ack", !host.Accept(1, wire(1, 11, 0, 0, 0, "", Channel::Input, 3)));
	std::this_thread::sleep_for(std::chrono::milliseconds(25));
	host.Pump();
	expect("retry gap", read(aFD) == lost && guest.Accept(0, lost) && !guest.Accept(0, read(aFD)));
	NetLinks moved(std::move(guest));
	auto one = moved.Take();
	auto two = moved.Take();
	expect("handoff", one && two && one->payload == original && two->payload == "second" && !moved.Take());
	moved.Pump();
	const auto ack = wire(1, 11, 0, 0, 0, "", Channel::Input, 2);
	expect("contiguous ack", read(hostFD) == ack);
	std::this_thread::sleep_for(std::chrono::milliseconds(25));
	host.Pump();
	// The retry must arrive before the receiver can acknowledge it again.
	expect("lost ack", PumpUntil([&] {
		moved.Pump();
		return NetSocket::WaitToReceive(hostFD, 0) && read(hostFD) == ack;
	}) && !moved.Take() && host.Accept(1, ack));
	for (size_t i = 0; i < NetLinks::c_Window; ++i) {
		expect("ack frees window", host.Send(1, "new"));
	}

	// Drop two fresh packets. Only a complete, validated redundant packet
	// can fill both gaps. Replays must not advance or reorder the stream.
	host.SetScope(42, 5);
	moved.SetScope(42, 5);
	expect("queue redundant", host.Send(1, "one") && host.Send(1, "two") && host.Send(1, "three"));
	host.Pump();
	const auto dropped = read(aFD);
	const auto delayed = read(aFD);
	const auto latest = read(aFD);
	expect("no partial redundancy", !latest.empty() && !moved.Accept(0, latest.substr(0, latest.size() - 1)) && !moved.Take());
	expect("recover two", moved.Accept(0, latest) && moved.Take().value_or(NetLinks::Packet{}).payload == "one" &&
	       moved.Take().value_or(NetLinks::Packet{}).payload == "two" && moved.Take().value_or(NetLinks::Packet{}).payload == "three");
	expect("no replay", !moved.Accept(0, delayed) && !moved.Accept(0, dropped) && !moved.Take());
	moved.Pump();
	expect("measured acknowledgement", PumpUntil([&] {
		host.Pump();
		return host.RTTMS(1) > 0.0;
	}));

	// Drop the first two copies of #1. Packet #4 buffers #2 and #3,
	// then reordered #3 must contribute the only surviving copy of #1.
	auto sendBurst = [&](int epoch) {
		host.SetScope(42, epoch);
		moved.SetScope(42, epoch);
		expect("queue burst", host.Send(1, "one") && host.Send(1, "two") && host.Send(1, "three") && host.Send(1, "four"));
		host.Pump();
		read(aFD);
		read(aFD);
		return std::array{read(aFD), read(aFD)};
	};
	auto [third, fourth] = sendBurst(6);
	expect("buffer history beyond gap", moved.Accept(0, fourth) && !moved.Accept(0, fourth) && !moved.Take());
	auto conflict = third;
	if (auto pos = conflict.find("three"); pos != std::string::npos) {
		conflict[pos] = 'T';
	}
	expect("conflicting history rejected atomically", !moved.Accept(0, conflict) && !moved.Take());
	expect("late history closes gap once", moved.Accept(0, third) && moved.Take().value_or(NetLinks::Packet{}).payload == "one" &&
	       moved.Take().value_or(NetLinks::Packet{}).payload == "two" && moved.Take().value_or(NetLinks::Packet{}).payload == "three" &&
	       moved.Take().value_or(NetLinks::Packet{}).payload == "four" && !moved.Accept(0, third) && !moved.Take());

	// Drop the entire burst. One bounded retry can repair adjacent losses.
	sendBurst(7);
	std::this_thread::sleep_for(std::chrono::milliseconds(25));
	host.Pump();
	expect("retry adjacent gaps", moved.Accept(0, read(aFD)) && moved.Take().value_or(NetLinks::Packet{}).payload == "one" &&
	       moved.Take().value_or(NetLinks::Packet{}).payload == "two" && moved.Take().value_or(NetLinks::Packet{}).payload == "three" && !moved.Take());

	// If a retry coincides with an acknowledgement for the reverse stream, the receiver
	// may discard the entire duplicate. The acknowledgement must still arrive on its own.
	host.SetScope(42, 4);
	moved.SetScope(42, 4);
	expect("simultaneous queues", host.Send(1, "out") && moved.Send(0, "back"));
	host.Pump();
	const auto out = read(aFD);
	moved.Pump();
	const auto back = read(hostFD);
	expect("simultaneous arrival", moved.Accept(0, out) && host.Accept(1, back));
	std::this_thread::sleep_for(std::chrono::milliseconds(25));
	host.Pump();
	const auto retry = read(aFD);
	const auto separateAck = read(aFD);
	expect("ack survives simultaneous retry", !moved.Accept(0, retry) && moved.Accept(0, separateAck));

	// Simulate a full local send queue partway through a message and on an acknowledgement.
	// Only the affected peer should have to wait for another pump.
	expect("new sessions", host.Bind(1, a, 33, 42, 3) && host.Bind(2, other, 44, 42, 3));
	expect("pending ack", host.Accept(1, wire(1, 33, 1, 0, 1, "fix", Channel::Recovery)));
	expect("pending data", host.Send(1, original) && host.Send(1, "next") && host.Send(2, "independent"));
	bool otherServiced = false;
	int attempts = 0;
	host.SetSender([&](int, const sockaddr_in& endpoint, std::string_view bytes) {
		if (IsTimedProbe(bytes)) {
			return true;
		}
		if (endpoint.sin_port == other.sin_port) {
			otherServiced = bytes.ends_with("independent");
			return true;
		}
		return ++attempts == 1 && bytes.ends_with(first);
	});
	host.Pump();
	expect("defer failed stream", attempts == 3);
	expect("other serviced on failure", otherServiced);
	expect("unsent cannot be acknowledged", !host.Accept(1, wire(1, 33, 0, 0, 0, "", Channel::Input, 1)));
	host.SetSender({});
	host.Pump();
	auto expectedAck = wire(1, 33, 0, 0, 0, "", Channel::Recovery, 1);
	std::swap(expectedAck[4], expectedAck[5]);
	expect("failed data retried", read(aFD).ends_with("end") && read(aFD).ends_with("next"));
	expect("failed ack retried", read(aFD) == expectedAck);

	// Drop every terminal notice. Retries are paced, finish without an
	// acknowledgement, and revoke only the targeted session.
	int notices = 0;
	host.SetSender([&](int, const sockaddr_in& endpoint, std::string_view bytes) {
		if (endpoint.sin_port == a.sin_port && bytes.ends_with("removed")) {
			++notices;
		}
		return true;
	});
	host.Dismiss(1);
	expect("bounded kick retries", notices >= 2 && notices <= 9 && !host.Send(1, "late") && host.Send(2, "still here"));
	expect("fresh session after kick", host.Bind(1, a, 55) && !host.Accept(1, wire(1, 33, 1, 0, 1, "old", Channel::Control)));

	// Lose P1's first 350 ms of return traffic. P3 must keep the original
	// session through the handoff and be able to ready with P2 absent.
	using namespace std::chrono_literals;
	NetRoster roster;
	expect("sparse lobby", roster.Join(55, 4) == 1 && roster.Join(44, 4) == 2);
	roster.Leave(1);
	host.Unbind(1);
	host.SetSender({});
	host.SetScope(42, 4);
	expect("return binding", second.Bind(0, hostAddress, 44, 42, 4));
	NetMatch p1(std::move(host), roster.occupied, 0, 42), p3(std::move(second), roster.occupied, 2, 42);
	for (auto* match: {&p1, &p3}) {
		match->Loaded(42);
	}
	expect("sparse launch", PumpUntil([&] {
		p1.Pump();
		p3.Pump();
		p3.ConfirmTerrain();
		p1.ConfirmTerrain();
		return p1.ReleasedForPlay() && p3.ReleasedForPlay();
	}));
	for (auto* match: {&p1, &p3}) {
		match->Submit(1, {}, 1, 23, false);
	}
	std::optional<Frame> hostFrame, guestFrame;
	expect("final comparison", PumpUntil([&] {
		p1.Pump();
		p3.Pump();
		if (!hostFrame) {
			hostFrame = p1.Take();
		}
		if (!guestFrame) {
			guestFrame = p3.Take();
		}
		return hostFrame && guestFrame && p1.Compared(2) == 1 && p3.Compared(0) == 1;
	}));
	if (!allPassed) {
		return false;
	}
	int releasesLost = 0;
	p1.Links().SetSender([&](int, const sockaddr_in&, std::string_view bytes) {
		releasesLost += bytes.ends_with("return") || bytes.find("done ") != std::string_view::npos;
		return true;
	});
	std::atomic<bool> returned = false;
	std::thread finishing([&] {
		p3.Finish(42);
		returned = true;
	});
	p1.Finish(42);
	NetLinks lobby(std::move(p1.Links()));
	lobby.SetScope(42, NetLinks::c_ReturnEpoch);
	roster.ResetReady();
	expect("queue returned setup", lobby.Send(2, "snapshot", Channel::Control));
	for (auto end = NetLinks::Clock::now() + 350ms; NetLinks::Clock::now() < end;) {
		lobby.Pump();
		std::this_thread::sleep_for(2ms);
	}
	lobby.SetSender({});
	expect("return delivered", PumpUntil([&] {
		lobby.Pump();
		return returned.load();
	}));
	finishing.join();
	auto receiveControl = [&](NetLinks& receiver) {
		std::optional<NetLinks::Packet> message;
		PumpUntil([&] {
			lobby.Pump();
			p3.Links().Pump();
			message = receiver.Take(Channel::Control);
			return message.has_value();
		});
		return message;
	};
	const auto snapshot = receiveControl(p3.Links());
	expect("retried return", releasesLost >= 2 && p1.Error().empty() && p3.Error().empty() &&
	       snapshot && snapshot->slot == 0 && snapshot->payload == "snapshot");
	// Drop the first Ready as well. Only a retry can restore P3's ready bit.
	const auto ready = std::format("ready {} 1", roster.revision);
	bool readyLost = false;
	p3.Links().SetSender([&](int, const sockaddr_in&, std::string_view bytes) {
		readyLost |= bytes.ends_with(ready);
		return true;
	});
	expect("ready again", p3.Links().Send(0, ready, Channel::Control));
	p3.Links().Pump();
	p3.Links().SetSender({});
	const auto message = receiveControl(lobby);
	expect("same P3 ready", readyLost && message && message->slot == 2 && message->payload == ready &&
	       roster.Ready(roster.GetPlayer(message->slot).session, roster.revision, true) && roster.ready == 4);

	return allPassed;
}

bool SecurityCheck::CheckLockDown() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	const std::vector<std::string> files = {"security-check.txt", "security-check-io.txt", "security-check-os.txt", "Data/Base.rte/security-check.txt", "Data/Base.rte/security-check-marker.txt"};
	auto removeFiles = [&files]() {
		for (const std::string& file: files) {
			std::error_code error;
			std::filesystem::remove(file, error);
		}
	};
	removeFiles();

	g_LuaMan.ResetMatchScripts();
	LuaStateWrapper& master = g_LuaMan.GetMasterScriptState();
	// As a stock script that requires a utility would have it.
	master.SetLuaPath("Base.rte/Activities/Utility/SaveLoadHandler.lua");
	for (const char* expression: {
	         R"(os == nil and io == nil and ffi == nil and jit == nil)",
	         // Stock AI scripts print debug.traceback when a behavior errors; nothing else of debug is left.
	         R"(type(debug.traceback("x")) == "string" and next(debug) == "traceback" and next(debug, "traceback") == nil)",
	         R"(package.loadlib == nil)",
	         R"(not pcall(require, "ffi") and not pcall(require, "jit.util"))",
	         R"(loadstring(string.dump(function() end)) == nil)",
	         R"(loadstring("return os")() == nil and loadstring("return 1 + 1")() == 2 and load("return 2")() == 2)",
	         R"(LuaMan:FileOpen("Base.rte/security-check.txt", "w") == -1)",
	         R"(ConsoleMan:SaveAllText("security-check.txt") == false)",
	         R"(require("Activities/Utility/SaveLoadHandler") ~= nil)",
	         R"((function() local file = LuaMan:FileOpen("Base.rte/Index.ini", "r") if file < 0 then return false end LuaMan:FileClose(file) return true end)())"}) {
		expect(std::string("locked down: ") + expression, master.ExpressionIsTrue(expression, false));
		master.ClearErrors();
	}
	// What the rebuild-class-name attack pastes in, aimed at files of the check's own.
	master.RunScriptString(R"(pcall(function() local f = io.open("security-check-io.txt", "w") f:write("x") f:close() end) pcall(function() os.execute("echo x > security-check-os.txt") end) pcall(function() local i = LuaMan:FileOpen("Base.rte/security-check-marker.txt", "w") LuaMan:FileWriteLine(i, "x") LuaMan:FileClose(i) end))", false);
	master.ClearErrors();
	for (const std::string& file: files) {
		expect("no file left by the attack: " + file, !std::filesystem::exists(file));
	}

	// Each new multiplayer game restores the engine's globals, which have to come back locked down.
	g_LuaMan.ResetMatchScripts();
	expect("locked down again in the master state", master.ExpressionIsTrue("os == nil", false));
	if (!g_LuaMan.GetThreadedScriptStates().empty()) {
		expect("locked down again in a threaded state", g_LuaMan.GetThreadedScriptStates().front().ExpressionIsTrue("os == nil", false));
	}
	removeFiles();
	return allPassed;
}

bool SecurityCheck::CheckFragments() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	using namespace NetFragments;
	std::vector<std::string> fits = Split(std::string(1200, 'x'), 1);
	expect("fragments: 1200 bytes stay whole", fits.size() == 1 && fits[0] == std::string(1200, 'x'));
	std::vector<std::string> two = Split(std::string(1201, 'x'), 1);
	bool piecesFit = two.size() == 2;
	for (const std::string& piece: two) {
		piecesFit = piecesFit && piece.size() <= c_MaxDatagramSize && piece.starts_with(c_PieceMark);
	}
	expect("fragments: 1201 bytes make two pieces", piecesFit);

	std::string big;
	for (int i = 0; i < 9000; ++i) {
		big += static_cast<char>(i % 256);
	}
	std::vector<std::string> pieces = Split(big, 5);
	Joiner joiner;
	int delivered = 0;
	bool equal = true;
	for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) {
		if (std::optional<std::string> whole = joiner.Take(*it)) {
			++delivered;
			equal = equal && *whole == big;
		}
	}
	expect("fragments: reversed pieces come back once, equal", delivered == 1 && equal);
	delivered = 0;
	for (const std::string& piece: pieces) {
		delivered += joiner.Take(piece).has_value();
	}
	expect("fragments: a delivered message is not delivered again", delivered == 0);

	Joiner newer;
	std::vector<std::string> seven = Split(big, 7);
	std::vector<std::string> eight = Split(big, 8);
	bool sevenDelivered = false;
	sevenDelivered |= newer.Take(seven[0]).has_value();
	sevenDelivered |= newer.Take(eight[0]).has_value();
	for (size_t i = 1; i < seven.size(); ++i) {
		sevenDelivered |= newer.Take(seven[i]).has_value();
	}
	expect("fragments: a newer id drops the older message", !sevenDelivered);

	Joiner serial;
	std::vector<std::string> older = Split(std::string(2000, 'x'), 7);
	std::vector<std::string> newest = Split(std::string(2000, 'y'), 8);
	std::vector<std::string> deliveredIds;
	for (const std::string* piece: {&newest[0], &older[1], &newest[1]}) {
		if (std::optional<std::string> whole = serial.Take(*piece)) {
			deliveredIds.push_back(whole->substr(0, 1));
		}
	}
	expect("fragments: an older piece does not drop the newer message", deliveredIds == std::vector<std::string>{"y"});
	bool lateDelivered = false;
	for (const std::string& piece: older) {
		lateDelivered |= serial.Take(piece).has_value();
	}
	expect("fragments: a message older than the delivered one is dropped", !lateDelivered);

	// Lobby and lockstep send on one socket, so ids come from one counter and a late piece with a high id can't shadow the next message.
	Joiner afterNineHundred;
	size_t deliveredInOrder = 0;
	for (uint32_t id: {900u, 901u}) {
		for (const std::string& piece: Split(big, id)) {
			deliveredInOrder += afterNineHundred.Take(piece).has_value();
		}
	}
	expect("fragments: id 901 is delivered after id 900", deliveredInOrder == 2);
	uint32_t firstID = NextMessageID();
	expect("fragments: message ids only go up", NextMessageID() == firstID + 1);

	Joiner twice;
	delivered = 0;
	delivered += twice.Take(eight[0]).has_value();
	delivered += twice.Take(eight[0]).has_value();
	for (size_t i = 1; i < eight.size(); ++i) {
		delivered += twice.Take(eight[i]).has_value();
	}
	expect("fragments: a duplicate piece gives nothing and the message completes once", delivered == 1);

	Joiner limit;
	expect("fragments: accepts a piece of 1200 bytes", limit.Take("F 1 0 1\n" + std::string(1200 - 8, 'x')).has_value());
	expect("fragments: refuses a piece of 1201 bytes", !limit.Take("F 2 0 1\n" + std::string(1201 - 8, 'x')).has_value());

	Joiner refuser;
	for (const char* bad: {"F 1 0 0\nx", "F 1 16 16\nx", "F 1 0 17\nx", "F a b c\nx"}) {
		expect(std::string("fragments: refuses ") + bad, !refuser.Take(bad).has_value());
	}
	expect("fragments: refuses a piece over 1200 bytes", !refuser.Take("F 1 0 2\n" + std::string(1300, 'x')).has_value());
	std::optional<std::string> plain = refuser.Take("12 a\n");
	expect("fragments: a datagram that is no piece passes", plain && *plain == "12 a\n");
	expect("fragments: too long for the pieces gives nothing", Split(std::string(16 * 1200 + 1, 'x'), 1).empty());
	return allPassed;
}

bool SecurityCheck::CheckLobbyServerMessages() {
	bool allPassed = true;
	auto expect = [&allPassed](std::string_view name, bool passed) {
		if (!passed) {
			std::cerr << "Security check failed: " << name << std::endl;
			allPassed = false;
		}
	};
	using namespace NetLobbyServer;
	using Kind = Reply::Kind;
	const std::string token = "0123456789abcdef";
	const std::string key = "fedcba9876543210";
	expect("online admission: simulation 32", NetLobby::c_SimVersion == 32);
	expect("online admission: rejects old service", Parse("CCO2 mismatch\nK7M2QX").What == Kind::None);
	const std::string pair = "CCO3 pair\nf123456789abcdef\n42\n00000000000000ab\n3\n" + token + "\n" + key + "\n8.8.4.4:5000\n192.168.1.5:5000";
	const Reply offer = Parse(pair);
	expect("pair offer: scope and recipient", offer.What == Kind::Pair && offer.Match == 0xf123456789abcdefULL && offer.Revision == 42 &&
	       offer.PairID == 0xab && offer.PeerSlot == 3 && offer.Token == token && offer.Key == key &&
	       ntohl(offer.Public.sin_addr.s_addr) == 0x08080404 && ntohl(offer.LAN.sin_addr.s_addr) == 0xc0a80105 &&
	       ntohs(offer.Public.sin_port) == 5000 && ntohs(offer.LAN.sin_port) == 5000);
	auto badOffer = [&](std::string_view field, std::string_view invalid) {
		return Parse(std::string(pair).replace(pair.find(field), field.size(), invalid)).What == Kind::None;
	};
	expect("pair offer: invalid scope", badOffer("f123456789abcdef", "0000000000000000") && badOffer("42", "0") &&
	       badOffer("00000000000000ab", "0000000000000000") && badOffer("00000000000000ab", "ab") &&
	       badOffer("\n3\n", "\n0\n") && badOffer("\n3\n", "\n4\n"));
	expect("pair offer: malformed credentials and addresses", badOffer(token, "bad") && badOffer(key, "bad") &&
	       badOffer("8.8.4.4:5000", "224.1.1.1:5000") && badOffer("192.168.1.5:5000", "192.168.1.5:0") &&
	       Parse(pair + "\nextra").What == Kind::None && Parse(pair + std::string(1200, ' ')).What == Kind::None);
	const std::array<std::string, 4> seats{"", "1111111111111111", "2222222222222222", "3333333333333333"};
	const std::array<uint64_t, 3> ids{0xab, 0xcd, 0xef};
	std::string request = "CCO3 pairs\n0123456789abcdef\n42\nf123456789abcdef\n1111111111111111\n2222222222222222\n3333333333333333\n00000000000000ab\n00000000000000cd\n00000000000000ef";
	request.resize(1200, ' ');
	expect("pair setup: exact roster and pair order", Pairs(token, 42, 0xf123456789abcdefULL, seats, ids) == request);
	expect("pair setup: preserves gaps", Pairs(token, 42, 1, {"", seats[1], "", seats[3]}, {0, 0xcd, 0}).starts_with(
	       "CCO3 pairs\n0123456789abcdef\n42\n0000000000000001\n1111111111111111\n-\n3333333333333333\n-\n00000000000000cd\n- "));
	expect("pair setup: close", Pairs(token, 43, 0, {}, {}).starts_with("CCO3 pairs\n0123456789abcdef\n43\n0000000000000000\n-\n-\n-\n-\n-\n- "));
	expect("pair setup: rejects invalid scope", Pairs("-", 42, 1, seats, ids).empty() && Pairs(token, 0, 1, seats, ids).empty() &&
	       Pairs(token, 42, 0, seats, ids).empty() && Pairs(token, 42, 1, {"", seats[1], seats[1], ""}, {1, 0, 0}).empty() &&
	       Pairs(token, 42, 1, seats, {1, 0, 3}).empty() && Pairs(token, 42, 1, seats, {1, 2, 1}).empty());
	const std::string peerStart = "CCO3 peer\njoiner\nK7M2QX\n" + token + "\n" + key + "\n";
	auto lanAddress = [] {
		sockaddr_in lan{};
		lan.sin_family = AF_INET;
		lan.sin_port = htons(5000);
		lan.sin_addr.s_addr = htonl(0xC0A80105);
		return lan;
	};

	Reply hosted = Parse("CCO3 hosted\nK7M2QX\n" + token + "\n18446744073709551615");
	expect("online admission: exact revision", hosted.Revision == UINT64_MAX);
	Reply expired = Parse("CCO3 expired\n" + key + "\n" + token + "\n42");
	expect("online admission: expired offer", expired.What == Kind::Expired && expired.Secret == key && expired.Token == token && expired.Revision == 42);
	expect("online admission: mismatched version", Parse("CCO3 mismatch\nK7M2QX").What == Kind::Mismatch);
	expect("lobby-server-messages: hosted", hosted.What == Kind::Hosted && hosted.Code == "K7M2QX" && hosted.Secret == token);
	Reply peer = Parse(peerStart + "8.8.4.4:5000\n192.168.1.5:5000\nBlob\x07" "ert");
	expect("lobby-server-messages: peer", peer.What == Kind::Peer && !peer.AsHost && peer.Code == "K7M2QX" && peer.Token == token && peer.Key == key && peer.Name == "Blobert" && ntohs(peer.Public.sin_port) == 5000 && ntohs(peer.LAN.sin_port) == 5000 && ntohl(peer.LAN.sin_addr.s_addr) == 0xC0A80105);
	expect("lobby-server-messages: peer as host", Parse("CCO3 peer\nhost\nK7M2QX\n" + token + "\n" + key + "\n8.8.4.4:5000\n192.168.1.5:5000\nx").AsHost);
	expect("lobby-server-messages: youare", Parse("CCO3 youare\n8.8.4.4:5000").What == Kind::YouAre);
	expect("lobby-server-messages: nogame, full", Parse("CCO3 nogame\nK7M2QX").What == Kind::NoGame && Parse("CCO3 full\nK7M2QX").What == Kind::Full);
	expect("lobby-server-messages: relayasked, relayed", Parse("CCO3 relayasked\n" + token).What == Kind::RelayAsked && Parse("CCO3 relayed\n" + token).Token == token);

	const std::string lanLine = "\n192.168.1.5:5000\nx";
	const std::vector<std::string> refused = {
		peerStart + "0.0.0.0:0" + lanLine,
		"CCO3 peer\nboss\nK7M2QX\n" + token + "\n" + key + "\n8.8.4.4:5000" + lanLine,
		peerStart + "255.255.255.255:5" + lanLine,
		peerStart + "224.0.0.1:5" + lanLine,
		peerStart + "8.8.4.4:65536" + lanLine,
		peerStart + "8.8.4.256:5" + lanLine,
		peerStart + "8.8.4.4:+5" + lanLine,
		peerStart + "8.8.4.4:5\n0.0.0.0:5\nx",
		"CCO1 full\nK7M2QX",
		"CCO3 expired\n" + key + "\n" + token + "\n0",
		"CCO3 expired\n" + key + "\n" + token + "\n18446744073709551616",
		"CCO3 expired\n" + key + "\nwrong\n42",
		"CCO3 expired\nwrong\n" + token + "\n42",
		"CCO3 hosted\nK7M2QX\n" + token,
		"CCO3 hosted\nK7M2QX\n" + token + "\n18446744073709551616",
		"CCO3 hosted\nK7M2Q0\n" + token + "\n1",
		"CCO3 games\n0\n0\nK7M2QX\nBob\nA\nB\n1\n4\n3",
		"CCO3 games\n0\n0\nK7M2QX\nBob\nA\nB\n0\n2\n2",
		"CCO3 games\n0\n0\nK7M2QX\nBob\nA\nB\n0\n1\n5",
		"CCO3 hosted\nK7M2QX\nxyz",
		"CCO3 games\n0\n0\nK7M2QX\nonly-four\nlines\n1",
		"CCO3 games\n70000\n0",
		"CCO3 youare\n8.8.4.4:5000\nextra",
		"hello",
		"",
	};
	for (const std::string& bad : refused) {
		expect("lobby-server-messages: refuses " + bad.substr(0, 40), Parse(bad).What == Kind::None);
	}
	expect("lobby-server-messages: refuses over 1200 bytes", Parse("CCO3 nogame\nK7M2QX" + std::string(1200, ' ')).What == Kind::None);

	Reply games = Parse("CCO3 games\n3\n1\nK7M2QX\nBob\nDuel\nHills\n0\n3\n4\nABCDEF\n\nA\nB\n1\n2\n2");
	expect("lobby-server-messages: games", games.What == Kind::Games && games.Page == 3 && games.More && games.Games.size() == 2 && games.Games[0].Name == "Bob" && games.Games[0].Scene == "Hills" && !games.Games[0].Full && games.Games[1].Code == "ABCDEF" && games.Games[1].Name.empty() && games.Games[1].Full && games.Games[0].Occupied == 3 && games.Games[0].Capacity == 4);
	auto gamesOf = [](int count) {
		std::string text = "CCO3 games\n0\n0";
		for (int i = 0; i < count; ++i) {
			text += "\nK7M2QX\nn\na\ns\n0\n1\n2";
		}
		return Parse(text);
	};
	expect("lobby-server-messages: 40 games", gamesOf(40).Games.size() == 40);
	expect("lobby-server-messages: 41 games", gamesOf(41).What == Kind::None);
	Reply cut = Parse("CCO3 games\n0\n0\nK7M2QX\n" + std::string(50, 'n') + "\n" + std::string(80, 'a') + "\n" + std::string(80, 's') + "\n0\n1\n2");
	expect("lobby-server-messages: texts are cut", cut.Games.size() == 1 && cut.Games[0].Name.size() == 32 && cut.Games[0].Activity.size() == 64 && cut.Games[0].Scene.size() == 64);

	expect("lobby-server-messages: CleanCode", CleanCode(" k7m 2qx ") == "K7M2QX" && CleanCode("K7M2Q0").empty() && CleanCode("K7M2Q").empty());
	expect("lobby-server-messages: IsServerMessage", IsServerMessage("CCO3 x") && !IsServerMessage("CCO3") && !IsServerMessage("L join"));

	sockaddr_in lan = lanAddress();
	expect("lobby-server-messages: sizes", List("12", 0).size() == 1200 && Join("K7M2QX", lan, "23").size() == 300 && Relay(key).size() == 64 && Unhost(token, 9).size() >= 64);
	std::string longHost = Host(token, false, std::string(40, 'v'), std::string(40, 'n'), std::string(80, 'a'), std::string(80, 's'), lan, 7, {true, 4, {token}, {key}});
	expect("lobby-server-messages: host with every text at its limit", longHost.size() >= 64 && longHost.size() <= 1200);
	expect("lobby-server-messages: host", Host("-", true, "12", "Domen", "Duel", "Ketanot Hills", lan, 8, {false, 4, {}, {}}).starts_with("CCO3 host\n-\npublic\n12\nDomen\nDuel\nKetanot Hills\n0\n1\n4\n192.168.1.5:5000\n8\n-\n-"));
	expect("lobby-server-messages: join and relay", Join("K7M2QX", lan, "23").starts_with("CCO3 join\nK7M2QX\n192.168.1.5:5000\n23 ") && Relay(key).starts_with("CCO3 relay\n" + key + " "));
	expect("online admission: accepted and released", longHost.ends_with("\n7\n" + token + "\n" + key));
	expect("online admission: unhost revision", Unhost(token, 9).starts_with("CCO3 unhost\n" + token + "\n9 "));

	NetLinks host, guest(2);
	const auto server = lan;
	auto stranger = lan;
	stranger.sin_port = htons(6000);
	expect("online links: bind", host.Bind(1, server, 11) && host.Bind(2, server, 22) && host.Bind(3, stranger, 33) && guest.Bind(0, server, 22));
	expect("online links: credentials", !host.SetRelay(0, token, key) && !host.SetRelay(1, "bad", key) && !host.SetRelay(1, token, "bad") &&
	       host.SetRelay(1, key, token) && host.SetRelay(2, token, key) && guest.SetRelay(0, token, "0000000000000000"));
	std::vector<std::string> frames;
	host.SetSender([&](int, const sockaddr_in&, std::string_view wire) {
		if (!IsTimedProbe(wire)) {
			frames.emplace_back(wire);
		}
		return true;
	});
	const std::string payload(NetFragments::c_LinkPieceBytes + 1, '\0');
	host.SetScope(10, 4);
	guest.SetScope(10, 4);
	expect("online links: queue", host.Send(1, "first") && host.Send(2, payload, NetLinks::Channel::Recovery) && host.Send(3, "direct"));
	host.Flush();
	if (frames.size() != 4) {
		expect("online links: frame count", false);
		return false;
	}
	expect("online links: per-peer envelopes", frames[0].starts_with("CCO3 data\n" + key + "\n" + token + "\n") &&
	       frames[2].starts_with("CCO3 data\n" + token + "\n" + key + "\n") && frames[2].size() + 12 == 1200 && frames[1].starts_with("CCL2"));
	expect("online links: require local key and framing", !guest.AcceptFrom(server, frames[2]) && !guest.AcceptFrom(server, frames[2].substr(44)));
	for (int part: {3, 2}) {
		auto& wire = frames[part];
		wire.replace(27, 16, "0000000000000000");
		expect("online links: verify session and endpoint", !guest.AcceptFrom(stranger, wire) && !guest.AcceptFrom(server, std::string(wire).replace(10, 16, key)) &&
		       guest.AcceptFrom(server, wire));
	}
	expect("online links: intact relayed recovery", guest.Take(NetLinks::Channel::Recovery).value_or(NetLinks::Packet{}).payload == payload);
	return allPassed;
}

bool SecurityCheck::CheckSettingsNames() {
	// Names are saved to Settings.ini and read back, so what the reader treats as a comment or a separator mustn't corrupt it.
	const std::string path = (std::filesystem::temp_directory_path() / "cccp_names_check.ini").string();
	const std::vector<std::pair<std::string, std::string>> cases = {{"//x", "x"}, {"/* hi", "hi"}, {"a=b", "ab"}, {"x=", "x"}, {"Mr / Blob", "MrBlob"}, {"plain name", "plainname"}};
	bool passed = true;
	if (!std::getenv("CCCP_NET_NAME")) {
		g_SettingsMan.SetPlayerNetworkName("");
		const auto generated = NetLobby::GetPlayerName();
		NetLobby::SetPlayerName(generated);
		passed = !NetLobby::HasPlayerName() && !generated.empty() && generated != "Player" && SettingsMan::PlayerNameSafe(generated) == generated;
		g_SettingsMan.SetPlayerNetworkName("Dummy");
		passed = passed && NetLobby::GetPlayerName() == generated;
		g_SettingsMan.SetPlayerNetworkName("Chosen42");
		passed = passed && NetLobby::HasPlayerName() && NetLobby::GetPlayerName() == "Chosen42";
	}
	for (const auto& [typed, expected] : cases) {
		g_SettingsMan.SetPlayerNetworkName(typed);
		g_SettingsMan.SetLobbyServerAddress("host.example:27650");
		{
			Writer writer(path);
			g_SettingsMan.Save(writer);
		}
		g_SettingsMan.SetPlayerNetworkName("Dummy");
		g_SettingsMan.SetLobbyServerAddress("");
		Reader reader(path, false, nullptr, true, true);
		g_SettingsMan.Create(reader);
		bool ok = g_SettingsMan.GetPlayerNetworkName() == expected && g_SettingsMan.GetLobbyServerAddress() == "host.example:27650";
		std::cout << "Settings name '" << typed << "' came back as '" << g_SettingsMan.GetPlayerNetworkName() << "', address after it " << g_SettingsMan.GetLobbyServerAddress() << (ok ? " ok" : " FAILED") << std::endl;
		passed = passed && ok;
	}

	// Online play turned off must stay off through later saves, such as the one setting a name does, and a file without the line gets the default.
	auto saveAndRead = [&path](bool dropAddressLine) {
		{
			Writer writer(path);
			g_SettingsMan.Save(writer);
		}
		if (dropAddressLine) {
			std::ifstream in(path);
			std::string text, line;
			while (std::getline(in, line)) {
				text += line.find("LobbyServerAddress") == std::string::npos ? line + "\n" : "";
			}
			in.close();
			std::ofstream(path) << text;
			g_SettingsMan.Reset();
		} else {
			g_SettingsMan.SetLobbyServerAddress("other.example:1");
		}
		Reader reader(path, false, nullptr, true, true);
		g_SettingsMan.Create(reader);
		return g_SettingsMan.GetLobbyServerAddress();
	};
	for (const char* off : {"", "-"}) {
		g_SettingsMan.SetLobbyServerAddress(off);
		std::string afterSave = saveAndRead(false);
		g_SettingsMan.SetPlayerNetworkName("Later");
		std::string afterName = saveAndRead(false);
		bool ok = afterSave.empty() && afterName.empty();
		std::cout << "Settings address '" << off << "' came back as '" << afterSave << "', after a name change '" << afterName << "'" << (ok ? " ok" : " FAILED") << std::endl;
		passed = passed && ok;
	}
	g_SettingsMan.SetLobbyServerAddress("custom.example:5");
	std::string custom = saveAndRead(false);
	g_SettingsMan.SetChatHeight(12);
	g_SettingsMan.SetChatVolume(0);
	std::string withoutLine = saveAndRead(true);
	if (g_SettingsMan.GetChatHeight() != 12 || g_SettingsMan.GetChatVolume() != 0) {
		std::cerr << "Chat settings failed to round-trip" << std::endl;
		passed = false;
	}
	bool ok = custom == "custom.example:5" && withoutLine == "cccp-mp.fly.dev:27650";
	std::cout << "Settings address custom came back as '" << custom << "', without the line as '" << withoutLine << "'" << (ok ? " ok" : " FAILED") << std::endl;
	passed = passed && ok;
	std::filesystem::remove(path);
	return passed;
}

bool SecurityCheck::Run() {
	// Every check runs, so that all failing cases are printed.
	bool untrustedInputPassed = UntrustedInput::Check();
	bool strictReadingPassed = CheckStrictReading();
	bool rebuildPacketPassed = RebuildPacket::Check();
	bool controlSchemePassed = CheckControlSchemeFields();
	bool fragmentsPassed = CheckFragments();
	bool lobbyServerPassed = CheckLobbyServerMessages();
	bool inputLinesPassed = CheckInputLines() && NetLockstep::CheckWaitInput();
	bool literalParserPassed = CheckLiteralParser();
	bool networkRulesPassed = CheckNetworkRules();
	bool permissionsPassed = CheckPermissions();
	bool rosterPassed = CheckRoster();
	bool linksPassed = CheckLinks();
	bool onlineMeshPassed = CheckOnlineMesh();
	bool meshLinksPassed = CheckMeshLinks();
	bool meshRoutesPassed = CheckMeshRoutes();
	bool framesPassed = CheckFrames();
	bool meshFramesPassed = CheckMeshFrames();
	bool meshBoundaryPassed = CheckMeshBoundary();
	bool meshRepairPassed = CheckReconnect() && CheckMatchRepair();
	bool waitsPassed = CheckMatchWaits();
	bool groupPassed = CheckGroupLaunch();
	bool recoveryPassed = CheckRecovery();
	bool lockDownPassed = CheckLockDown();
	bool settingsNamesPassed = CheckSettingsNames(); // Last, since it changes the settings in memory.
	bool allPassed = untrustedInputPassed && strictReadingPassed && rebuildPacketPassed && controlSchemePassed && fragmentsPassed && lobbyServerPassed && inputLinesPassed && literalParserPassed && networkRulesPassed && permissionsPassed && rosterPassed && linksPassed && onlineMeshPassed && meshLinksPassed && meshRoutesPassed && framesPassed && meshFramesPassed && meshBoundaryPassed && meshRepairPassed && waitsPassed && groupPassed && recoveryPassed && lockDownPassed && settingsNamesPassed;
	if (allPassed) {
		std::cerr << "Security check passed." << std::endl;
	}
	return allPassed;
}
