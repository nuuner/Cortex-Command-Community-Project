#include "SecurityCheck.h"

#include "UntrustedInput.h"
#include "RebuildPacket.h"
#include "Constants.h"
#include "MovableObject.h"
#include "PresetMan.h"
#include "Reader.h"
#include "Scene.h"
#include "Writer.h"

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

bool SecurityCheck::Run() {
	// Every check runs, so that all failing cases are printed.
	bool untrustedInputPassed = UntrustedInput::Check();
	bool strictReadingPassed = CheckStrictReading();
	bool rebuildPacketPassed = RebuildPacket::Check();
	bool allPassed = untrustedInputPassed && strictReadingPassed && rebuildPacketPassed;
	if (allPassed) {
		std::cerr << "Security check passed." << std::endl;
	}
	return allPassed;
}
