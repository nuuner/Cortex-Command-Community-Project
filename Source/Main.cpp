/*          ______   ______   ______  ______  ______  __  __       ______   ______   __    __   __    __   ______   __   __   _____
           /\  ___\ /\  __ \ /\  == \/\__  _\/\  ___\/\_\_\_\     /\  ___\ /\  __ \ /\ "-./  \ /\ "-./  \ /\  __ \ /\ "-.\ \ /\  __-.
           \ \ \____\ \ \/\ \\ \  __<\/_/\ \/\ \  __\\/_/\_\/_    \ \ \____\ \ \/\ \\ \ \-./\ \\ \ \-./\ \\ \  __ \\ \ \-.  \\ \ \/\ \
            \ \_____\\ \_____\\ \_\ \_\ \ \_\ \ \_____\/\_\/\_\    \ \_____\\ \_____\\ \_\ \ \_\\ \_\ \ \_\\ \_\ \_\\ \_\\"\_\\ \____-
             \/_____/ \/_____/ \/_/ /_/  \/_/  \/_____/\/_/\/_/     \/_____/ \/_____/ \/_/  \/_/ \/_/  \/_/ \/_/\/_/ \/_/ \/_/ \/____/
   ______   ______   __    __   __    __   __  __   __   __   __   ______  __  __       ______  ______   ______      __   ______   ______   ______
  /\  ___\ /\  __ \ /\ "-./  \ /\ "-./  \ /\ \/\ \ /\ "-.\ \ /\ \ /\__  _\/\ \_\ \     /\  == \/\  == \ /\  __ \    /\ \ /\  ___\ /\  ___\ /\__  _\
  \ \ \____\ \ \/\ \\ \ \-./\ \\ \ \-./\ \\ \ \_\ \\ \ \-.  \\ \ \\/_/\ \/\ \____ \    \ \  _-/\ \  __< \ \ \/\ \  _\_\ \\ \  __\ \ \ \____\/_/\ \/
   \ \_____\\ \_____\\ \_\ \ \_\\ \_\ \ \_\\ \_____\\ \_\\"\_\\ \_\  \ \_\ \/\_____\    \ \_\   \ \_\ \_\\ \_____\/\_____\\ \_____\\ \_____\  \ \_\
    \/_____/ \/_____/ \/_/  \/_/ \/_/  \/_/ \/_____/ \/_/ \/_/ \/_/   \/_/  \/_____/     \/_/    \/_/ /_/ \/_____/\/_____/ \/_____/ \/_____/   \/_/

/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\*/

/// <summary>
/// Main driver implementation of the Retro Terrain Engine.
/// Data Realms, LLC - http://www.datarealms.com
/// Cortex Command Community Project - https://github.com/cortex-command-community
/// Cortex Command Community Project Discord - https://discord.gg/TSU6StNQUG
/// </summary>

#include "allegro.h"
#include <SDL3/SDL.h>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <deque>
#include <chrono>
#include <cstring>
#include <thread>
#include <SDL3_image/SDL_image.h>

#include "GUI.h"
#include "GUIInputWrapper.h"
#include "AllegroScreen.h"
#include "AllegroBitmap.h"

#include "MainMenuGUI.h"
#include "ScenarioGUI.h"
#include "PauseMenuGUI.h"
#include "TitleScreen.h"
#include "LoadingScreen.h"

#include "MenuMan.h"
#include "ConsoleMan.h"
#include "SettingsMan.h"
#include "PresetMan.h"
#include "UInputMan.h"
#include "PerformanceMan.h"
#include "FrameMan.h"
#include "PostProcessMan.h"
#include "SceneMan.h"
#include "MetaMan.h"
#include "WindowMan.h"
#include "GLResourceMan.h"
#include "CameraMan.h"
#include "ActivityMan.h"
#include "GameActivity.h"
#include "PrimitiveMan.h"
#include "ThreadMan.h"
#include "LuaMan.h"
#include "MusicMan.h"
#include "System.h"
#include "DeterminismChecker.h"
#include "InputRecorder.h"
#include "NetLockstep.h"
#include "InstantAim.h"
#include "PortableMathCheck.h"
#include "TerrainSync.h"
#include "PendingInput.h"
#include "InstantInput.h"
#include "InputDelayRule.h"
#include "NetLobby.h"
#include "NetRoster.h"
#include "SecurityCheck.h"
#include "Fuzzing.h"

#include "RenderTarget.h"
#include "tracy/Tracy.hpp"

#include "imgui_impl_sdl3.h"

#ifdef _WIN32
#include "windows.h"
#endif

extern "C" {
FILE __iob_func[3] = {*stdin, *stdout, *stderr};
}

using namespace RTE;

/// <summary>
/// The number of simulation updates to quit after, as set by command-line argument. Negative means to keep going.
/// </summary>
static std::chrono::steady_clock::time_point s_BenchmarkStart;
static long long s_SimUpdatesToQuitAfter = -1;

/// <summary>
/// Whether to quit once the Activity is over, as set by command-line argument.
/// </summary>
static bool s_QuitWhenActivityOver = false;

/// <summary>
/// Initializes all the essential managers.
/// </summary>
void InitializeManagers() {
	ThreadMan::Construct();
	TimerMan::Construct();
	PresetMan::Construct();
	SettingsMan::Construct();
	WindowMan::Construct();
	GLResourceMan::Construct();
	LuaMan::Construct();
	FrameMan::Construct();
	PerformanceMan::Construct();
	PostProcessMan::Construct();
	PrimitiveMan::Construct();
	AudioMan::Construct();
	GUISound::Construct();
	MusicMan::Construct();
	UInputMan::Construct();
	ConsoleMan::Construct();
	SceneMan::Construct();
	MovableMan::Construct();
	MetaMan::Construct();
	MenuMan::Construct();
	CameraMan::Construct();
	ActivityMan::Construct();
	LoadingScreen::Construct();

	g_ThreadMan.Initialize();
	g_SettingsMan.Initialize();
	g_WindowMan.Initialize();
	g_GLResourceMan.Initialize();

	g_LuaMan.Initialize();
	g_TimerMan.Initialize();
	g_FrameMan.Initialize();
	g_PostProcessMan.Initialize();
	g_PerformanceMan.Initialize();

	if (g_AudioMan.Initialize()) {
		g_GUISound.Initialize();
		g_MusicMan.Initialize();
	}

	g_UInputMan.Initialize();
	g_ConsoleMan.Initialize();
	g_SceneMan.Initialize();
	g_MovableMan.Initialize();
	g_MetaMan.Initialize();
	g_MenuMan.Initialize();

	// Overwrite Settings.ini after all the managers are created to fully populate the file. Up until this moment Settings.ini is populated only with minimal required properties to run.
	// If Settings.ini already exists and is fully populated, this will deal with overwriting it to apply any overrides performed by the managers at boot (e.g resolution validation).
	if (g_SettingsMan.SettingsNeedOverwrite()) {
		g_SettingsMan.UpdateSettingsFile();
	}
}

/// <summary>
/// Destroys all the managers and frees all loaded data before termination.
/// </summary>
void DestroyManagers() {
	g_MetaMan.Destroy();
	g_PerformanceMan.Destroy();
	g_MovableMan.Destroy();
	g_SceneMan.Destroy();
	g_ActivityMan.Destroy();
	g_GUISound.Destroy();
	g_AudioMan.Destroy();
	g_MusicMan.Destroy();
	g_PresetMan.Destroy();
	g_UInputMan.Destroy();
	g_PostProcessMan.Destroy();
	g_FrameMan.Destroy();
	g_TimerMan.Destroy();
	g_LuaMan.Destroy();
	ContentFile::FreeAllLoaded();
	g_ConsoleMan.Destroy();
	g_GLResourceMan.Destroy();
	g_WindowMan.Destroy();

#ifdef DEBUG_BUILD
	Entity::ClassInfo::DumpPoolMemoryInfo(Writer("MemCleanupInfo.txt"));
#endif
}

/// <summary>
/// Handling of the command-line arguments that affect how the managers are initialized, so have to be dealt with before that happens.
/// </summary>
/// <param name="argCount">Argument count.</param>
/// <param name="argValue">Argument values.</param>
void HandleEarlyMainArgs(int argCount, char** argValue) {
	std::string testTeams, testSlot;
	bool testRoster = false;
	// Skip the first argument because it's always the executable path/name
	for (int i = 1; i < argCount; ++i) {
		std::string currentArg = argValue[i];
		bool lastArg = i + 1 == argCount;

		if (currentArg == "-headless") {
			System::EnableHeadlessMode();
		} else if (currentArg == "-real-time") {
			System::EnableRealTimeMode();
		} else if (currentArg == "-check-instant-aim") {
			// Every check runs, so that all failing cases are printed.
			bool terrainPassed = TerrainSync::Check();
			bool optOutPassed = NetLockstep::CheckEvidenceOptOut();
			bool playerNamesPassed = NetLockstep::CheckRemotePlayerNames();
			bool turnsPassed = InstantAim::CheckTurns();
			bool pendingInputPassed = PendingInput::Check();
			bool instantInputPassed = InstantInput::Check();
			bool inputDelayPassed = InputDelayRule::Check();
			bool historyPassed = DeterminismChecker::CheckHistory();
			bool speedStatsPassed = SpeedStats::Check();
			bool lobbySetupPassed = NetLobby::Setup::Check();
			bool modFilesPassed = NetLobby::CheckModFilesAgreement();
			bool alarmEventsPassed = MovableMan::CheckTakeAddedAlarmEvents();
			bool portableMathPassed = PortableMathCheck::Check();
			// The managers aren't made yet at this point, and the live input check needs the input one.
			UInputMan::Construct();
			bool liveInputPassed = UInputMan::CheckLiveInput();
			std::exit(terrainPassed && optOutPassed && playerNamesPassed && turnsPassed && pendingInputPassed && instantInputPassed && inputDelayPassed && historyPassed && speedStatsPassed && lobbySetupPassed && modFilesPassed && alarmEventsPassed && portableMathPassed && liveInputPassed ? 0 : 1);
		} else if (currentArg == "-check-security") {
			SecurityCheck::Request();
		} else if (!lastArg && currentArg == "-fuzz") {
			// libFuzzer gets the folders and -flag=value arguments that follow the target, up to the next of the game's own options.
			// A job that libFuzzer's -fork starts has libFuzzer's arguments in front instead, up to -ignore_remaining_args=1, and the game's own after.
			char** marker = std::find_if(argValue + 1, argValue + argCount, [](const char* arg) { return std::string_view(arg) == "-ignore_remaining_args=1"; });
			int gameArgsStart = marker == argValue + argCount ? 1 : static_cast<int>(marker - argValue) + 1;
			std::vector<std::string> fuzzerArgs(argValue + 1, argValue + gameArgsStart - (gameArgsStart > 1 ? 1 : 0));
			int targetIndex = ++i;
			while (i + 1 < argCount && (argValue[i + 1][0] != '-' || std::strchr(argValue[i + 1], '='))) {
				fuzzerArgs.emplace_back(argValue[++i]);
			}
			std::vector<std::string> command{argValue[0]};
			command.insert(command.end(), argValue + gameArgsStart, argValue + targetIndex + 1);
			command.insert(command.end(), argValue + i + 1, argValue + argCount);
			Fuzzing::Request(argValue[targetIndex], std::move(fuzzerArgs), false, std::move(command));
		} else if (i + 2 < argCount && currentArg == "-fuzz-replay") {
			std::string target = argValue[++i];
			Fuzzing::Request(target, {argValue[++i]}, true, std::vector<std::string>(argValue, argValue + argCount));
		} else if (!lastArg && currentArg == "-determinism-record") {
			DeterminismChecker::StartRecording(argValue[++i]);
		} else if (!lastArg && currentArg == "-determinism-verify") {
			DeterminismChecker::StartVerifying(argValue[++i]);
		} else if (!lastArg && currentArg == "-input-record") {
			InputRecorder::StartRecording(argValue[++i]);
		} else if (!lastArg && currentArg == "-input-replay") {
			InputRecorder::StartReplaying(argValue[++i]);
		} else if (!lastArg && currentArg == "-net-host") {
			NetLockstep::SetHostPort(argValue[++i]);
		} else if (!lastArg && currentArg == "-net-join") {
			NetLockstep::SetJoinAddress(argValue[++i]);
		} else if (currentArg == "-net-teams" || currentArg == "-net-slot") {
			testRoster = true;
			(currentArg == "-net-teams" ? testTeams : testSlot) = lastArg ? "" : argValue[++i];
		} else if (currentArg == "-net-no-stats") {
			NetLockstep::SetStatsDisabled();
		} else if (!lastArg && currentArg == "-net-delay") {
			NetLockstep::SetInputDelay(std::atoll(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-force-resync") {
			NetLockstep::SetForcedResyncUpdate(std::atoll(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-force-desync") {
			NetLockstep::SetForcedDesyncUpdate(std::atoll(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-force-gold-desync") {
			NetLockstep::SetForcedGoldDesyncUpdate(std::atoll(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-force-fog-desync") {
			NetLockstep::SetForcedFogDesyncUpdate(std::atoll(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-attack") {
			NetLockstep::SetAttack(argValue[++i]);
		} else if (!lastArg && currentArg == "-net-loss") {
			NetLockstep::SetArtificialLoss(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-bandwidth") {
			NetLockstep::SetArtificialBandwidth(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-receive-buffer") {
			NetLockstep::SetReceiveBuffer(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-latency") {
			NetLockstep::SetArtificialLatency(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-jitter") {
			NetLockstep::SetArtificialJitter(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-hitch") {
			NetLockstep::SetArtificialHitch(std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-net-slow") {
			NetLockstep::SetArtificialSlowness(std::atoi(argValue[++i]));
		} else if (i + 3 < argCount && currentArg == "-net-spike") {
			long long fromUpdate = std::atoll(argValue[++i]);
			int extraMS = std::atoi(argValue[++i]);
			NetLockstep::SetArtificialSpike(fromUpdate, extraMS, std::atoi(argValue[++i]));
		} else if (!lastArg && currentArg == "-seed") {
			SetRNGSeedOffset(static_cast<uint32_t>(std::atoll(argValue[++i])));
		}
	}
	if (testRoster) {
		auto invalidRoster = [] {
			std::cerr << "Lockstep: specify -net-teams 1,2[,3[,4]] and a matching -net-slot 1 through 4.\n";
			std::exit(EXIT_FAILURE);
		};
		if (testTeams.size() < 3 || testTeams.size() > 7 || testTeams.size() % 2 == 0 || testSlot.size() != 1 || testSlot[0] < '1' || testSlot[0] > '4') {
			invalidRoster();
		}
		Teams teams{-1, -1, -1, -1};
		for (size_t i = 0; i < testTeams.size(); i += 2) {
			if ((i && testTeams[i - 1] != ',') || testTeams[i] < '1' || testTeams[i] > '4') {
				invalidRoster();
			}
			teams[i / 2] = testTeams[i] - '1';
		}
		NetLockstep::SetTestRoster(teams, testSlot[0] - '1');
	}
	NetLockstep::Connect();
}

/// <summary>
/// Command-line argument handling.
/// </summary>
/// <param name="argCount">Argument count.</param>
/// <param name="argValue">Argument values.</param>
void HandleMainArgs(int argCount, char** argValue) {
	// Discard the first argument because it's always the executable path/name
	argCount--;
	argValue++;
	if (argCount == 0) {
		return;
	}
	bool launchModeSet = false;
	bool singleModuleSet = false;

	for (int i = 0; i < argCount;) {
		std::string currentArg = argValue[i];
		bool lastArg = i + 1 == argCount;

		if (currentArg == "-cout") {
			System::EnableLoggingToCLI();
		}

		if (currentArg == "-ext-validate") {
			System::EnableExternalModuleValidationMode();
		}

		if (!lastArg && !singleModuleSet && currentArg == "-module") {
			std::string moduleToLoad = argValue[++i];
			if (moduleToLoad.find(System::GetModulePackageExtension()) == moduleToLoad.length() - System::GetModulePackageExtension().length()) {
				g_PresetMan.SetSingleModuleToLoad(moduleToLoad);
				singleModuleSet = true;
			}
		}
		if (!lastArg && currentArg == "-sim-updates") {
			s_SimUpdatesToQuitAfter = std::atoll(argValue[++i]);
		}
		if (currentArg == "-quit-when-over") {
			s_QuitWhenActivityOver = true;
		}
		if (currentArg == "-fog-of-war") {
			g_ActivityMan.SetFogOfWarToLaunch(true);
		}
		if (!launchModeSet) {
			if (!lastArg && currentArg == "-editor") {
				g_ActivityMan.SetEditorToLaunch(argValue[++i]);
				launchModeSet = true;
			} else if (!lastArg && currentArg == "-save") {
				g_ActivityMan.SetSaveGameToLaunch(argValue[++i]);
				launchModeSet = true;
			} else if (i + 3 < argCount && currentArg == "-activity") {
				g_ActivityMan.SetActivityToLaunch(argValue[i + 1], argValue[i + 2], argValue[i + 3]);
				i += 3;
				launchModeSet = true;
			}
		}
		++i;
	}
	if (launchModeSet) {
		g_SettingsMan.SetSkipIntro(true);
	}
}

/// <summary>
/// Polls the SDL event queue and passes events to be handled by the relevant managers.
/// </summary>
/// Plays a script of clicks, key presses and screen dumps, for trying the menus and taking pictures of them with no one at the machine.
/// The script is the file that CCCP_UI_SCRIPT names, with a command on each line: wait <ms>, waitfile <path>, waitlan <field> <value>, openendprompt, waitopengame (until the list of games has one with room), touch <path>, move <x> <y>, click <x> <y>, key <scancode>, modkey <scancode> <SDL modifier mask>, keydown <scancode>, keyup <scancode>, type <text>, typefile <path>, rel <dx> <dy>, wheel <steps>, button <button> <down>, shot <name>, lanstate <label>, quit. Positions are in game pixels.
static void RunUIScript() {
	static std::ifstream script;
	static bool opened = false;
	static Uint64 nextCommandTime = 0;
	static std::string fileWaitedFor;
	static bool openGameWaitedFor = false;
	static std::string lobbyField;
	static long long lobbyValue;
	static std::deque<std::pair<Uint64, SDL_Event>> events;
	if (!opened) {
		opened = true;
		if (const char* path = std::getenv("CCCP_UI_SCRIPT")) {
			script.open(path);
		}
	}
	Uint64 now = SDL_GetTicks();
	// A slow renderer can miss both mouse transitions if down and up
	// are delivered to the menu in the same frame.
	if (!events.empty() && events.front().first <= now) {
		SDL_PushEvent(&events.front().second);
		events.pop_front();
		return;
	}
	if (!fileWaitedFor.empty() && std::filesystem::exists(fileWaitedFor)) {
		fileWaitedFor.clear();
	}
	if (openGameWaitedFor && std::ranges::any_of(NetLobby::GetGames(), [](const NetLobby::Game& game) { return !game.Full; })) {
		openGameWaitedFor = false;
	}
	if (!lobbyField.empty()) {
		const auto& roster = NetLobby::GetRoster();
		const auto& setup = NetLobby::GetSetup();
		int assigned = 0;
		int participants = 0;
		for (int slot = 0; slot < 4; ++slot) {
			if (NetLockstep::IsParticipating(slot)) {
				participants |= 1 << slot;
			}
			if (setup.PlayerTeams[slot] >= 0) {
				assigned |= 1 << slot;
			}
		}
		if ((lobbyField == "hosting" && NetLobby::IsHosting() == lobbyValue) ||
		    (lobbyField == "joined" && NetLobby::IsJoined() == lobbyValue) ||
		    (lobbyField == "participants" && participants == lobbyValue) ||
		    (lobbyField == "returnprompt" && NetLockstep::IsActive() &&
		     g_FrameMan.GetScreenText(NetLockstep::GetLocalPlayer()).find("return to the lobby") != std::string::npos) ||
		    (lobbyField == "lobbychat" && NetLobby::ChatLines().size() == static_cast<size_t>(lobbyValue)) ||
		    (lobbyField == "chat" && NetLockstep::GetChatLines().size() == static_cast<size_t>(lobbyValue)) ||
		    (lobbyField == "active" && NetLockstep::IsActive() == lobbyValue) ||
		    (lobbyField == "device" && NetLobby::GetOwnDevice() == lobbyValue) ||
		    (lobbyField == "waiting" && NetLockstep::GetOverlayText().starts_with("Waiting for ") == bool(lobbyValue)) ||
		    (lobbyField == "paused" && NetLockstep::IsActive() &&
		     (lobbyValue ? NetLockstep::GetOverlayText().starts_with("PAUSED") : NetLockstep::GetOverlayText().empty())) ||
		    (lobbyField == "occupied" && roster.occupied == lobbyValue && NetLobby::HasPeer()) ||
		    (lobbyField == "assigned" && assigned == lobbyValue) ||
		    (lobbyField == "ready" && roster.ready == lobbyValue) ||
		    (lobbyField == "picking" && setup.Picking == lobbyValue) ||
		    (lobbyField == "cancelled" && NetLobby::WasCancelled() && !NetLockstep::IsActive() && (NetLobby::IsHosting() || NetLobby::IsJoined())) ||
		    (lobbyField == "tick" && NetLockstep::IsActive() && NetLockstep::GetSimUpdate() >= lobbyValue)) {
			lobbyField.clear();
		}
	}
	auto pressKey = [&](int scancode, SDL_Keymod modifiers = SDL_KMOD_NONE) {
		for (bool down: {true, false}) {
			SDL_Event event{};
			event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			event.key.windowID = SDL_GetWindowID(g_WindowMan.GetWindow());
			event.key.scancode = static_cast<SDL_Scancode>(scancode);
			event.key.mod = down ? modifiers : SDL_KMOD_NONE;
			event.key.key = SDL_GetKeyFromScancode(event.key.scancode, event.key.mod, false);
			event.key.down = down;
			events.emplace_back(now + (down ? 0 : 120), event);
			if (down && modifiers) {
				// Exercise auto-repeat and releasing the modifier before the key.
				event.key.repeat = true;
				events.emplace_back(now + 60, event);
			}
		}
		nextCommandTime = now + 300;
	};
	// A temporary connection wait dismisses destructive confirmations and
	// changes F10 to Leave. Retry only from the actual pause menu.
	static bool openingEndPrompt = false;
	if (openingEndPrompt) {
		if (!events.empty() || now < nextCommandTime) {
			return;
		}
		const auto overlay = NetLockstep::GetOverlayText();
		if (!overlay.starts_with("End this match for everyone?")) {
			if (overlay.starts_with("PAUSED")) {
				pressKey(SDL_SCANCODE_F10);
			}
			return;
		}
		openingEndPrompt = false;
	}
	while (script.is_open() && lobbyField.empty() && events.empty() && fileWaitedFor.empty() && !openGameWaitedFor && now >= nextCommandTime) {
		std::string command;
		if (!(script >> command)) {
			script.close();
			break;
		}
		Uint32 windowID = SDL_GetWindowID(g_WindowMan.GetWindow());
		auto addMouseEvent = [&](Uint32 type, float x, float y, Uint64 delay) {
			SDL_Event event{};
			event.type = type;
			if (type == SDL_EVENT_MOUSE_MOTION) {
				event.motion.windowID = windowID;
				event.motion.x = x * g_WindowMan.GetResMultiplier();
				event.motion.y = y * g_WindowMan.GetResMultiplier();
			} else {
				event.button.windowID = windowID;
				event.button.button = SDL_BUTTON_LEFT;
				event.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
				event.button.clicks = 1;
				event.button.x = x * g_WindowMan.GetResMultiplier();
				event.button.y = y * g_WindowMan.GetResMultiplier();
			}
			events.emplace_back(now + delay, event);
		};
		if (command == "wait") {
			Uint64 milliseconds = 0;
			script >> milliseconds;
			nextCommandTime = now + milliseconds;
		} else if (command == "waitfile") {
			script >> fileWaitedFor;
		} else if (command == "waitlan") {
			script >> lobbyField >> lobbyValue;
		} else if (command == "openendprompt") {
			openingEndPrompt = true;
			return;
		} else if (command == "testchatburst") {
			const bool first = NetLobby::SendChat("Burst");
			const bool second = NetLobby::SendChat("Too fast");
			std::cerr << "Lobby burst: " << first << " " << second << std::endl;
		} else if (command == "testguestrequests") {
			NetLockstep::TestGuestRequests();
		} else if (command == "waitopengame") {
			openGameWaitedFor = true;
		} else if (command == "touch") {
			std::string path;
			script >> path;
			std::ofstream(path) << "\n";
		} else if (command == "move" || command == "click") {
			float x = 0, y = 0;
			script >> x >> y;
			addMouseEvent(SDL_EVENT_MOUSE_MOTION, x, y, 0);
			if (command == "click") {
				addMouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y, 120);
				addMouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, x, y, 240);
			}
			nextCommandTime = now + 400;
		} else if (command == "key" || command == "modkey") {
			int scancode = 0;
			script >> scancode;
			int modifiers = 0;
			if (command == "modkey") {
				script >> modifiers;
			}
			pressKey(scancode, static_cast<SDL_Keymod>(modifiers));
		} else if (command == "keydown" || command == "keyup") {
			int scancode = 0;
			script >> scancode;
			SDL_Event event{};
			event.type = command == "keydown" ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
			event.key.windowID = windowID;
			event.key.scancode = static_cast<SDL_Scancode>(scancode);
			event.key.key = SDL_GetKeyFromScancode(event.key.scancode, SDL_KMOD_NONE, false);
			event.key.down = command == "keydown";
			events.emplace_back(now, event);
		} else if (command == "type" || command == "typefile") {
			// Typed text: the rest of the line, or the first line of a file.
			std::string text;
			std::getline(script >> std::ws, text);
			if (command == "typefile") {
				std::ifstream file(text);
				std::getline(file, text);
			}
			static std::deque<std::string> typed; // The event only points at its text.
			SDL_Event event{};
			event.type = SDL_EVENT_TEXT_INPUT;
			event.text.windowID = windowID;
			event.text.text = typed.emplace_back(text).c_str();
			events.emplace_back(now, event);
			nextCommandTime = now + 300;
		} else if (command == "wheel") {
			SDL_Event event{};
			event.type = SDL_EVENT_MOUSE_WHEEL;
			event.wheel.windowID = windowID;
			script >> event.wheel.y;
			events.emplace_back(now, event);
		} else if (command == "rel") {
			// The mouse moving by some amount, which is how it is read while playing.
			SDL_Event event{};
			event.type = SDL_EVENT_MOUSE_MOTION;
			event.motion.windowID = windowID;
			script >> event.motion.xrel >> event.motion.yrel;
			events.emplace_back(now, event);
		} else if (command == "button") {
			int button = 0, down = 0;
			script >> button >> down;
			SDL_Event event{};
			event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
			event.button.windowID = windowID;
			event.button.button = static_cast<Uint8>(button);
			event.button.down = down != 0;
			events.emplace_back(now, event);
		} else if (command == "lanstate") {
			std::string label;
			script >> label;
			const auto& setup = NetLobby::GetSetup();
			const auto& roster = NetLobby::GetRoster();
			std::string teams, names, listed;
			for (int slot = 0; slot < 4; ++slot) {
				teams += setup.PlayerTeams[slot] < 0 ? "-" : std::to_string(setup.PlayerTeams[slot]);
				names += (slot ? "," : "") + roster.GetPlayer(slot).name;
			}
			if (!NetLobby::GetGames().empty()) {
				const auto& game = NetLobby::GetGames().front();
				listed = std::to_string(game.Occupied) + "/" + std::to_string(game.Capacity);
			}
			const bool active = NetLockstep::IsActive();
			const int local = active ? NetLockstep::GetLocalPlayer() : NetLobby::GetLocalPlayer();
			const auto* game = active ? dynamic_cast<const GameActivity*>(g_ActivityMan.GetActivity()) : nullptr;
			int cpus = game ? 0 : setup.CPUs;
			for (int team = 0; game && team < 4; ++team) {
				if (game->TeamIsCPU(team)) {
					cpus |= 1 << team;
				}
			}
			const int view = active && g_ActivityMan.GetActivity() ? g_ActivityMan.GetActivity()->ScreenOfPlayer(local) : -1;
			std::string overlay = NetLockstep::GetOverlayText();
			std::replace(overlay.begin(), overlay.end(), '\n', ' ');
			std::string chat;
			for (const std::string& line: active ? NetLockstep::GetChatLines() : NetLobby::ChatLines()) {
				chat += (chat.empty() ? "" : " | ") + line;
			}
			std::cerr << "LAN check\t" << label << '\t' << NetLobby::IsHosting() << '\t' << NetLobby::IsJoined() << '\t' << NetLobby::HasPeer()
			          << '\t' << setup.ScenePreset << '\t' << setup.PlayerTeams[0] << '\t' << setup.PlayerTeams[1] << '\t' << NetLobby::IsReady()
			          << '\t' << NetLobby::GetOwnControlsName() << '\t' << NetLockstep::IsActive() << '\t' << overlay << '\t' << NetLockstep::GetLastGameEnding() << '\t'
			          << g_UInputMan.GetControlScheme(NetLockstep::IsActive() ? NetLockstep::GetLocalPlayer() : 0)->GetKeyMapping(InputElements::INPUT_FIRE) << '\t'
			          << NetLobby::IsOnline() << '\t' << NetLobby::IsRelayed() << '\t' << NetLobby::GetHostedCode() << '\t' << NetLobby::GetServerStatus() << '\t' << chat << '\t' << setup.Picking
			          << '\t' << NetLobby::GetHostingText() << '\t' << NetLobby::GetError()
			          << '\t' << local + 1 << '\t' << int(roster.occupied) << '\t' << names << '\t' << teams << '\t' << cpus
			          << '\t' << roster.revision << '\t' << int(roster.ready) << '\t' << (NetLobby::IsRelayed() ? "relay" : NetLobby::IsOnline() ? "direct" : "LAN")
			          << '\t' << (active ? "playing" : NetLobby::WasCancelled() ? "cancelled" : NetLobby::IsStarting() ? "preparing" : "lobby")
			          << '\t' << listed << '\t' << NetLobby::GetMatchID() << '\t' << (active ? NetLockstep::GetSimUpdate() : 0)
			          << '\t' << view << '\t' << setup.ActivityPreset << '\t' << NetLobby::GetDisagreement() << '\t' << NetLockstep::MaxWireBytes()
			          << '\t' << g_WindowMan.IsFullscreen() << '\t' << g_ConsoleMan.IsEnabled() << '\t' << g_ConsoleMan.IsMultiplayerNoticeVisible() << std::endl;
		} else if (command == "shot") {
			std::string name;
			script >> name;
			g_FrameMan.SaveScreenToPNG(name.c_str());
			nextCommandTime = now + 300;
		} else if (command == "quit") {
			System::SetQuit(true);
		}
	}
}

void PollSDLEvents() {
	RunUIScript();
	SDL_Event sdlEvent;
	while (SDL_PollEvent(&sdlEvent)) {
		switch (sdlEvent.type) {
			case SDL_EVENT_QUIT :
				System::SetQuit(true);
				return;
			case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
				System::SetQuit(true);
				return;
			case SDL_EVENT_KEY_UP :
			case SDL_EVENT_KEY_DOWN :
			case SDL_EVENT_TEXT_INPUT :
			case SDL_EVENT_MOUSE_MOTION :
			case SDL_EVENT_MOUSE_BUTTON_UP :
			case SDL_EVENT_MOUSE_BUTTON_DOWN :
			case SDL_EVENT_MOUSE_WHEEL :
			case SDL_EVENT_GAMEPAD_AXIS_MOTION :
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN :
			case SDL_EVENT_GAMEPAD_BUTTON_UP :
			case SDL_EVENT_JOYSTICK_AXIS_MOTION :
			case SDL_EVENT_JOYSTICK_BUTTON_DOWN :
			case SDL_EVENT_JOYSTICK_BUTTON_UP :
			case SDL_EVENT_JOYSTICK_ADDED :
			case SDL_EVENT_JOYSTICK_REMOVED :
				// The recorded input stands in for the real devices while replaying.
				if (!InputRecorder::IsReplaying()) {
					g_UInputMan.HandleLocalInputEvent(sdlEvent);
				}
				break;
			default:
				break;
		}
		ImGui_ImplSDL3_ProcessEvent(&sdlEvent);
		if (sdlEvent.type >= SDL_EVENT_WINDOW_FIRST && sdlEvent.type <= SDL_EVENT_WINDOW_LAST) {
			g_WindowMan.QueueWindowEvent(sdlEvent);
		}
	}
}

/// <summary>
/// Game menus loop.
/// </summary>
void RunMenuLoop() {
	// There's no one to use the menus when headless, so ending up here means there's nothing left to do.
	if (System::IsInHeadlessMode()) {
		System::SetQuit();
		return;
	}

	g_MenuMan.SetIsInMenuScreen(true);
	g_UInputMan.DisableKeys(false);
	g_UInputMan.TrapMousePos(false);

	while (!System::IsSetToQuit()) {
		g_WindowMan.ClearBackbuffer();
		PollSDLEvents();

		g_WindowMan.Update();

		g_UInputMan.Update();
		g_TimerMan.Update();
		g_TimerMan.UpdateSim();
		g_AudioMan.Update();
		g_MusicMan.Update();

		if (g_WindowMan.ResolutionChanged()) {
			g_MenuMan.Reinitialize();
			g_ConsoleMan.Destroy();
			g_ConsoleMan.Initialize();
			g_LoadingScreen.CreateLoadingSplash();
			g_WindowMan.CompleteResolutionChange();
		}

		if (g_MenuMan.Update()) {
			g_UInputMan.EndFrame();
			break;
		}

		g_ConsoleMan.Update();

		g_UInputMan.EndFrame();
		g_WindowMan.GetScreenBuffer()->Begin();
		g_MenuMan.Draw();
		g_ConsoleMan.Draw(g_FrameMan.GetBackBuffer32());
		g_WindowMan.GetScreenBuffer()->End();
		g_WindowMan.UploadFrame();
	}

	g_MenuMan.SetIsInMenuScreen(false);
}

/// <summary>
/// Game simulation loop.
/// </summary>
void RunGameLoop() {
	if (System::IsSetToQuit()) {
		return;
	}
	// Waiting for the other machine of a lockstep game happens in the middle of a simulation update, and the window has to stay alive and say so meanwhile.
	NetLockstep::SetWaitCallback([]() {
		PollSDLEvents();
		if (!System::IsInHeadlessMode()) {
			g_WindowMan.Update();
			g_WindowMan.ClearBackbuffer();
			g_FrameMan.Draw();
			g_WindowMan.DrawPostProcessBuffer();
			g_WindowMan.UploadFrame();
		}
	});
	g_TimerMan.PauseSim(false);

	if (g_ActivityMan.ActivitySetToRestart()) {
		g_LoadingScreen.DrawLoadingSplash();
		g_WindowMan.UploadFrame();
		if (!g_ActivityMan.RestartActivity()) {
			// This doesn't work.
			// Somewhat related to https://github.com/cortex-command-community/Cortex-Command-Community-Project-Source/issues/472
			// Deal with later.
			// g_MenuMan.GetTitleScreen()->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeIn);
		}
	}

	long long updateStartTime = 0;
	long long updateTotalTime = 0;
	long long updateEndAndDrawStartTime = 0;
	long long drawStartTime = 0;
	long long drawTotalTime = 0;

	// In a lockstep game this machine's player's buy menu goes by the input as it comes in, ahead of the simulation.
	auto updateLocalBuyMenu = []() {
		if (GameActivity* gameActivity = NetLockstep::IsActive() ? dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity()) : nullptr) {
			gameActivity->UpdateLocalBuyMenu();
		}
	};

	while (!System::IsSetToQuit()) {
		bool serverUpdated = false;
		updateStartTime = g_TimerMan.GetAbsoluteTime();

		PollSDLEvents();
		updateLocalBuyMenu();
		g_WindowMan.Update();
		// Nothing gets drawn to the backbuffer when headless, so there's nothing to clear from it either.
		if (!System::IsInHeadlessMode()) {
			g_WindowMan.ClearBackbuffer();
		}

		g_TimerMan.Update();

		// Simulation update, as many times as the fixed update step allows in the span since last frame draw.
		while (g_TimerMan.TimeForSimUpdate()) {
			ZoneScopedN("Simulation Update");
			auto simUpdateStart = std::chrono::steady_clock::now();

			serverUpdated = false;

			g_PerformanceMan.NewPerformanceSample();
			g_PerformanceMan.UpdateMSPSU();
			// A paused lockstep game keeps taking its turns, which is how the machines hear of it being resumed, but its world and its clock stand still.
			bool lockstepWasPaused = NetLockstep::IsPaused();
			if (lockstepWasPaused) {
				g_TimerMan.SkipSimUpdate();
			} else {
				g_TimerMan.UpdateSim();
			}

			g_PerformanceMan.StartPerformanceMeasurement(PerformanceMan::SimTotal);

			g_LuaMan.Update();

			InputRecorder::BeginSimUpdate();
			const bool wasPlaying = NetLockstep::IsActive();
			NetLockstep::BeginSimUpdate();
			// A failed wait has no committed frame. Don't run the activity once more on stale input.
			if (wasPlaying && (!NetLockstep::IsActive() || System::IsSetToQuit())) {
				g_PerformanceMan.StopPerformanceMeasurement(PerformanceMan::SimTotal);
				g_UInputMan.EndFrame();
				break;
			}
			Fuzzing::BeginSimUpdate();
			updateLocalBuyMenu();
			if (!lockstepWasPaused && !NetLockstep::IsPaused()) {
				g_UInputMan.Update();

				g_FrameMan.Update();

				g_MovableMan.CompleteQueuedMOIDDrawings();

				g_ConsoleMan.Update();
				g_ActivityMan.Update();
				// The activity's scripts run between the lockstep hash and the first step MovableMan checks.
				DeterminismCheckSimState("Activity updated");

				if (g_SceneMan.GetScene()) {
					g_SceneMan.GetScene()->Update();
				}

				g_LuaMan.ClearScriptTimings();
				g_MovableMan.Update();
				g_PerformanceMan.UpdateSortedScriptTimings(g_LuaMan.GetScriptTimings());

				g_AudioMan.Update();
				g_MusicMan.Update();

				// The MOIDs are still being redrawn in the background, and these scripts could go by them.
				g_MovableMan.CompleteQueuedMOIDDrawings();
				g_ActivityMan.LateUpdateGlobalScripts();

				// This is to support hot reloading entities in SceneEditorGUI. It's a bit hacky to put it in Main like this, but PresetMan has no update in which to clear the value, and I didn't want to set up a listener for the job.
				// It's in this spot to allow it to be set by UInputMan update and ConsoleMan update, and read from ActivityMan update.
				g_PresetMan.ClearReloadEntityPresetCalledThisUpdate();
			}

			g_PerformanceMan.StopPerformanceMeasurement(PerformanceMan::SimTotal);
			g_UInputMan.EndFrame();
			const double workMS = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - simUpdateStart).count() - NetLockstep::GetLastUpdateWaitSeconds() * 1000.0;
			g_TimerMan.NoteSimUpdateWork(workMS);
			static const bool benchmark = std::getenv("CCCP_NET_TEST_BENCHMARK") != nullptr;
			if (benchmark && wasPlaying) {
				static bool first = true;
				if (first) {
					std::cerr << "Benchmark startup " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_BenchmarkStart).count() << '\n';
					first = false;
				} else {
					std::cerr << "Benchmark work " << workMS << '\n';
				}
			}

			if (s_SimUpdatesToQuitAfter >= 0 && g_TimerMan.GetSimUpdateCount() >= s_SimUpdatesToQuitAfter) {
				System::SetQuit();
				break;
			}
			if (InputRecorder::ReplayIsOver()) {
				System::SetQuit();
				break;
			}
			if (s_QuitWhenActivityOver && g_ActivityMan.GetActivity() && g_ActivityMan.GetActivity()->IsOver()) {
				System::SetQuit();
				break;
			}

			if (!g_ActivityMan.IsInActivity()) {
				g_TimerMan.PauseSim(true);

				if (!g_ActivityMan.ActivitySetToRestart()) {
					g_MenuMan.HandleTransitionIntoMenuLoop();
					RunMenuLoop();
				}
			}
			if (g_ActivityMan.ActivitySetToRestart()) {
				g_LoadingScreen.DrawLoadingSplash();
				g_WindowMan.UploadFrame();
				if (!g_ActivityMan.RestartActivity()) {
					break;
				}
			}
			if (g_ActivityMan.ActivitySetToResume()) {
				g_ActivityMan.ResumeActivity();
				g_PerformanceMan.ResetSimUpdateTimer();
				updateStartTime = g_TimerMan.GetAbsoluteTime();
			}
		}

		updateEndAndDrawStartTime = g_TimerMan.GetAbsoluteTime();
		updateTotalTime = updateEndAndDrawStartTime - updateStartTime;
		drawStartTime = updateEndAndDrawStartTime;

		if (!System::IsInHeadlessMode()) {
			auto frameDrawStart = std::chrono::steady_clock::now();
			g_FrameMan.Draw();
			g_WindowMan.DrawPostProcessBuffer();
			auto frameShowStart = std::chrono::steady_clock::now();
			g_WindowMan.UploadFrame();
			g_TimerMan.GetSpeedStats().NoteFrame(std::chrono::duration<double, std::milli>(frameShowStart - frameDrawStart).count(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frameShowStart).count());
		} else if (System::IsInRealTimeMode() && !g_TimerMan.TimeForSimUpdate()) {
			// Without a window to wait on, a run that keeps to real time spins until the next update. Sleeping instead lets macOS wake it late, which makes for waits that a player's machine wouldn't have.
			std::this_thread::yield();
		}

		drawTotalTime = g_TimerMan.GetAbsoluteTime() - drawStartTime;
		g_PerformanceMan.UpdateMSPF(updateTotalTime, drawTotalTime);
	}
}

/// <summary>
/// Self-invoking lambda that installs exception handlers before Main is executed.
/// </summary>
static const bool RTESetExceptionHandlers = []() {
	RTEError::SetExceptionHandlers();
	return true;
}();

/// <summary>
/// Implementation of the main function.
/// </summary>
int main(int argc, char** argv) {
	s_BenchmarkStart = std::chrono::steady_clock::now();
#if defined(_MSC_VER) && defined(_M_X64)
	// Windows' sine, cosine and the like take another way on processors with FMA3, which rounds differently. Two machines playing in lockstep have to get the same numbers.
	_set_FMA3_enable(0);
#endif
	install_allegro(SYSTEM_NONE, &errno, std::atexit);
	loadpng_init();

	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD );

	SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");
	SDL_SetHint("SDL_ALLOW_TOPMOST", "0");
	SDL_HideCursor();

	if (std::filesystem::exists("Base.rte/gamecontrollerdb.txt")) {
		SDL_AddGamepadMappingsFromFile("Base.rte/gamecontrollerdb.txt");
	}

#ifdef WIN32
	// Stops framespiking from our child threads being sat on for too long
	// TODO: use a better thread system that'll do what we want ASAP instead of letting the OS schedule all over us
	// Disabled for now because windows is great and this means when the game lags out it freezes the entire computer. Which we wouldn't expect with anything but REALTIME priority.
	// Because apparently high priority class is preferred over "processing mouse input"?!
	// SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#endif // WIN32

	// argv[0] actually unreliable for exe path and name, because of course, why would it be, why would anything be simple and make sense.
	// Just use it anyway until some dumb edge case pops up and it becomes a problem.
	System::Initialize(argv[0]);

	HandleEarlyMainArgs(argc, argv);

	// This comes after the early arguments because the seed can be set by them, and before the managers because the Lua states get their seeds from it.
	SeedRNG();

	InitializeManagers();

	HandleMainArgs(argc, argv);

	g_PresetMan.LoadAllDataModules();

	// The security checks need the data modules, and run instead of the game.
	if (SecurityCheck::IsRequested()) {
		std::exit(SecurityCheck::Run() ? 0 : 1);
	}
	// So does fuzzing, except for the targets that need a game, which starts as usual.
	if (Fuzzing::IsRequested()) {
		if (int exitCode = Fuzzing::RunAfterDataLoad(); exitCode >= 0) {
			std::exit(exitCode);
		}
	}

	if (!System::IsInExternalModuleValidationMode()) {
		// Load the different input device icons. This can't be done during UInputMan::Create() because the icon presets don't exist so we need to do this after modules are loaded.
		g_UInputMan.LoadDeviceIcons();

		if (g_ConsoleMan.LoadWarningsExist()) {
			g_ConsoleMan.PrintString("WARNING: Encountered non-fatal errors during module loading!\nSee \"LogLoadingWarning.txt\" for information.");
			g_ConsoleMan.SaveLoadWarningLog("LogLoadingWarning.txt");
			// Open the console so the user is aware there are loading warnings.
			g_ConsoleMan.SetEnabled(true);
		} else {
			// Delete an existing log if there are no warnings so there's less junk in the root folder.
			if (std::filesystem::exists(System::GetWorkingDirectory() + "LogLoadingWarning.txt")) {
				std::remove("LogLoadingWarning.txt");
			}
		}

		if (!g_ActivityMan.Initialize()) {
			RunMenuLoop();
		}

		RunGameLoop();
	}

	g_ThreadMan.GetPriorityThreadPool().wait_for_tasks();
	g_ThreadMan.GetBackgroundThreadPool().wait_for_tasks();

	DeterminismChecker::Stop();
	InputRecorder::Stop();
	NetLockstep::Stop();
	// Remove online listings and finish the LAN host log before the console shuts down.
	if (NetLobby::IsOnline() || NetLobby::IsHosting()) {
		NetLobby::Leave();
	}

	DestroyManagers();

	allegro_exit();
	SDL_Quit();

	return (DeterminismChecker::HasDiverged() || NetLockstep::HasDesynced()) ? EXIT_FAILURE : EXIT_SUCCESS;
}

#ifdef _WIN32
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) { return main(__argc, __argv); }
#endif
