#include "Fuzzing.h"

#include "ActivityMan.h"
#include "BuyMenuGUI.h"
#include "Constants.h"
#include "ContentFile.h"
#include "GAScripted.h"
#include "GameActivity.h"
#include "InputRecorder.h"
#include "InputScheme.h"
#include "LuaMan.h"
#include "MovableMan.h"
#include "NetFragments.h"
#include "NetLinks.h"
#include "NetLobby.h"
#include "NetLobbyServer.h"
#include "NetLockstep.h"
#include "NetSocket.h"
#include "PresetMan.h"
#include "Reader.h"
#include "RebuildPacket.h"
#include "Scene.h"
#include "SceneLayer.h"
#include "SceneMan.h"
#include "System.h"
#include "UInputMan.h"

#include "lua.hpp"
#include <SDL3/SDL.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

#ifdef CCCP_FUZZING
extern "C" int LLVMFuzzerRunDriver(int* argc, char*** argv, int (*callback)(const uint8_t* data, size_t size));
#endif

using namespace RTE;

std::string Fuzzing::s_Target;
std::vector<std::string> Fuzzing::s_Args;
bool Fuzzing::s_Replay = false;
std::vector<std::string> Fuzzing::s_Command;

namespace {
	const std::vector<std::string> c_Targets = {"lobby-announce", "lobby-host", "lobby-joiner", "lockstep-message", "fragments", "lobby-server-message", "blob-part", "control-scheme", "lua-literal", "rebuild", "digest", "objects", "input-line"};
	constexpr int c_FuzzUpdate = 60; //!< The simulation update of the running game that the game-backed targets start libFuzzer at.
	constexpr int c_ReplayInterval = 200; //!< How many simulation updates a replay with a game runs between inputs, and after the last one.
	constexpr size_t c_MaxRebuildTextSize = 8 * 1024 * 1024; //!< As NetLockstep's.

	/// The files to replay: the folder's, by name, or the one file named.
	std::vector<std::filesystem::path> ReplayFiles(const std::string& folder) {
		std::vector<std::filesystem::path> files;
		if (std::filesystem::is_directory(folder)) {
			for (const std::filesystem::directory_entry& entry: std::filesystem::directory_iterator(folder)) {
				if (entry.is_regular_file()) {
					files.push_back(entry.path());
				}
			}
			std::sort(files.begin(), files.end());
		} else if (std::filesystem::is_regular_file(folder)) {
			files.emplace_back(folder);
		}
		return files;
	}

	std::string ReadWholeFile(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}

	/// The other machine's address, the same each time, so that what it says after joining comes from the peer.
	sockaddr_in FuzzSender() {
		sockaddr_in sender{};
		sender.sin_family = AF_INET;
		sender.sin_port = htons(47532);
		sender.sin_addr.s_addr = htonl(0x7f000001);
		return sender;
	}

	/// Has the joiner's digest be this machine's own, as the host's digest leaves it before the host's objects arrive.
	void UseOwnDigest() {
		std::string digest;
		g_MovableMan.WriteSyncDigest(digest);
		uint32_t digestSize = static_cast<uint32_t>(digest.size());
		std::string payload(reinterpret_cast<const char*>(&digestSize), sizeof(digestSize));
		NetLockstep::FuzzBlob('D', payload + digest);
	}

	/// Puts small blank layers where a saved Scene's terrain looks for them, as a rebuild puts the host's there before reading its game.
	void RegisterBlankLayers() {
		static bool registered = false;
		if (registered) {
			return;
		}
		registered = true;
		for (const char* name: {"Mat", "FG", "BG", "UST0", "UST1", "UST2", "UST3"}) {
			SDL_Surface* image = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_INDEX8);
			SDL_Palette* palette = ContentFile::DefaultPaletteToSDL();
			SDL_SetSurfacePalette(image, palette);
			SDL_DestroyPalette(palette);
			ContentFile::ManuallyLoadDataPNG(g_PresetMan.GetFullModulePath(c_UserScriptedSavesModuleName) + "/Save " + name + ".png", image);
		}
	}

	/// Reads a game's text strictly into a new Activity and Scene, as a rebuild does before it launches them.
	void ReadGameStrictly(const std::string& gameText) {
		RegisterBlankLayers();
		Reader reader(std::make_unique<std::istringstream>(gameText), g_PresetMan.GetFullModulePath(c_UserScriptedSavesModuleName) + "/Fuzz/Save.ini", true, nullptr, false);
		reader.SetStrict();
		std::unique_ptr<Scene> scene(std::make_unique<Scene>());
		std::unique_ptr<GAScripted> activity(std::make_unique<GAScripted>());
		std::string originalScenePresetName;
		bool placeObjects = true;
		bool placeUnits = true;
		while (reader.NextProperty()) {
			std::string propName = reader.ReadPropName();
			if (propName == "Activity") {
				reader >> activity.get();
			} else if (propName == "OriginalScenePresetName") {
				reader >> originalScenePresetName;
			} else if (propName == "PlaceObjectsIfSceneIsRestarted") {
				reader >> placeObjects;
			} else if (propName == "PlaceUnitsIfSceneIsRestarted") {
				reader >> placeUnits;
			} else if (propName == "Scene") {
				reader >> scene.get();
			}
		}
	}

	/// Rebuilds the running game from a game's text, with this machine's own terrain, as the joiner rebuilds from the host's.
	void RebuildFrom(const std::string& gameText) {
		std::vector<RebuildPacket::Layer> expected;
		std::string packed;
		if (const Scene* scene = g_SceneMan.GetScene()) {
			std::vector<SceneLayerInfo> infos = scene->GetCopiedSceneLayerBitmaps();
			std::vector<RebuildPacket::Layer> layers = RebuildPacket::FromSceneLayers(infos);
			for (const RebuildPacket::Layer& layer: layers) {
				expected.push_back({layer.name, layer.width, layer.height, {}});
			}
			packed = RebuildPacket::Pack(gameText, layers);
		}
		std::string unpackedText;
		std::vector<RebuildPacket::Layer> layers;
		std::string failure = "it didn't unpack";
		if (!RebuildPacket::Unpack(packed, expected, c_MaxRebuildTextSize, unpackedText, layers) || !g_ActivityMan.LaunchGameFromMemory("LockstepReload", unpackedText, RebuildPacket::ToSceneLayers(std::move(layers)), true, failure)) {
			std::printf("Fuzzing: the rebuild was refused: %s.\n", failure.c_str());
		}
	}

	/// Puts an argument in quotes, if it needs them, for the shell that libFuzzer's -fork runs its jobs through.
	std::string ShellQuoted(const std::string& arg) {
		if (!arg.empty() && arg.find_first_of(" \t'\"\\$`*?[]{}()<>|&;#~!") == std::string::npos) {
			return arg;
		}
		std::string quoted = "'";
		for (char character: arg) {
			quoted += character == '\'' ? std::string("'\\''") : std::string(1, character);
		}
		return quoted + "'";
	}

	/// The master Lua state, with LiteralParser.Parse as a global.
	lua_State* LiteralParserState() {
		static lua_State* state = [] {
			LuaStateWrapper& master = g_LuaMan.GetMasterScriptState();
			master.SetLuaPath("Base.rte/Activities/Utility/LiteralParser.lua");
			master.RunScriptString("FuzzLiteralParse = require(\"Activities/Utility/LiteralParser\").Parse", false);
			return master.GetLuaState();
		}();
		return state;
	}
} // namespace

void Fuzzing::Request(const std::string& target, std::vector<std::string> args, bool replay, std::vector<std::string> command) {
#ifndef CCCP_FUZZING
	if (!replay) {
		std::printf("This build can't fuzz.\n");
		std::exit(2);
	}
#endif
	if (std::find(c_Targets.begin(), c_Targets.end(), target) == c_Targets.end()) {
		std::printf("There is no fuzzing target called %s.\n", target.c_str());
		std::exit(2);
	}
	s_Target = target;
	s_Args = std::move(args);
	s_Replay = replay;
	s_Command = std::move(command);
}

int Fuzzing::RunAfterDataLoad() {
	bool launches = std::find(s_Command.begin(), s_Command.end(), "-activity") != s_Command.end();
	if (s_Target == "digest" || s_Target == "objects" || s_Target == "input-line" || (s_Replay && launches && s_Target == "rebuild")) {
		if (!launches) {
			std::printf("Fuzzing %s needs a game: add -activity.\n", s_Target.c_str());
			return 2;
		}
		return -1;
	}
	return FuzzOrReplayEach();
}

void Fuzzing::BeginSimUpdate() {
	static long long update = 0;
	static std::vector<std::filesystem::path> files;
	static size_t nextFile = 0;
	if (s_Target.empty()) {
		return;
	}
	++update;
	if (!s_Replay) {
		if (update == c_FuzzUpdate) {
			if (s_Target == "objects") {
				UseOwnDigest();
			}
			std::exit(FuzzOrReplayEach());
		}
		return;
	}
	if (update % c_ReplayInterval != 0) {
		return;
	}
	if (update == c_ReplayInterval) {
		files = ReplayFiles(s_Args.empty() ? "" : s_Args[0]);
	}
	if (nextFile == files.size()) {
		std::printf("Fuzzing: replayed %zu inputs through %s.\n", files.size(), s_Target.c_str());
		System::SetQuit();
		return;
	}
	std::printf("Fuzzing: replaying %s.\n", files[nextFile].string().c_str());
	std::string data = ReadWholeFile(files[nextFile++]);
	if (s_Target == "rebuild") {
		RebuildFrom(data);
		return;
	}
	if (s_Target == "objects") {
		UseOwnDigest();
	}
	RunOne(s_Target, reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

int Fuzzing::RunOne(std::string_view target, const uint8_t* data, size_t size) {
	std::string text(reinterpret_cast<const char*>(data), size);
	if (target == "lobby-host" || target == "lobby-joiner" || target == "lobby-announce" || target == "lockstep-message") {
		// Exercise the link decoder on these corpora too. Use CheckLinks' P2 session and
		// scope to replay binary fragments, while still passing legacy inputs through.
		const bool guest = target == "lobby-joiner";
		static NetLinks links(guest ? 1 : 0);
		static unsigned inputs = 0;
		const int remote = guest ? 0 : 1;
		if (inputs++ % 64 == 0) {
			links.Unbind(remote);
			links.Bind(remote, FuzzSender(), 11, 42, 3);
		}
		if (links.Accept(remote, text)) {
			while (auto message = links.Take()) {
				if (target == "lockstep-message") {
					NetLockstep::FuzzDatagram(message->payload);
				} else if (guest) {
					NetLobby::HandleJoinerSide(message->payload);
				} else if (target == "lobby-host") {
					NetLobby::HandleHostSide(message->payload, FuzzSender());
				}
			}
			return 0;
		}
	}
	if (target == "lobby-announce") {
		NetLobby::HandleAnnouncement(text, FuzzSender());
	} else if (target == "lobby-host") {
		NetLobby::HandleHostSide(text, FuzzSender());
	} else if (target == "lobby-joiner") {
		NetLobby::HandleJoinerSide(text);
	} else if (target == "lockstep-message") {
		NetLockstep::FuzzDatagram(text);
	} else if (target == "fragments") {
		static NetFragments::Joiner joiner;
		static unsigned inputs = 0;
		joiner.Take(text);
		if (++inputs % 64 == 0) {
			joiner.Clear();
		}
	} else if (target == "lobby-server-message") {
		NetLobbyServer::Parse(text);
	} else if (target == "blob-part") {
		NetLockstep::FuzzDatagram(text.starts_with("S ") || text.starts_with("K ") ? text : "S " + text);
	} else if (target == "control-scheme") {
		InputScheme scheme;
		scheme.FromFixedFields(text);
	} else if (target == "lua-literal") {
		lua_State* state = LiteralParserState();
		lua_getglobal(state, "FuzzLiteralParse");
		lua_pushlstring(state, text.data(), text.size());
		// Parse gives nil and a message for what it can't read, so an error out of it is a finding.
		if (lua_pcall(state, 1, 0, 0) != 0) {
			std::printf("Fuzzing: LiteralParser.Parse raised an error: %s\n", lua_tostring(state, -1));
			std::abort();
		}
	} else if (target == "rebuild") {
		ReadGameStrictly(text);
	} else if (target == "digest") {
		NetLockstep::FuzzBlob('D', text);
	} else if (target == "objects") {
		NetLockstep::FuzzBlob('O', text);
	} else if (target == "input-line") {
		// Each line goes where NetLockstep sends a player's line: a cart to their buy menu, the rest to InputRecorder. Then the input is used, as at the next update.
		GameActivity* gameActivity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
		std::istringstream lines(text);
		for (std::string line; std::getline(lines, line);) {
			if (BuyMenuGUI* buyMenu = gameActivity && line.starts_with("Cart\t") ? gameActivity->GetBuyGUI(Players::PlayerOne) : nullptr) {
				buyMenu->SetCartFromLine(line);
				std::list<const SceneObject*> items;
				buyMenu->GetOrderList(items);
			} else {
				InputRecorder::ApplyLine(line);
			}
		}
		g_UInputMan.Update();
	}
	return 0;
}

int Fuzzing::FuzzOrReplayEach() {
	if (s_Replay) {
		std::vector<std::filesystem::path> files = ReplayFiles(s_Args.empty() ? "" : s_Args[0]);
		for (const std::filesystem::path& file: files) {
			std::printf("Fuzzing: replaying %s.\n", file.string().c_str());
			std::string data = ReadWholeFile(file);
			RunOne(s_Target, reinterpret_cast<const uint8_t*>(data.data()), data.size());
		}
		std::printf("Fuzzing: replayed %zu inputs through %s.\n", files.size(), s_Target.c_str());
		return 0;
	}
#ifdef CCCP_FUZZING
	// The game's crash handlers would keep libFuzzer from putting in its own, which save the input that crashed.
	for (int signalNumber: {SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE}) {
		std::signal(signalNumber, SIG_DFL);
	}
	static std::string ignoreRest = "-ignore_remaining_args=1";
	// libFuzzer pastes these together into the command its jobs run with, without quoting them.
	static std::vector<std::string> quotedCommand;
	for (const std::string& arg: s_Command) {
		quotedCommand.push_back(ShellQuoted(arg));
	}
	std::vector<char*> argv{quotedCommand.empty() ? const_cast<char*>("CortexCommand") : quotedCommand[0].data()};
	for (std::string& arg: s_Args) {
		argv.push_back(arg.data());
	}
	// libFuzzer leaves what follows this alone, and passes it on to the jobs that -fork starts, so they start the game the same way.
	argv.push_back(ignoreRest.data());
	for (size_t arg = 1; arg < quotedCommand.size(); ++arg) {
		argv.push_back(quotedCommand[arg].data());
	}
	int argc = static_cast<int>(argv.size());
	argv.push_back(nullptr);
	char** argvPointer = argv.data();
	return LLVMFuzzerRunDriver(&argc, &argvPointer, [](const uint8_t* data, size_t size) { return RunOne(s_Target, data, size); });
#else
	return 2;
#endif
}

void Fuzzing::SaveSeed(std::string_view target, std::string_view data) {
	static const char* folder = std::getenv("CCCP_FUZZ_SEEDS");
	static std::map<std::string, int, std::less<>> savedCounts;
	if (!folder || data.empty()) {
		return;
	}
	auto saved = savedCounts.try_emplace(std::string(target), 0).first;
	if (saved->second >= 200) {
		return;
	}
	++saved->second;
	std::filesystem::path targetFolder = std::filesystem::path(folder) / target;
	std::error_code error;
	std::filesystem::create_directories(targetFolder, error);
	// Both machines of a test save into the same folder, so each file takes the next free number.
	int number = 0;
	while (std::filesystem::exists(targetFolder / std::to_string(number))) {
		++number;
	}
	std::ofstream(targetFolder / std::to_string(number), std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
}
