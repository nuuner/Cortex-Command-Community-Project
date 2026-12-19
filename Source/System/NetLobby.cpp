#include "NetLobby.h"

#include "ActivityMan.h"
#include "GameActivity.h"
#include "GUISound.h"
#include "InputScheme.h"
#include "LuaMan.h"
#include "UInputMan.h"
#include "NetLockstep.h"
#include "NetRules.h"
#include "NetRoster.h"
#include "NetLinks.h"
#include <bit>
#include <charconv>
#include "PresetMan.h"
#include "Scene.h"
#include "SceneMan.h"
#include "DataModule.h"
#include "ConsoleMan.h"
#include "Fuzzing.h"
#include "NetFragments.h"
#include "GameVersion.h"
#include "MovableMan.h"
#include "SettingsMan.h"
#include "TimerMan.h"
#include "WindowMan.h"
#include "DeterminismChecker.h"
#include "Reader.h"
#include "System.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <utility>

#include "NetLobbyServer.h"
#include "NetMesh.h"
#include "NetRoutes.h"
#include "NetSocket.h"

using namespace RTE;

NetLobby::State NetLobby::s_State = NetLobby::State::Idle;
std::vector<NetLobby::Game> NetLobby::s_Games;
NetLobby::Setup NetLobby::s_Setup;
bool NetLobby::s_HasPeer = false;
std::string NetLobby::s_PeerName;
bool NetLobby::s_Ready = false;
std::string NetLobby::s_ChangeSinceReady;
bool NetLobby::s_Starting = false;
bool NetLobby::s_GameIsToStart = false;
std::string NetLobby::s_Error;

namespace {
	using Clock = std::chrono::steady_clock;

	const std::string c_CheckingModFilesLine = "checking mod files"; //!< The agreement line that says this machine's mods aren't hashed yet. Doesn't start with "mod ", which the match report takes for a mod.
	struct ModFiles {
		uint64_t hash = 0;
		std::vector<std::pair<std::string, uint64_t>> prefixes; // Running hash after each file, in name order.
	};
	std::shared_future<std::map<std::string, ModFiles>> s_ModFileHashes; //!< A hash of each mod's files by its file name, made in the background the first time the lobby is used. Mods don't change while the game runs.

	/// Gets a path as UTF-8 with forward slashes. On Windows, string() converts to the ANSI code page and throws on names that it can't hold.
	std::string Utf8Path(const std::filesystem::path& path) {
		std::u8string text = path.generic_u8string();
		return std::string(text.begin(), text.end());
	}

	// DataModule already validated this declaration. Only normalize the exact version it read.
	void NormalizeSupportedVersion(std::string& content, std::string_view version) {
		constexpr std::string_view key = "\tSupportedGameVersion";
		for (size_t pos = content.find(key); pos != std::string::npos; pos = content.find(key, pos + key.size())) {
			if (pos && content[pos - 1] != '\n') {
				continue;
			}
			const auto end = content.find('\n', pos);
			auto line = std::string_view(content).substr(pos, end - pos);
			line = line.substr(0, line.find("//"));
			const auto equals = line.find_first_not_of(' ', key.size());
			if (equals == line.npos || line[equals] != '=') {
				continue;
			}
			const auto start = line.find_first_not_of(' ', equals + 1);
			if (start != line.npos && line.substr(start, line.find_last_not_of(' ') - start + 1) == version) {
				content.erase(pos + key.size(), line.size() - key.size());
				return;
			}
		}
	}

	/// Hashes the files of a mod that decide how its things play out: the INI that the game loaded from it, and its Lua and images. Not sounds or documents, which may differ, nor INI that the mod didn't load, like settings that its scripts write. Line endings don't count, so a Windows checkout with CRLF still matches.
	/// @param folder The mod's folder, from the working directory.
	/// @param filesRead The files that the game read, from the working directory with forward slashes, as Reader::GetModuleFilesRead gives them. Those outside the folder are left out.
	/// @return The hash and the checkpoints used to locate a difference.
	ModFiles HashModFiles(const std::string& folder, const std::set<std::string>& filesRead, std::string_view supportedVersion = {}) {
		struct File {
			std::string Name; //!< Path in the mod, which goes into the hash.
			std::filesystem::path Path;
			bool IsText;
			bool operator<(const File& other) const { return Name < other.Name; }
		};
		std::vector<File> files;
		const std::string prefix = folder + "/";
		for (const std::string& fileRead: filesRead) {
			// The path is as an INI wrote it, so the mod's folder name can be in another case.
			if (fileRead.size() > prefix.size() && StringsEqualCaseInsensitive(std::string_view(fileRead).substr(0, prefix.size()), prefix)) {
				files.push_back({fileRead.substr(prefix.size()), std::filesystem::path(fileRead), true});
			}
		}
		std::error_code error;
		for (auto entry = std::filesystem::recursive_directory_iterator(folder, error); !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
			// Hidden files and the __MACOSX folder that a zip made on a Mac brings along aren't the mod's own.
			std::string name = Utf8Path(entry->path().filename());
			if (name.starts_with('.') || name == "__MACOSX") {
				entry.disable_recursion_pending();
				continue;
			}
			std::string extension = Utf8Path(entry->path().extension());
			bool isLua = StringsEqualCaseInsensitive(extension, ".lua");
			if ((isLua || StringsEqualCaseInsensitive(extension, ".png") || StringsEqualCaseInsensitive(extension, ".bmp")) && entry->is_regular_file(error)) {
				files.push_back({Utf8Path(entry->path().lexically_relative(folder)), entry->path(), isLua});
			}
		}
		std::sort(files.begin(), files.end());
		StateHasher hasher;
		ModFiles result;
		for (File& file: files) {
			hasher.AddBytes(file.Name.c_str(), file.Name.size() + 1);
			std::ifstream stream(file.Path, std::ios::binary);
			std::string content{std::istreambuf_iterator<char>(stream), {}};
			if (file.IsText) {
				std::erase(content, '\r');
				if (!supportedVersion.empty() && (StringsEqualCaseInsensitive(file.Name, "Index.ini") || StringsEqualCaseInsensitive(file.Name, "MergedIndex.ini"))) {
					NormalizeSupportedVersion(content, supportedVersion);
				}
			}
			hasher.AddBytes(content.data(), content.size());
			result.prefixes.emplace_back(std::move(file.Name), hasher.GetHash());
		}
		result.hash = hasher.GetHash();
		return result;
	}

	/// Starts hashing the files of every mod that is loaded, in the background, unless that has started already.
	void StartHashingModFiles() {
		if (s_ModFileHashes.valid()) {
			return;
		}
		// The folders are found here, since PresetMan isn't to be used from another thread.
		std::vector<std::tuple<std::string, std::string, std::string>> mods;
		for (int module = 0; module < g_PresetMan.GetTotalModuleCount(); ++module) {
			const DataModule* dataModule = g_PresetMan.GetDataModule(module);
			if (dataModule && !dataModule->IsUserdata()) {
				mods.emplace_back(dataModule->GetFileName(), g_PresetMan.GetFullModulePath(dataModule->GetFileName()), dataModule->GetSupportedGameVersion());
			}
		}
		// Not on the background thread pool: starting any Activity waits for that pool's tasks, and would wait for this.
		s_ModFileHashes = std::async(std::launch::async, [mods = std::move(mods), filesRead = Reader::GetModuleFilesRead()] {
			std::map<std::string, ModFiles> hashes;
			for (const auto& [fileName, folder, version]: mods) {
				try {
					hashes[fileName] = HashModFiles(folder, filesRead, version);
				} catch (const std::exception&) {
					// A mod that can't be read counts as one the other machine doesn't have the same of, rather than ending the game.
					hashes[fileName] = {};
				}
			}
			return hashes;
		}).share();
	}

	const char* const s_TestLobbyPort = std::getenv("CCCP_LAN_TEST_PORT");
	const uint16_t c_AnnouncePort = s_TestLobbyPort ? static_cast<uint16_t>(std::atoi(s_TestLobbyPort)) : 47530; //!< The port that hosted games are announced on.
	constexpr std::string_view c_AnnounceMark = "CCCPLAN1"; //!< What an announcement starts with. The number is for telling apart ones that newer versions may come to make differently.
	constexpr auto c_AnnounceInterval = std::chrono::milliseconds(1000); //!< How often a hosted game is announced.
	constexpr auto c_SendInterval = std::chrono::milliseconds(200); //!< How often the machines of a lobby tell each other how things are. Everything gets repeated rather than confirmed, so lost messages don't matter.
	constexpr auto c_Timeout = std::chrono::seconds(3); //!< How long a game or the other machine can go without being heard from before it is taken to be gone.
	constexpr auto c_StartTimeout = std::chrono::seconds(120); //!< How long the machine that joined can go without being heard from while the game starts, which covers it loading the game.

	int s_AnnounceSocket = -1; //!< The socket that announcements are listened for on when browsing, or sent from when hosting.
	int s_GameSocket = -1; //!< The socket that the lobby talks over, and that the game then gets played over.
	int s_GamePort = 0; //!< The port that the hosted game is on.
	uint64_t s_LANID = 0;
	std::vector<NetRoutes::Candidate> s_LANPaths;
	constexpr size_t c_MaxLANPaths = 4; //!< Bound probe traffic even if more interfaces announce the same lobby.
	Clock::time_point s_LastSend; //!< When the other machine was last told how things are.
	Clock::time_point s_LastAnnouncement; //!< When the hosted game was last announced.
	int s_LANRequestsSent = 0;
	int s_LANProbesSent = 0;
	struct {
		uint64_t probes, requests, replies, sendFailures;
	} s_LANHostStats{};

	std::vector<std::string> SplitLines(const std::string& text) {
		std::vector<std::string> lines;
		std::istringstream stream(text);
		for (std::string line; std::getline(stream, line);) {
			lines.push_back(line);
		}
		return lines;
	}

	using Channel = NetLinks::Channel;
	NetRoster s_Roster;
	std::vector<std::string> s_LobbyChat;
	size_t s_ChatCount = 0;
	constexpr auto c_ChatInterval = std::chrono::milliseconds(300);
	std::array<Clock::time_point, 4> s_LastChat{};
	bool s_AwaitingChatEcho = false;
	std::optional<NetLinks> s_Links; // Owns s_GameSocket from admission through handoff.
	int s_LocalPlayer = 0;
	uint64_t s_JoinNonce = 0;

	template <typename T> bool ReadNumber(std::string_view text, T& value) {
		const auto end = text.data() + text.size();
		const auto parsed = std::from_chars(text.data(), end, value);
		return parsed.ec == std::errc{} && parsed.ptr == end;
	}

	// After a copy mismatch, narrow down the first differing file with at most
	// 32 running hashes per round. Only the final relative name crosses the link.
	struct ModCheck {
		std::string mod, incoming, detail;
		const ModFiles* files = nullptr;
		size_t first = 0, end = 0;
		bool started = false, waiting = false, done = false;

		static bool ValidPath(std::string_view path) {
			return path.size() <= 512 && !path.starts_with('/') && path.find("../") == path.npos &&
			       path.find_first_of(":\\") == path.npos && std::ranges::none_of(path, [](unsigned char c) { return c < 32 || c == 127; });
		}

		size_t Step() const { return (end - first + 31) / 32; }

		std::string Header() const {
			return "modcheck\n" + mod + "\n" + (!started ? "count" : std::format("{} {}", first, end)) + "\n";
		}

		std::string Message() const {
			const auto& list = files->prefixes;
			auto text = Header();
			if (!started) {
				return text + std::to_string(list.size());
			}
			if (first == end) {
				if (first == list.size()) {
					return text;
				}
				const auto& path = list[first].first;
				return ValidPath(path) ? text + path : "";
			}
			for (size_t i = first; i < end; i += Step()) {
				text += std::to_string(list[std::min(i + Step(), end) - 1].second) + "\n";
			}
			return text;
		}

		void Compare(std::string_view message, const std::string& peer) {
			message.remove_prefix(Header().size());
			waiting = false;
			done = true; // A malformed reply stops the comparison and never clears the mismatch.
			const auto& list = files->prefixes;
			const auto label = mod.substr(0, 40) + "/";
			if (!started) {
				size_t count;
				if (!ReadNumber(message, count)) {
					return;
				}
				started = true;
				end = std::min(count, list.size());
				done = false;
			} else if (first == end) {
				const std::string_view own = first < list.size() ? std::string_view(list[first].first) : "";
				if (!ValidPath(message)) {
					return;
				}
				const bool ours = message.empty() || (!own.empty() && own < message);
				const auto path = ours ? own : message;
				if (path.empty()) {
					return;
				}
				const auto shown = path.size() <= 76 ? label + std::string(path) : label + "..." + std::string(path.substr(path.size() - 73));
				if (own == message) {
					detail = std::format("{} differs from {}'s copy.", shown, peer);
				} else {
					detail = std::format("{} {}.", ours ? peer + " is missing" : "You are missing", shown);
				}
			} else {
				const auto step = Step();
				while (first < end) {
					const auto next = std::min(first + step, end);
					const auto newline = message.find('\n');
					uint64_t hash;
					if (newline == message.npos || !ReadNumber(message.substr(0, newline), hash)) {
						return;
					}
					if (hash != list[next - 1].second) {
						end = step == 1 ? first : next;
						break;
					}
					first = next;
					message.remove_prefix(newline + 1);
				}
				done = false;
			}
		}

		void Update(NetLinks& links, int slot, const std::string& peer) {
			const bool host = slot != 0;
			if (done || ((host || waiting) && incoming.empty())) {
				return;
			}
			if (!incoming.empty() && (!incoming.starts_with(Header()) || (!host && !waiting))) {
				done = true;
				return;
			}
			if (!host && waiting) {
				Compare(incoming, peer);
				incoming.clear();
				if (done) {
					return;
				}
			}
			const auto message = Message();
			if (message.empty() || message.size() > NetFragments::c_LinkPieceBytes) {
				done = true;
			} else if (links.Send(slot, message, Channel::Control)) {
				if (host) {
					Compare(incoming, peer);
					incoming.clear();
				} else {
					waiting = true;
				}
			}
		}
	};

	struct Guest {
		sockaddr_in address{};
		uint64_t nonce = 0;
		std::string token;
		bool relayed = false;
		bool slotReplySent = false;
		Clock::time_point admitted{};
		uint64_t pendingRevision = 0; //!< First refresh containing this reservation, cleared on confirmation.
		ModCheck check;
		std::string agreement;
		std::string sent;
	};
	std::array<Guest, 4> s_Guests;
	struct Revoked {
		uint64_t nonce;
		std::string token;
		Clock::time_point time;
		bool full;
	};
	std::vector<Revoked> s_Revoked;
	std::string s_HostAgreement;
	std::string s_LastIdentity;
	Mask s_Confirmed = 0;
	Clock::time_point s_PreparingSince{};
	bool s_Cancelled = false;
	Clock::time_point s_ReturnedAt{};
	bool s_Returning = false;

	uint64_t NewID() {
		std::random_device device;
		return std::uniform_int_distribution<uint64_t>(1)(device);
	}

	const GameActivity* ActivityFor(const NetLobby::Setup& setup) {
		return dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset(setup.ActivityClass, setup.ActivityPreset));
	}

	bool AcceptsVersion(int version) {
		return version == NetLobby::c_SimVersion;
	}

	using SceneHash = std::optional<uint64_t>;
	using Source = std::shared_ptr<const Reader::Source>;

	// Resolve through the registered preset even when the running scene is a clone.
	// Only the main thread touches PresetMan. The worker gets retained sources.
	// Empty means the mod agreement covers the scene. A null entry is unresolved.
	std::vector<Source> SceneSources(const Scene& scene) {
		const int module = scene.GetModuleID();
		if (module < 0) {
			return {nullptr};
		}
		const auto* preset = g_PresetMan.GetEntityPreset("Scene", scene.GetPresetName(), module);
		if (!preset || preset->GetModuleID() != module) {
			return {nullptr};
		}
		const auto* data = g_PresetMan.GetDataModule(module);
		if (!data->IsUserdata()) {
			// The ordinary mod agreement covers these files.
			return {};
		}
		auto source = data->GetSource(*preset);
		const auto path = g_PresetMan.GetEntityDataLocation("Scene", scene.GetPresetName(), module);
		return {source && source->Path == path ? source : nullptr};
	}

	SceneHash HashSceneSources(const std::string& scene, std::vector<Source> pending) {
		StateHasher digest;
		digest.AddBytes(scene.c_str(), scene.size() + 1);
		std::map<std::string, Source> files;
		std::set<const Reader::Source*> visited;
		while (!pending.empty()) {
			auto source = pending.back();
			pending.pop_back();
			if (!source || !source->LoadedHash) {
				return std::nullopt;
			}
			if (!visited.insert(source.get()).second) {
				continue;
			}
			auto [it, added] = files.emplace(source->Name, source);
			if (!added && it->second->LoadedHash != source->LoadedHash) {
				return std::nullopt;
			}
			pending.insert(pending.end(), source->Dependencies.begin(), source->Dependencies.end());
			for (const auto& preset: source->Presets) {
				pending.push_back(preset.lock());
			}
			for (const auto& frames: source->Images) {
				pending.insert(pending.end(), frames->begin(), frames->end());
			}
		}
		for (const auto& [name, source]: files) {
			if (source->Hash() != source->LoadedHash) {
				return std::nullopt;
			}
			digest.AddBytes(name.c_str(), name.size() + 1);
			digest.Add(*source->LoadedHash);
		}
		return digest.GetHash();
	}

	struct SceneBinding {
		std::string Name;
		uint64_t Revision;
		uint64_t Generation;

		bool Matches(const NetLobby::Setup& setup, uint64_t generation) const {
			return Name == setup.ScenePreset && Revision == setup.Revision && Generation == generation;
		}
	};

	std::string SceneLine(const std::string& scene, SceneHash hash) {
		return "scene\t" + scene + "\n" + (hash ? std::format("scene copy\t{:016x}\n", *hash) : "invalid scene\tyes\n");
	}

	struct SceneCheck {
		uint64_t generation = 0;
		std::string selected;
		std::optional<SceneHash> result; // No result, failed verification or a verified hash.
		SceneBinding request{};
		std::future<SceneHash> pending;

		std::string Poll(const NetLobby::Setup& setup) {
			const auto current = DataModule::SceneGeneration();
			if (generation != current || selected != setup.ScenePreset) {
				selected = setup.ScenePreset;
				request = {};
				generation = current;
				result.reset();
			}
			const auto& name = setup.ScenePreset;
			if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
				auto hash = pending.get();
				if (request.Matches(setup, generation)) {
					result.emplace(hash);
				}
			}
			if (name.empty()) {
				return {};
			}
			if (result) {
				return SceneLine(name, *result);
			}
			// Never destroy a running async future on the menu thread. A change
			// while hashing discards the old result before starting the next read.
			if (!pending.valid()) {
				const auto* scene = dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", name));
				if (!scene || scene->GetModuleAndPresetName() != name) {
					return SceneLine(name, std::nullopt);
				}
				auto sources = SceneSources(*scene);
				if (sources.empty() || !sources.front()) {
					const auto hash = HashSceneSources(name, sources);
					result.emplace(hash);
					return SceneLine(name, hash);
				}
				request = {name, setup.Revision, generation};
				pending = std::async(std::launch::async, HashSceneSources, name, std::move(sources));
			}
			return "checking scene\tyes\n";
		}
	};
	SceneCheck s_SceneCheck;
	uint64_t s_ReadyGeneration = 0;

	bool Agrees(const std::string& own, const std::string& other) {
		return own == other && own.find("checking mod files\tyes\n") == std::string::npos &&
		       own.find("checking scene\tyes\n") == std::string::npos && own.find("invalid scene\tyes\n") == std::string::npos;
	}

	bool SendLobby(int slot, std::string_view text) {
		if (!s_Links || !s_Links->Send(slot, text, Channel::Control)) {
			return false;
		}
		static size_t largest = 0;
		if (text.size() > NetFragments::c_LinkPieceBytes && text.size() > largest) {
			largest = text.size();
			g_ConsoleMan.PrintString(std::format("Lobby: a message of {} bytes went out in {} pieces.", largest, (largest + NetFragments::c_LinkPieceBytes - 1) / NetFragments::c_LinkPieceBytes));
		}
		return true;
	}

	NetLobby::Setup s_LobbySetup; //!< How the hosted game was set up when it was started, before its random techs were settled, for opening the lobby again after it.
	uint64_t s_MatchID = 0; //!< The number that the host picked for the game being started, which the start sends along for both machines to report the match by.
	bool s_HostReturnIsPending = false; //!< Whether the lobby is to be opened again after the game.
	bool s_JoinerReturnIsPending = false; //!< Whether this machine is to go back to where games are joined after the game.
	Clock::time_point s_RestartUntil;
	uint64_t s_RestartRevision = 0;
	std::optional<InputScheme> s_LobbyControls;
	std::string GetOwnControlSchemeText() {
		return (s_LobbyControls ? *s_LobbyControls : *g_UInputMan.GetControlScheme(0)).ToFixedFields();
	}

	/// Says what is different about a setup, for the player who was ready for the one before.
	std::string DescribeChange(const NetLobby::Setup& from, const NetLobby::Setup& to) {
		auto onOrOff = [](bool on) { return std::string(on ? "on." : "off."); };
		if (from.ActivityPreset != to.ActivityPreset || from.ActivityClass != to.ActivityClass || from.ScenePreset != to.ScenePreset) {
			return "The Activity or Scene changed.";
		} else if (from.Difficulty != to.Difficulty) {
			return "Difficulty changed to " + Activity::GetDifficultyString(to.Difficulty) + ".";
		} else if (from.StartingGold != to.StartingGold) {
			return "Starting Gold changed to " + (to.StartingGold >= 1000000000 ? std::string("Infinite") : std::to_string(to.StartingGold) + " oz") + ".";
		} else if (from.RequireClearPathToOrbit != to.RequireClearPathToOrbit) {
			return "Clear path to orbit required was turned " + onOrOff(to.RequireClearPathToOrbit);
		} else if (from.FogOfWar != to.FogOfWar) {
			return "Fog of War was turned " + onOrOff(to.FogOfWar);
		} else if (from.DeployUnits != to.DeployUnits) {
			return "Deploy units was turned " + onOrOff(to.DeployUnits);
		} else if (from.PlayerTeams != to.PlayerTeams || from.Occupied != to.Occupied || from.CPUs != to.CPUs || from.CPUTeam != to.CPUTeam) {
			return "The teams changed.";
		}
		for (int team = 0; team < 4; ++team) {
			if (from.TeamTechs[team] != to.TeamTechs[team]) {
				return "A team's Technology changed.";
			}
		}
		// Otherwise only Picking changed, which the joiner's status line already tells of.
		return std::ranges::equal(from.TeamAISkills, to.TeamAISkills) ? "" : "A team's AI Skill changed.";
	}

	// Only small introductions are sent outside NetLinks.
	bool SendOnGameSocket(std::string_view text, const sockaddr_in* to) {
		return text.size() <= NetFragments::c_MaxDatagramSize &&
		       sendto(s_GameSocket, text.data(), static_cast<int>(text.size()), 0, reinterpret_cast<const sockaddr*>(to), sizeof(*to)) == static_cast<int>(text.size());
	}

	/// Sends an announcement to every network that this machine is on, and to this machine itself, for trying things out with two games on one machine.
	void Announce(const std::string& text) {
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(c_AnnouncePort);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		sendto(s_AnnounceSocket, text.data(), text.size(), 0, reinterpret_cast<sockaddr*>(&address), sizeof(address));

		if (s_TestLobbyPort) {
			return;
		}
		for (in_addr broadcast: NetSocket::GetBroadcastAddresses(s_AnnounceSocket)) {
			address.sin_addr = broadcast;
			sendto(s_AnnounceSocket, text.data(), text.size(), 0, reinterpret_cast<sockaddr*>(&address), sizeof(address));
		}
	}

	/// The name of a preset without the mod it is from, as games are listed with.
	std::string ShortPresetName(const std::string& preset) {
		return preset.substr(preset.find('/') + 1);
	}

	// Online play: the lobby server lists games and knows them by code, introduces the two machines so that their routers let each other through, and passes on what they send each other when that fails.
	constexpr auto c_ServerAnswerTimeout = std::chrono::seconds(5); //!< How long the server can leave a request unanswered before the player is told that it can't be reached. Also how long a joiner asks it for the game.
	constexpr auto c_HostInterval = std::chrono::seconds(2); //!< How often a game hosted online is put on the server again, which keeps it listed.
	constexpr auto c_ListInterval = std::chrono::seconds(3); //!< How often the server is asked for its list while browsing.
	constexpr int c_ListPages = 5; //!< How many pages of the list are asked for at most.
	constexpr auto c_JoinInterval = std::chrono::milliseconds(500); //!< How often a joiner asks the server for the game.
	constexpr auto c_PunchInterval = std::chrono::milliseconds(250); //!< How often the two machines send each other's way before they have heard each other, and ask for the relay.
	constexpr auto c_PunchTime = std::chrono::seconds(5); //!< How long the two machines try to reach each other directly before the joiner asks for the relay.
	constexpr auto c_IntroductionTime = std::chrono::seconds(30); //!< How long the host lets in a machine that the server introduced.
	constexpr auto c_RelayTimeout = std::chrono::seconds(10); //!< How long a joiner waits for the relay to open, and then for the host through it.
	const std::string c_CantReachServer = "Can't reach the game server. LAN games still work.";
	const bool s_ForceRelay = [] {
		const char* force = std::getenv("CCCP_NET_FORCE_RELAY");
		return force && std::string_view(force) == "1";
	}(); //!< For trying the relay on one machine: the two machines take nothing from each other directly.

	/// Where the server is, which a thread looks up so that the menus don't wait for it. The thread has a share of its own, so a game that quits first leaves it nothing freed to write to.
	struct ServerLookup {
		std::mutex Mutex;
		bool Done = false;
		std::optional<sockaddr_in> Address;
	};
	std::shared_ptr<ServerLookup> s_ServerLookup; //!< The look-up under way, if one is.
	std::optional<sockaddr_in> s_ServerAddress; //!< Where the server is, once it was looked up.
	bool s_ServerLookupFailed = false;
	in_addr s_OwnAddress{}; //!< The address that this machine sends to the server from, which another machine behind the same router reaches it at.
	bool s_ServerAnswered = false; //!< Whether the server answered since it was looked up.
	std::optional<Clock::time_point> s_ServerAskedAt; //!< When the first request that the server hasn't answered yet went out.
	std::string s_ServerStatus;
	int s_ListSocket = -1; //!< The socket that the server's list is asked for on, while browsing.
	Clock::time_point s_LastListing; //!< When the list was last asked for.
	bool s_HasOnlineListing = false;
	int s_ListingPage = -1; //!< The page of the list that is waited for, or -1.
	std::vector<NetLobby::Game> s_Listing; //!< The games on the pages of the list that came in so far.

	NetLobby::Reach s_HostedReach = NetLobby::Reach::LAN;
	std::string s_HostedCode;
	std::string s_HostSecret = "-";
	// Transmission revisions are independent of lobby readiness. A new snapshot
	// invalidates all earlier acknowledgements, including a full lobby's on launch.
	uint64_t s_HostRevision = 0;
	uint64_t s_FirstRevision = 0;
	uint64_t s_Acknowledged = 0;
	std::vector<std::string> s_Released;
	Clock::time_point s_LastUnhost;
	std::string s_LastHostRequest; //!< The last request to list the hosted game, which goes again at once when it changes.
	Clock::time_point s_LastHostRequestTime;
	/// A machine that the server introduced to the game hosted online.
	struct Introduction {
		NetLobbyServer::Reply Peer; //!< The server's notice: the session token, the host's own key for asking for the relay, and the joiner's addresses.
		Clock::time_point Time; //!< When it came.
		bool RelayIsAsked = false; //!< Whether the joiner asked for the relay, which the host then asks for too.
		bool Relayed = false;
	};
	std::vector<Introduction> s_Introductions; //!< The ones of the last 30 s.
	// Reject retries for a revoked session without excluding its address or name.
	void Revoke(uint64_t nonce, std::string token, bool full = false) {
		if (s_Revoked.size() == 64) {
			s_Revoked.erase(s_Revoked.begin());
		}
		s_Revoked.push_back({nonce, token, Clock::now(), full});
		if (!token.empty()) {
			std::erase_if(s_Introductions, [&](const Introduction& intro) { return intro.Peer.Token == token; });
			if (s_Released.size() < 64 && std::ranges::find(s_Released, token) == s_Released.end()) {
				s_Released.push_back(token);
				s_FirstRevision = s_HostRevision + 1;
			}
		}
	}

	Clock::time_point s_LastPunch;

	std::string s_JoinCode; //!< The code of the online game that is being joined, or nothing for a LAN game.
	std::optional<NetLobbyServer::Reply> s_Session; //!< The server's notice of the host of that game.
	Clock::time_point s_LastJoin;
	Clock::time_point s_JoinTime; //!< When joining it started.
	Clock::time_point s_SessionTime; //!< When the notice came.
	bool s_RelayRequested = false; //!< Once requested the relay may already be active, even before its notice arrives.
	std::optional<Clock::time_point> s_RelayedTime; //!< When the relay opened, on the machine that joined.

	bool IsSameAddress(const sockaddr_in& one, const sockaddr_in& other) {
		return one.sin_addr.s_addr == other.sin_addr.s_addr && one.sin_port == other.sin_port;
	}

	bool IsFromServer(const sockaddr_in& sender) {
		return s_ServerAddress && IsSameAddress(sender, *s_ServerAddress);
	}

	bool IsLoopback(const sockaddr_in& address) {
		return (ntohl(address.sin_addr.s_addr) >> 24) == 127;
	}

	/// Gets whether to send to an address that the server gave. A server on another machine isn't to aim this machine's datagrams at its own ports.
	bool MaySendTo(const sockaddr_in& address) {
		return !IsLoopback(address) || (s_ServerAddress && IsLoopback(*s_ServerAddress));
	}

	/// This machine's address towards the server, with the port of the game socket, for another machine behind the same router.
	sockaddr_in GetOwnAddress() {
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr = s_OwnAddress;
		address.sin_port = htons(static_cast<uint16_t>(s_GamePort));
		return address;
	}

	/// Sends a request to the server, once it is known where it is.
	/// @param isAnswered Whether the server answers this kind of request, so that its silence counts against it.
	void SendToServer(int socket, const std::string& request, bool isAnswered) {
		if (!s_ServerAddress || socket < 0 || request.size() > NetFragments::c_MaxDatagramSize) {
			return;
		}
		sendto(socket, request.data(), request.size(), 0, reinterpret_cast<const sockaddr*>(&*s_ServerAddress), sizeof(sockaddr_in));
		if (isAnswered && !s_ServerAskedAt) {
			s_ServerAskedAt = Clock::now();
		}
	}

	/// Starts looking the server up, and forgets what was known of it.
	void StartServerLookup() {
		s_ServerAddress.reset();
		s_ServerLookupFailed = false;
		s_OwnAddress = {};
		s_ServerAnswered = false;
		std::string text = NetLobby::GetServerAddressText();
		size_t portStart = text.rfind(':');
		std::string host = text.substr(0, portStart);
		// The server's own port, when the setting leaves it out.
		std::string port = portStart == std::string::npos ? "27650" : text.substr(portStart + 1);
		if (host.empty()) {
			s_ServerLookup.reset();
			s_ServerLookupFailed = true;
			return;
		}
		// The look-up counts as the first request, as a resolver that hangs can take far longer than the server has to answer.
		s_ServerAskedAt = Clock::now();
		s_ServerLookup = std::make_shared<ServerLookup>();
		std::thread([lookup = s_ServerLookup, host, port] {
			addrinfo hints{};
			hints.ai_family = AF_INET;
			hints.ai_socktype = SOCK_DGRAM;
			addrinfo* found = nullptr;
			std::optional<sockaddr_in> address;
			if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) == 0 && found && found->ai_addrlen >= sizeof(sockaddr_in)) {
				address = *reinterpret_cast<const sockaddr_in*>(found->ai_addr);
			}
			if (found) {
				freeaddrinfo(found);
			}
			std::lock_guard<std::mutex> lock(lookup->Mutex);
			lookup->Address = address;
			lookup->Done = true;
		}).detach();
	}

	/// Takes the server's address once the look-up is done, and this machine's address towards it.
	void TakeServerLookup() {
		std::shared_ptr<ServerLookup> lookup = s_ServerLookup;
		if (!lookup) {
			return;
		}
		{
			std::lock_guard<std::mutex> lock(lookup->Mutex);
			if (!lookup->Done) {
				return;
			}
			s_ServerAddress = lookup->Address;
		}
		s_ServerLookup.reset();
		s_ServerLookupFailed = !s_ServerAddress;
		// A connected datagram socket sends nothing, but has the system pick the address it would send from.
		int probe = NetSocket::OpenUDP();
		sockaddr_in own{};
		socklen_t ownSize = sizeof(own);
		if (s_ServerAddress && probe >= 0 && connect(probe, reinterpret_cast<const sockaddr*>(&*s_ServerAddress), sizeof(sockaddr_in)) == 0 && getsockname(probe, reinterpret_cast<sockaddr*>(&own), &ownSize) == 0) {
			s_OwnAddress = own.sin_addr;
		}
		NetSocket::Close(probe);
	}

	/// Says what there is to say about the server, which is nothing once it answers, unless it goes quiet again.
	void UpdateServerStatus() {
		if (!s_ServerLookup && !s_ServerAddress && !s_ServerLookupFailed) {
			s_ServerStatus.clear();
		} else if (s_ServerLookupFailed || (s_ServerAskedAt && Clock::now() - *s_ServerAskedAt > c_ServerAnswerTimeout)) {
			s_ServerStatus = c_CantReachServer;
		} else {
			s_ServerStatus = s_ServerAnswered ? "" : "Contacting the game server...";
		}
	}

	/// Takes the game hosted online off the server's list at once, rather than when it stops being put on it.
	void UnhostOnline() {
		if (NetLobby::IsHosting() && s_HostedReach != NetLobby::Reach::LAN && s_HostSecret != "-") {
			SendToServer(s_GameSocket, NetLobbyServer::Unhost(s_HostSecret, ++s_HostRevision), false);
			s_LastUnhost = Clock::now();
		}
	}
} // namespace

void NetLobby::DisbandOnline(int socket) {
	if ((IsHosting() || s_State == State::Playing) && !s_LocalPlayer && IsOnline() && s_HostSecret != "-") {
		// Best effort on shutdown. A single atomic request cannot be overtaken
		// by a separate unlist that would leave the old sessions reserved.
		const auto request = NetLobbyServer::Disband(s_HostSecret, ++s_HostRevision);
		for (int repeat = 0; repeat < 3; ++repeat) {
			SendToServer(socket, request, false);
		}
	}
}

void NetLobby::ConfigurePairs(NetMesh& mesh, int socket) {
	if (!IsHosting() || !IsOnline() || std::popcount(s_Roster.occupied) < 3) {
		return;
	}
	// The match exclusively owns this socket until cancellation or return.
	// Use only the admitted sessions of surviving frozen slots.
	mesh.SetRequest([socket](Mask active, const std::array<uint64_t, 3>& ids, uint64_t retry) {
		std::array<std::string, 4> tokens;
		for (int slot = 1; slot < 4; ++slot) {
			if (active & (1 << slot)) {
				tokens[slot] = s_Guests[slot].token;
			}
		}
		const auto revision = retry ? retry : ++s_HostRevision;
		const auto request = NetLobbyServer::Pairs(s_HostSecret, revision, s_MatchID, tokens, ids);
		if (!request.empty()) {
			SendToServer(socket, request, false);
		}
		return revision;
	});
}

static void ClosePairs(NetLinks& links) {
	if (!s_LocalPlayer && NetLobby::IsOnline() && std::popcount(s_Roster.occupied) >= 3) {
		const auto close = NetLobbyServer::Pairs(s_HostSecret, ++s_HostRevision, 0, {}, {});
		for (int repeat = 0; repeat < 3; ++repeat) {
			SendToServer(links.Socket(), close, false);
		}
	}
	links.RemovePairs();
}

void NetLobby::MaintainCode(int socket) {
	if (s_State == State::Playing && !s_LocalPlayer && IsOnline() && Clock::now() - s_LastUnhost >= std::chrono::minutes(1)) {
		SendToServer(socket, NetLobbyServer::Unhost(s_HostSecret, ++s_HostRevision), false);
		s_LastUnhost = Clock::now();
	}
}

std::string NetLobby::Setup::ToText() const {
	std::ostringstream text;
	text << ActivityClass << "\n" << ActivityPreset << "\n" << ScenePreset << "\n";
	text << Difficulty << " " << StartingGold << " " << FogOfWar << " " << RequireClearPathToOrbit << " " << DeployUnits << " " << PlayerTeams[0] << " " << PlayerTeams[1] << " " << CPUTeam;
	for (int teamAISkill: TeamAISkills) {
		text << " " << teamAISkill;
	}
	text << " " << Picking;
	// Retain the legacy representation for older saved setup fixtures.
	if (Revision || Occupied != 3 || CPUs || PlayerTeams[2] != -1 || PlayerTeams[3] != -1) {
		text << " R1 " << static_cast<int>(Occupied) << " " << static_cast<int>(CPUs) << " " << Revision << " " << PlayerTeams[2] << " " << PlayerTeams[3];
	}
	for (const std::string& teamTech: TeamTechs) {
		text << "\n" << teamTech;
	}
	return text.str();
}

bool NetLobby::Setup::FromText(const std::string& text) {
	if (text.size() > NetFragments::c_MaxPieces * NetFragments::c_PieceBytes || std::count(text.begin(), text.end(), '\n') != 7) {
		return false;
	}
	std::vector<std::string> lines = SplitLines(text);
	lines.resize(8); // getline omits an empty final tech.
	Setup setup;
	setup.ActivityClass = lines[0];
	setup.ActivityPreset = lines[1];
	setup.ScenePreset = lines[2];
	std::istringstream numbers(lines[3]);
	numbers >> setup.Difficulty >> setup.StartingGold >> setup.FogOfWar >> setup.RequireClearPathToOrbit >> setup.DeployUnits >> setup.PlayerTeams[0] >> setup.PlayerTeams[1] >> setup.CPUTeam;
	for (int& teamAISkill: setup.TeamAISkills) {
		numbers >> teamAISkill;
	}
	if (!numbers || setup.ActivityPreset.empty() || setup.ScenePreset.empty()) {
		return false;
	}
	// Alpha 18 ends after the AI skills. Alpha 21 adds Picking.
	if (!numbers.eof() && !(numbers >> setup.Picking)) {
		return false;
	}
	if (!numbers.eof()) {
		std::string version;
		int occupied = 0;
		int cpus = 0;
		if (!(numbers >> version >> occupied >> cpus >> std::ws) || version != "R1" || occupied < 1 || occupied > 15 || !(occupied & 1) || cpus < 0 || cpus > 15 || setup.CPUTeam != Activity::NoTeam) {
			return false;
		}
		// Unsigned stream extraction alone would accept a negative revision.
		if (numbers.peek() == '-' || !(numbers >> setup.Revision >> setup.PlayerTeams[2] >> setup.PlayerTeams[3]) || !numbers.eof()) {
			return false;
		}
		setup.Occupied = static_cast<Mask>(occupied);
		setup.CPUs = static_cast<Mask>(cpus);
	}
	for (int team = 0; team < 4; ++team) {
		setup.TeamTechs[team] = lines[4 + team];
	}
	auto validTeam = [](int team) { return team >= Activity::NoTeam && team < Activity::MaxTeamCount; };
	if (!std::ranges::all_of(setup.PlayerTeams, validTeam) || !validTeam(setup.CPUTeam)) {
		return false;
	}
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		if (!(setup.Occupied & (1 << slot)) && setup.PlayerTeams[slot] != Activity::NoTeam) {
			return false;
		}
	}
	*this = std::move(setup);
	return true;
}

bool NetLobby::Setup::Check() {
	Setup setup;
	setup.ActivityClass = "GATownDefense";
	setup.ActivityPreset = "Activity";
	setup.ScenePreset = "Scene";
	setup.Picking = true;
	setup.TeamTechs[1] = "Ronin";
	bool allPassed = true;
	auto expect = [&allPassed](const char* name, bool passed) {
		if (!passed) {
			std::cerr << "Lobby setup case " << name << " failed." << std::endl;
			allPassed = false;
		}
	};
	Setup read;
	expect("round trip", read.FromText(setup.ToText()) && read == setup);

	// What alpha 18 sends: the same without the Picking token, which is the last on the numbers line.
	std::string text = setup.ToText();
	size_t numbersEnd = text.find('\n', text.find('\n', text.find('\n') + 1) + 1);
	numbersEnd = text.find('\n', numbersEnd + 1);
	expect("token found", text.substr(numbersEnd - 2, 2) == " 1");
	text.erase(numbersEnd - 2, 2);
	Setup old;
	old.Picking = true;
	expect("without Picking", old.FromText(text) && !old.Picking);

	Setup sparse = setup;
	sparse.Occupied = 9;
	sparse.PlayerTeams = {0, -1, -1, 3};
	sparse.CPUs = 6;
	sparse.Revision = UINT64_MAX;
	expect("sparse and multiple CPUs", read.FromText(sparse.ToText()) && read == sparse);
	auto rejects = [&](const std::string& extension) {
		return !read.FromText(setup.ToText().insert(numbersEnd, extension)) && read == sparse;
	};
	expect("unknown version", rejects(" R2 9 6 1 -1 3"));
	expect("mask bounds", rejects(" R1 17 6 1 -1 3") && rejects(" R1 9 256 1 -1 3") && rejects(" R1 8 6 1 -1 3"));
	expect("revision bounds", rejects(" R1 9 6 -1 -1 3") && rejects(" R1 9 6 18446744073709551616 -1 3"));
	expect("assignment bounds", rejects(" R1 9 6 1 4 3") && rejects(" R1 9 6 1 -1 -2"));
	expect("nonempty vacant slots", rejects(" R1 3 0 1 1 -1") && rejects(" R1 3 0 1 -1 0") && rejects(" R1 1 0 1 -1 -1"));
	expect("field count", rejects(" R1 9 6 1 -1") && rejects(" R1 9 6 1 -1 3 2"));
	expect("size bound", !read.FromText(sparse.ToText() + std::string(NetFragments::c_MaxPieces * NetFragments::c_PieceBytes, 'x')));
	expect("legacy resets roster", read.FromText(setup.ToText()) && read == setup);
	return allPassed;
}

std::string NetLobby::Setup::TeamError(const GameActivity& activity) const {
	if (CPUTeam != Activity::NoTeam && (CPUs || !activity.TeamActive(CPUTeam))) {
		return "Assign the CPU to an available team.";
	}
	const Mask cpus = CPUTeam == Activity::NoTeam ? CPUs : (1 << CPUTeam);
	return NetRules::Error(activity, Occupied, PlayerTeams, cpus);
}

bool NetLobby::Setup::HasPlayersOnTeams() const {
	const auto* activity = dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset(ActivityClass, ActivityPreset));
	return activity && TeamError(*activity).empty();
}

bool NetLobby::HasOnlineListing() {
	return s_HasOnlineListing;
}

void NetLobby::StartBrowsing() {
	if (s_State != State::Idle) {
		return;
	}
	StartHashingModFiles();
	s_Games.clear();
	s_AnnounceSocket = NetSocket::OpenUDP();
	// Several games on one machine can all listen for announcements this way. Windows has no SO_REUSEPORT, and needs only SO_REUSEADDR for it.
	NetSocket::Enable(s_AnnounceSocket, SO_REUSEADDR);
#ifdef SO_REUSEPORT
	NetSocket::Enable(s_AnnounceSocket, SO_REUSEPORT);
#endif
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(s_TestLobbyPort ? INADDR_LOOPBACK : INADDR_ANY);
	address.sin_port = htons(c_AnnouncePort);
	if (s_AnnounceSocket < 0 || bind(s_AnnounceSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
		NetSocket::Close(s_AnnounceSocket);
		s_Error = "Can't listen for games on this network.";
		return;
	}
	s_State = State::Browsing;
	// Online games are asked for on a socket of their own, from the server looked up anew.
	if (!GetServerAddressText().empty()) {
		s_ListSocket = NetSocket::OpenUDP();
		s_LastListing = {};
		StartServerLookup();
	}
}

bool NetLobby::StartHosting(Reach reach) {
	Leave();
	StartHashingModFiles();
	s_AnnounceSocket = NetSocket::OpenUDP();
	NetSocket::Enable(s_AnnounceSocket, SO_BROADCAST);

	// Any port that is free will do for the game, since the announcements say which one it is.
	s_GameSocket = NetSocket::OpenUDP();
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(s_TestLobbyPort ? INADDR_LOOPBACK : INADDR_ANY);
	const bool isBound = s_GameSocket >= 0 && bind(s_GameSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
	socklen_t addressSize = sizeof(address);
	if (s_AnnounceSocket < 0 || s_GameSocket < 0 || !isBound || getsockname(s_GameSocket, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0) {
		NetSocket::Close(s_AnnounceSocket);
		NetSocket::Close(s_GameSocket);
		s_Error = "Can't host a game on this network.";
		return false;
	}
	s_Links.emplace(0, s_GameSocket);
	s_GamePort = ntohs(address.sin_port);
	s_LastAnnouncement = {};
	s_State = State::Hosting;
	s_HostedReach = reach;
	if (reach == Reach::LAN) {
		s_LANID = NewID();
	} else {
		s_LastHostRequestTime = {};
		s_LastHostRequest.clear();
		StartServerLookup();
	}
	return true;
}

NetLobby::Reach NetLobby::GetHostedReach() {
	return s_HostedReach;
}

const std::string& NetLobby::GetHostedCode() {
	return s_JoinCode.empty() ? s_HostedCode : s_JoinCode;
}

bool NetLobby::IsInSession() {
	return IsHosting() || IsJoined() || s_State == State::Playing || NetLockstep::IsActive();
}

bool NetLobby::IsOnline() {
	return (s_State == State::Hosting && s_HostedReach != Reach::LAN) || (s_State == State::Joined && !s_JoinCode.empty()) ||
	       (s_State == State::Playing && (s_HostedReach != Reach::LAN || !s_JoinCode.empty()));
}

bool NetLobby::IsRelayed() {
	return IsOnline() && (s_LocalPlayer || IsJoined() ? s_RelayedTime.has_value() :
	                      std::ranges::any_of(s_Guests, [](const Guest& guest) { return guest.relayed; }));
}

const std::string& NetLobby::GetServerStatus() {
	return s_ServerStatus;
}

std::string NetLobby::GetHostingText() {
	if (!IsHosting()) {
		return "";
	}
	const std::string invitation = GetHostedReach() == Reach::OnlinePrivate && !GetHostedCode().empty() ? "Code: " + GetHostedCode() + "   " : "";
	if (!GetError().empty()) {
		return invitation + GetError();
	}
	if (IsOnline() && !GetServerStatus().empty()) {
		return invitation + GetServerStatus();
	}
	std::string text = invitation + (IsOnline() ? "Hosting an Online game" : "Hosting a LAN game");
	if (std::popcount(s_Roster.occupied) > 2) {
		return std::format("{} with {} players.", text, std::popcount(s_Roster.occupied));
	}
	if (HasPeer()) {
		return text + " with " + s_PeerName + (IsRelayed() ? " (relayed)." : ".");
	}
	return text + ". Waiting for a player.";
}

const NetRoster& NetLobby::GetRoster() { return s_Roster; }
int NetLobby::GetLocalPlayer() { return s_LocalPlayer; }
uint64_t NetLobby::GetLANID() { return s_LANID; }
uint64_t NetLobby::GetMatchID() { return s_MatchID; }
bool NetLobby::WasCancelled() { return s_Cancelled && !s_Returning; }

int NetLobby::GetCapacity() {
	const auto* activity = ActivityFor(s_Setup);
	return activity ? NetRules::Capacity(*activity) : 0;
}

bool NetLobby::CanSelect(const GameActivity* activity) {
	// A slot is reserved at admission, even before its identity arrives.
	if (IsHosting() && s_Roster.occupied != 1 && (!activity || NetRules::Capacity(*activity) < std::popcount(s_Roster.occupied))) {
		s_Error = "This activity cannot fit the group. Pick another or disband the lobby.";
		return false;
	}
	s_Error.clear();
	return true;
}

void NetLobby::SetHostedSetup(const Setup& setup) {
	if (IsHosting() && !s_Starting) {
		const auto* activity = ActivityFor(setup);
		if ((setup.ActivityPreset != s_Setup.ActivityPreset || setup.ActivityClass != s_Setup.ActivityClass) && !CanSelect(activity)) {
			return;
		}
		if (activity && s_Roster.SetSetup(setup, *activity)) {
			s_Setup = s_Roster.GetSetup();
		}
	}
}

void NetLobby::SetPicking(bool picking) {
	if (IsHosting() && !s_Starting && s_Setup.Picking != picking) {
		auto setup = s_Setup;
		setup.Picking = picking;
		SetHostedSetup(setup);
	}
}

bool NetLobby::Join(Game game) {
	if (game.Online) {
		bool isJoining = JoinByCode(game.Code);
		if (isJoining) {
			s_PeerName = game.HostName;
		}
		return isJoining;
	}
	Leave();
	if (!AcceptsVersion(game.Version)) {
		s_Error = "This host uses a different multiplayer version.";
		return false;
	}
	s_GameSocket = NetSocket::OpenUDP();
	if (s_GameSocket < 0 || !game.LANID || game.Port <= 0 || game.Port > 65535 || game.Addresses.empty() || game.Addresses.size() > c_MaxLANPaths) {
		NetSocket::Close(s_GameSocket);
		s_Error = "Can't connect to " + game.HostName + ".";
		return false;
	}
	s_LANID = game.LANID;
	for (const auto& source: game.Addresses) {
		auto& endpoint = s_LANPaths.emplace_back().endpoint;
		endpoint.sin_family = AF_INET;
		endpoint.sin_port = htons(static_cast<uint16_t>(game.Port));
		endpoint.sin_addr.s_addr = source.ip;
	}
	s_PeerName = game.HostName;
	s_JoinTime = {};
	s_LANProbesSent = 0;
	s_LANRequestsSent = 0;
	s_LastSend = {};
	s_JoinNonce = NewID();
	s_State = State::Joined;
	return true;
}

bool NetLobby::JoinByCode(const std::string& typedCode) {
	std::string code = NetLobbyServer::CleanCode(typedCode);
	if (code.empty()) {
		s_Error = "That isn't a game code.";
		return false;
	}
	Leave();
	// The socket stays unconnected until it is known which way the host is reached, and it is bound now for the server to be told its port.
	s_GameSocket = NetSocket::OpenUDP();
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	socklen_t addressSize = sizeof(address);
	if (s_GameSocket < 0 || bind(s_GameSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || getsockname(s_GameSocket, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0) {
		NetSocket::Close(s_GameSocket);
		s_Error = "Can't connect to " + code + ".";
		return false;
	}
	s_GamePort = ntohs(address.sin_port);
	s_JoinCode = code;
	s_PeerName = code;
	s_LastJoin = {};
	s_JoinTime = Clock::now();
	s_LastSend = {};
	s_JoinNonce = NewID();
	s_State = State::Joined;
	StartServerLookup();
	return true;
}

void NetLobby::Leave() {
	if (IsHosting() && !IsOnline()) {
		g_ConsoleMan.PrintString(std::format("Lobby: LAN host totals (probes={}, join requests={}, replies sent={}, send failures={}).",
		                                    s_LANHostStats.probes, s_LANHostStats.requests, s_LANHostStats.replies, s_LANHostStats.sendFailures));
	}
	s_LANHostStats = {};
	s_LobbyChat.clear();
	s_ChatCount = 0;
	s_LastChat = {};
	s_AwaitingChatEcho = false;
	if (s_Links) {
		for (int slot = 0; slot < 4; ++slot) {
			if (slot != s_LocalPlayer && (s_Roster.occupied & (1 << slot))) {
				SendLobby(slot, "bye");
			}
		}
		s_Links->Flush();
		DisbandOnline(s_GameSocket);
		s_Links.reset();
		s_GameSocket = -1;
	}
	s_Roster = {};
	s_Setup = s_Roster.GetSetup();
	s_Guests = {};
	s_RestartUntil = {};
	s_HostReturnIsPending = s_JoinerReturnIsPending = false;
	s_HostAgreement.clear();
	s_LastIdentity.clear();
	s_LocalPlayer = 0;
	s_JoinNonce = 0;
	s_LANID = 0;
	s_LANPaths.clear();
	s_Cancelled = s_Returning = false;
	s_ReturnedAt = {};
	s_PeerName.clear();
	NetSocket::Close(s_AnnounceSocket);
	NetSocket::Close(s_GameSocket);
	NetSocket::Close(s_ListSocket);
	s_ServerLookup.reset();
	s_ServerAddress.reset();
	s_ServerLookupFailed = false;
	s_ServerStatus.clear();
	s_ListingPage = -1;
	s_HasOnlineListing = false;
	s_HostedReach = Reach::LAN;
	s_HostedCode.clear();
	s_Introductions.clear();
	s_HostSecret = "-";
	s_FirstRevision = s_Acknowledged = 0;
	s_Released.clear();
	s_Revoked.clear();
	s_JoinCode.clear();
	s_Session.reset();
	s_RelayRequested = false;
	s_RelayedTime.reset();
	s_State = State::Idle;
	s_Games.clear();
	s_HasPeer = false;
	s_Ready = false;
	s_Starting = false;
	s_GameIsToStart = false;
	s_ChangeSinceReady.clear();
	s_Error.clear();
}

void NetLobby::SetReady(bool ready) {
	if (IsJoined() && !s_Starting && (!ready || (s_Setup.HasPlayersOnTeams() && GetDisagreement().empty())) &&
	    SendLobby(0, std::format("ready {} {}", s_Roster.revision, ready ? 1 : 0))) {
		s_Ready = ready;
		s_ChangeSinceReady.clear();
	}
}

namespace {
	// Validate the original UTF-8 before relaying. Each supported letter is at most two bytes.
	bool ValidChat(std::string_view text) {
		return text.size() <= 2 * NetLockstep::c_ChatMaxLength && text.find_first_not_of(' ') != text.npos && NetLockstep::CleanChatText(text) == text;
	}

	void AppendChat(int slot, std::string_view text) {
		const auto& name = s_Roster.GetPlayer(slot).name;
		s_LobbyChat.push_back(std::format("P{} {}: {}", slot + 1, name, text));
		++s_ChatCount;
		if (s_LobbyChat.size() > NetLockstep::c_ChatHistory) {
			s_LobbyChat.erase(s_LobbyChat.begin());
		}
		if (slot != s_LocalPlayer) {
			g_GUISound.PlayChatMessageSound();
		}
	}

	bool RelayChat(int slot, std::string_view text) {
		if (slot < 0 || slot >= 4 || !(s_Roster.occupied & (1 << slot)) || s_Roster.GetPlayer(slot).name.empty() || !ValidChat(text)) {
			return false;
		}
		const auto now = Clock::now();
		if (now - s_LastChat[slot] < c_ChatInterval) {
			return false;
		}
		s_LastChat[slot] = now;
		AppendChat(slot, text);
		const auto line = std::format("chat {} {}", slot, text);
		for (int guest = 1; guest < 4; ++guest) {
			if (s_Roster.occupied & (1 << guest)) {
				SendLobby(guest, line);
			}
		}
		return true;
	}
} // namespace

const std::vector<std::string>& NetLobby::ChatLines() {
	return s_LobbyChat;
}

size_t NetLobby::ChatCount() {
	return s_ChatCount;
}

bool NetLobby::CanSendChat(std::string_view text) {
	if (s_Starting || (!IsHosting() && !IsJoined()) || !ValidChat(text)) {
		return false;
	}
	const auto elapsed = Clock::now() - s_LastChat[s_LocalPlayer];
	// Wait for the host's echo before counting down, so jitter cannot
	// bunch two sends together. Older hosts may never echo lobby chat.
	return elapsed >= (s_AwaitingChatEcho ? c_Timeout : c_ChatInterval);
}

bool NetLobby::SendChat(const std::string& text) {
	if (!CanSendChat(text)) {
		return false;
	}
	if (IsHosting()) {
		return RelayChat(0, text);
	}
	if (!SendLobby(0, "chat " + text)) {
		return false;
	}
	s_LastChat[s_LocalPlayer] = Clock::now();
	s_AwaitingChatEcho = true;
	return true;
}

void NetLobby::SendRequest(const std::string& request) {
	if (IsJoined() && !s_Starting && !s_Setup.Picking) {
		SendLobby(0, request);
	}
}

void NetLobby::ReturnFromMatch(NetLinks&& links, Mask guests) {
	// Never reset to the first lobby's sequence space. Its delayed messages
	// are still valid for this session, but cannot belong to this return.
	// A normal finish already queued the release in this scope. Setting
	// the same scope preserves that queue and any early lobby snapshots.
	ClosePairs(links);
	links.SetScope(s_MatchID, NetLinks::c_ReturnEpoch);
	s_Links.emplace(std::move(links));
	s_GameSocket = s_Links->Socket();
	s_State = s_LocalPlayer ? State::Joined : State::Hosting;
	s_ReturnedAt = Clock::now();
	s_LastHostRequest.clear();
	s_LastAnnouncement = {};
	s_ChangeSinceReady.clear();
	s_Roster.ready = 0;
	if (IsHosting()) {
		for (int slot = 1; slot < 4; ++slot) {
			if ((s_Roster.occupied & (1 << slot)) && !(guests & (1 << slot))) {
				RemoveGuest(slot);
			}
		}
		s_Roster.ResetReady();
		s_HasPeer = guests != 0;
	}
	s_Setup = s_LobbySetup = s_Roster.GetSetup();
}

void NetLobby::GameEnded(bool restart) {
	if (s_State == State::Playing) {
		// No link returned. A kick, a voluntary exit or a lost host ends
		// membership. Never search by name or join code on their behalf.
		Leave();
		s_JoinerReturnIsPending = true;
		return;
	}
	s_HostReturnIsPending = IsHosting();
	s_JoinerReturnIsPending = IsJoined();
	if (restart && s_Setup.HasPlayersOnTeams()) {
		s_RestartUntil = Clock::now() + std::chrono::seconds(10);
		// Guests only confirm P1's first returned snapshot, never the setup
		// cached before the game or a later revision with a new occupant.
		s_RestartRevision = IsHosting() ? s_Roster.revision : 0;
	}
}

bool NetLobby::TakeHostReturn(Setup& setup, Reach& reach) {
	setup = s_LobbySetup;
	reach = s_HostedReach;
	return std::exchange(s_HostReturnIsPending, false);
}

bool NetLobby::IsRestarting() {
	return Clock::now() < s_RestartUntil && s_HasPeer && s_RestartRevision == s_Roster.revision;
}

void NetLobby::EndRestart() {
	if (IsHosting() && s_RestartUntil != Clock::time_point{}) {
		CancelStart("Restart cancelled. Ready again.");
	}
	s_RestartUntil = {};
}

bool NetLobby::TakeJoinerReturn() {
	return std::exchange(s_JoinerReturnIsPending, false);
}

void NetLobby::LeaveBecause(const std::string& error) {
	Leave();
	s_Error = error;
}

namespace {
	// Ready applies to the exact snapshot, allowing only the host's random tech choices.
	bool MatchesReadySetup(const NetLobby::Setup& ready, NetLobby::Setup chosen) {
		for (int team = 0; team < 4; ++team) {
			if (ready.TeamTechs[team] == "-Random-") {
				const int id = g_PresetMan.GetModuleID(chosen.TeamTechs[team]);
				if (id < 0 || !g_PresetMan.GetDataModule(id)->IsFaction()) {
					return false;
				}
				chosen.TeamTechs[team] = "-Random-";
			}
		}
		return chosen == ready;
	}
}

void NetLobby::StartGame(const Setup& setup) {
	const auto* activity = ActivityFor(setup);
	if (!IsHosting() || s_Starting || !activity || !s_Roster.CanStart(*activity) ||
	    !MatchesReadySetup(s_Roster.GetSetup(), setup) || !GetDisagreement().empty()) {
		return;
	}
	s_RestartUntil = {};
	s_LobbySetup = s_Setup;
	s_Setup = setup;
	s_Cancelled = false;
	s_Error.clear();
	s_Starting = true;
	s_LastHostRequest.clear();
	s_FirstRevision = s_HostRevision + 1;
	s_Acknowledged = 0;
	s_Confirmed = 1;
	s_PreparingSince = Clock::now();
	s_MatchID = NewID();
	for (int slot = 1; slot < 4; ++slot) {
		if ((s_Roster.occupied & (1 << slot)) && !SendLobby(slot, std::format("prepare {}\n{}", s_MatchID, setup.ToText()))) {
			CancelStart("Couldn't send the setup.");
			return;
		}
	}
}

void NetLobby::CancelStart(std::string_view reason) {
	if (IsJoined() && s_GameIsToStart) {
		SendLobby(0, "failed");
	}
	s_Starting = s_GameIsToStart = s_Ready = false;
	s_Cancelled = true;
	s_Error = reason;
	s_RestartUntil = {};
	if (IsHosting()) {
		s_Roster.ResetReady();
		for (int slot = 1; slot < 4; ++slot) {
			if (s_Roster.occupied & (1 << slot)) {
				SendLobby(slot, "cancel " + s_Error);
			}
		}
	} else if (s_Links) {
		s_Links->ExpectMatch(0);
		// An identity change in flight at prepare time may itself have cancelled the launch.
		s_LastIdentity.clear();
		s_Roster.ready = 0;
	}
	s_Setup = s_Roster.GetSetup();
	s_LobbySetup = s_Setup;
}

void NetLobby::ReturnFromStart(NetLinks&& links, std::string_view reason) {
	ClosePairs(links);
	// Keep the same sessions and ordered queues: a guest still in its loader
	// will receive the cancellation before the next unready snapshot.
	s_Links.emplace(std::move(links));
	s_GameSocket = s_Links->Socket();
	s_State = s_LocalPlayer ? State::Joined : State::Hosting;
	s_ReturnedAt = Clock::now();
	s_Returning = true;
	s_HasPeer = true;
	s_LastHostRequest.clear();
	s_LastAnnouncement = {};
	CancelStart(reason);
	if (s_LocalPlayer) {
		SendLobby(0, "failed");
	}
	s_Links->Flush();
}

void NetLobby::HandleAnnouncement(const std::string& text, const sockaddr_in& sender) {
	std::vector<std::string> lines = SplitLines(text);
	if ((lines.size() != 9 && lines.size() != 10) || lines[0] != c_AnnounceMark || sender.sin_family != AF_INET || !sender.sin_addr.s_addr) {
		return;
	}
	Game game{0, 0, lines[3].substr(0, 32), lines[4].substr(0, 64), lines[5].substr(0, 64)};
	if (!ReadNumber(lines[1], game.Port) || game.Port <= 0 || game.Port > 65535 ||
	    !ReadNumber(lines[6], game.Version) || !ReadNumber(lines[7], game.Occupied) || !ReadNumber(lines[8], game.Capacity) ||
	    game.Occupied < 1 || game.Capacity < 2 || game.Occupied > game.Capacity || game.Capacity > 4) {
		return;
	}
	game.Full = game.Occupied == game.Capacity;
	if (lines.size() == 10) {
		if (!ReadNumber(lines[9], game.LANID) || !game.LANID) {
			return;
		}
	} else if (AcceptsVersion(game.Version)) {
		return;
	}
	// LAN rows precede the online list. Only merge interfaces of the same lobby.
	auto listed = std::find_if(s_Games.begin(), s_Games.end(), [&](const Game& row) {
		return row.Online || (row.LANID == game.LANID && row.Port == game.Port && row.Version == game.Version && row.HostName == game.HostName);
	});
	if (listed == s_Games.end() || listed->Online) {
		if (listed - s_Games.begin() >= 32) {
			return;
		}
		listed = s_Games.emplace(listed);
	}
	const auto ip = sender.sin_addr.s_addr;
	auto& paths = listed->Addresses;
	auto path = std::ranges::find(paths, ip, &Game::LANAddress::ip);
	if (path != paths.end()) {
		path->heard = Clock::now();
	} else if (paths.size() < c_MaxLANPaths) {
		paths.push_back({ip, Clock::now()});
	} else {
		return;
	}
	game.Addresses = std::move(paths);
	*listed = std::move(game);
}

void NetLobby::HandleHostSide(const std::string& received, const sockaddr_in& sender) {
	if (!IsHosting() || received.size() > NetFragments::c_MaxDatagramSize) {
		return;
	}
	auto reply = [&](std::string_view text) {
		const bool sent = SendOnGameSocket(text, &sender);
		if (!IsOnline()) {
			if (sent) {
				++s_LANHostStats.replies;
			} else {
				++s_LANHostStats.sendFailures;
			}
		}
		return sent;
	};
	if (!IsOnline() && received.starts_with("L probe\n")) {
		const auto fields = SplitLines(received);
		uint64_t id, challenge;
		if (fields.size() == 3 && ReadNumber(fields[1], id) && id == s_LANID && ReadNumber(fields[2], challenge) && challenge) {
			++s_LANHostStats.probes;
			reply(std::format("L path\n{}", challenge));
		}
		return;
	}
	std::string_view hello = received;
	const bool relayed = IsFromServer(sender);
	// The token in the hello selects the introduction. Verify the entire
	// envelope against it before replying, including the host's own key.
	std::string header;
	if (relayed) {
		if (hello.size() <= NetFragments::c_RelayHeaderBytes) {
			return;
		}
		header = hello.substr(0, NetFragments::c_RelayHeaderBytes);
		hello.remove_prefix(header.size());
	}
	if (!hello.starts_with("L hello\n")) {
		return;
	}
	const auto lines = SplitLines(std::string(hello));
	uint64_t nonce;
	int version;
	if (lines.size() != 4 || !ReadNumber(lines[1], version) || !ReadNumber(lines[2], nonce) || !nonce) {
		return;
	}
	const std::string token = IsOnline() ? lines[3] : "";
	auto intro = std::ranges::find_if(s_Introductions, [&](const Introduction& i) { return i.Peer.Token == token; });
	auto answer = [&](const std::string& message) {
		return reply(header + std::format("L reply\n{}\n{}", nonce, message));
	};
	if (IsOnline()) {
		if (intro == s_Introductions.end() || Clock::now() - intro->Time > c_IntroductionTime ||
		    (relayed ? !intro->Relayed || header != NetLobbyServer::RelayHeader(token, intro->Peer.Key) :
		               s_ForceRelay || intro->RelayIsAsked || intro->Relayed || (!IsSameAddress(sender, intro->Peer.Public) && !IsSameAddress(sender, intro->Peer.LAN)))) {
			return;
		}
	} else {
		uint64_t id;
		if (!ReadNumber(lines[3], id) || !id) {
			return;
		}
		if (id != s_LANID) {
			answer("expired");
			return;
		}
		++s_LANHostStats.requests;
	}
	auto revoked = std::ranges::find_if(s_Revoked, [&](const Revoked& old) { return old.nonce == nonce || (!token.empty() && old.token == token); });
	if (revoked != s_Revoked.end()) {
		// A lost LAN rejection must not turn into a timeout or a reservation for a departed guest.
		if (!IsOnline() && revoked->full) {
			answer("full");
		}
		return;
	}
	if (!AcceptsVersion(version)) {
		answer("version");
		if (!token.empty() && std::ranges::find(s_Guests, token, &Guest::token) == s_Guests.end()) {
			Revoke(nonce, token);
		}
		return;
	}
	int slot = 1;
	for (; slot < 4; ++slot) {
		auto& guest = s_Guests[slot];
		if (IsOnline() ? token == guest.token : IsSameAddress(sender, guest.address)) {
			if (nonce != guest.nonce) {
				return;
			}
			if (guest.pendingRevision) {
				return;
			}
			if (IsSameAddress(sender, guest.address)) {
				guest.slotReplySent |= answer(std::format("{}\n{}", slot, s_Roster.GetPlayer(slot).session));
				return;
			}
			// A pending direct path may be one-way. Never redirect a live connection.
			if (!relayed || !s_Roster.GetPlayer(slot).name.empty()) {
				return;
			}
			// A relay notice may already have reached the tentative link.
			// Require a fresh challenge before trusting that direct endpoint.
			s_Links->Unbind(slot);
			break;
		}
	}
	if (slot == 4) {
		if (s_Starting || (slot = s_Roster.Join(NewID(), GetCapacity())) < 0) {
			answer("full");
			Revoke(nonce, token, true);
			return;
		}
		s_Guests[slot].nonce = nonce;
		s_Guests[slot].token = token;
		s_Guests[slot].admitted = Clock::now();
		// Notices and the capacity update may cross. Reserve this slot, but
		// only answer the repeated hello after the service accepts its token.
		s_Guests[slot].pendingRevision = IsOnline() ? s_HostRevision + 1 : 0;
		s_LastAnnouncement = {};
	}
	s_Guests[slot].address = sender;
	s_Guests[slot].relayed = relayed;
	if (!s_Links->Bind(slot, sender, s_Roster.GetPlayer(slot).session) || (relayed && !s_Links->SetRelay(slot, token, intro->Peer.Key))) {
		RemoveGuest(slot);
		return;
	}
	if (IsOnline()) {
		s_Links->SetService(*s_ServerAddress, s_ForceRelay);
		s_Links->AddOffer(slot, intro->Peer);
	}
	if (!s_Guests[slot].pendingRevision) {
		s_Guests[slot].slotReplySent = answer(std::format("{}\n{}", slot, s_Roster.GetPlayer(slot).session));
	}
}

void NetLobby::Kick(int slot) {
	if (IsHosting() && !s_Starting && s_Roster.Allows(s_LocalPlayer, MatchAction::Kick, -1, slot)) {
		s_Links->Dismiss(slot);
		RemoveGuest(slot);
	}
}

void NetLobby::RemoveGuest(int slot) {
	s_Links->Unbind(slot);
	Revoke(s_Guests[slot].nonce, s_Guests[slot].token);
	s_Guests[slot] = {};
	s_LastChat[slot] = {};
	s_Roster.Leave(slot);
	s_LastAnnouncement = {};
	if (s_Starting) {
		CancelStart("A player left before the match started.");
	}
}

void NetLobby::HandleRequest(int slot, const std::string& message) {
	const auto& player = s_Roster.GetPlayer(slot);
	const auto session = player.session;
	const auto* activity = ActivityFor(s_Setup);
	if (message.starts_with("chat ")) {
		if (!s_Starting) {
			RelayChat(slot, std::string_view(message).substr(5));
		}
		return;
	}
	if (message == "bye" || message == "leave") {
		RemoveGuest(slot);
	} else if (s_Starting) {
		if (message == std::format("confirm {} {}", s_MatchID, s_Roster.revision)) {
			s_Confirmed |= 1 << slot;
		} else {
			CancelStart("A player changed their setup.");
		}
	} else if (message.starts_with("identity\n")) {
		const auto nameEnd = message.find('\n', 9);
		const auto schemeEnd = nameEnd == std::string::npos ? nameEnd : message.find('\n', nameEnd + 1);
		if (schemeEnd == std::string::npos || schemeEnd - nameEnd > 2048) {
			return;
		}
		const auto agreement = message.substr(schemeEnd + 1);
		if (s_Roster.SetPlayer(slot, message.substr(9, nameEnd - 9), message.substr(nameEnd + 1, schemeEnd - nameEnd - 1), Agrees(GetAgreementText(), agreement))) {
			s_Guests[slot].agreement = agreement;
		}
	} else if (activity && !s_Setup.Picking) {
		if (message == std::format("ready {} 0", s_Roster.revision)) {
			s_Roster.Ready(session, s_Roster.revision, false);
			EndRestart();
		} else if (message == std::format("ready {} 1", s_Roster.revision) && player.compatible && s_Roster.GetSetup().HasPlayersOnTeams()) {
			s_Roster.Ready(session, s_Roster.revision, true);
		} else if (message.starts_with("team ")) {
			int team;
			if (ReadNumber(std::string_view(message).substr(5), team) && team >= -1 && team < 4) {
				s_Roster.RequestTeam(session, team, *activity);
			}
		} else if (message.starts_with("tech ")) {
			s_Roster.RequestTech(session, s_Roster.GetSetup().PlayerTeams[slot], message.substr(5), *activity);
		}
	}
}

void NetLobby::HandleJoinerSide(const std::string& message) {
	if (!IsJoined() || !s_Links) {
		return;
	}
	if (message.starts_with("chat ") && message.size() >= 8 && message[6] == ' ') {
		const int slot = message[5] - '0';
		const auto text = std::string_view(message).substr(7);
		if (slot >= 0 && slot < 4 && (s_Roster.occupied & (1 << slot)) && ValidChat(text)) {
			if (slot == s_LocalPlayer) {
				s_LastChat[slot] = Clock::now();
				s_AwaitingChatEcho = false;
			}
			AppendChat(slot, text);
		}
	} else if (message == "too long") {
		LeaveBecause("The host's setup or mod list is too long to send.");
	} else if (message == "removed") {
		LeaveBecause("The host removed you from the lobby.");
	} else if (message == "bye") {
		LeaveBecause(s_PeerName + " closed the game.");
	} else if (message.starts_with("cancel ")) {
		CancelStart(message.substr(7, 120));
	} else if (message == "load" && s_Starting) {
		s_GameIsToStart = true;
	} else if (message.starts_with("prepare ")) {
		const auto end = message.find('\n', 8);
		Setup chosen;
		uint64_t match;
		if (end == std::string::npos || !ReadNumber(std::string_view(message).substr(8, end - 8), match) || !match ||
		    !s_Ready || !chosen.FromText(message.substr(end + 1)) || !MatchesReadySetup(s_Setup, chosen) ||
		    !HasContentFor(chosen) || !chosen.HasPlayersOnTeams() || !GetDisagreement().empty() ||
		    !SendLobby(0, std::format("confirm {} {}", match, s_Roster.revision))) {
			SendLobby(0, "failed");
			return;
		}
		s_Setup = chosen;
		s_MatchID = match;
		s_Cancelled = false;
		s_Error.clear();
		s_Starting = true;
		s_PreparingSince = Clock::now();
		s_Links->ExpectMatch(match);
	} else if ((message.starts_with("snapshot\n") || message.starts_with("relaunch\n")) && !s_Starting) {
		const auto end = message.find('\x1d', 9);
		NetRoster roster;
		if (end == std::string::npos || !roster.ReadSnapshot(message.substr(9, end - 9)) ||
		    !(roster.occupied & (1 << s_LocalPlayer)) || roster.revision < s_Roster.revision) {
			return;
		}
		if (s_Ready && (s_Roster.revision != roster.revision || s_Roster.GetSetup() != roster.GetSetup())) {
			s_ChangeSinceReady = DescribeChange(s_Setup, roster.GetSetup());
			s_Ready = false;
		}
		if (!s_HasPeer && message.starts_with("relaunch\n")) {
			s_RestartRevision = roster.revision;
		}
		s_Roster = std::move(roster);
		s_Setup = s_Roster.GetSetup();
		s_HostAgreement = message.substr(end + 1);
		s_PeerName = s_Roster.GetPlayer(0).name;
		s_HasPeer = true;
	}
}

void NetLobby::UpdateRoster() {
	if (s_ReadyGeneration != DataModule::SceneGeneration()) {
		s_ReadyGeneration = DataModule::SceneGeneration();
		if (s_Ready) {
			SetReady(false);
			s_Ready = false;
		}
		s_RestartUntil = {};
		if (s_Starting) {
			CancelStart("Map content changed. Ready again.");
		} else if (IsHosting()) {
			s_Roster.ResetReady();
			s_Setup = s_Roster.GetSetup();
		}
	}
	// After "load", any subsequent controls (including pair introductions)
	// belong to NetMatch even if the menu gets another update first.
	if (!s_Links || (IsJoined() && s_GameIsToStart)) {
		return;
	}
	while (auto packet = s_Links->Take(Channel::Control)) {
		if (packet->payload.starts_with("modcheck\n")) {
			auto& check = s_Guests[packet->slot].check;
			if (!s_Starting && !check.done) {
				if (packet->payload.size() > NetFragments::c_LinkPieceBytes || !check.incoming.empty()) {
					check.done = true;
				} else {
					check.incoming = std::move(packet->payload);
				}
			}
			continue;
		}
		if (IsHosting()) {
			HandleRequest(packet->slot, packet->payload);
		} else {
			if (!packet->payload.starts_with("pair ") && !packet->payload.starts_with("chat ")) {
				Fuzzing::SaveSeed("lobby-joiner", packet->payload);
			}
			HandleJoinerSide(packet->payload);
			if (!s_Links || s_GameIsToStart) {
				return;
			}
		}
	}
	const auto now = Clock::now();
	const auto agreement = GetAgreementText();
	// Menu transitions can briefly outlast the normal three-second timeout.
	const auto timeout = now - s_ReturnedAt < std::chrono::seconds(10) ? std::chrono::seconds(10) : c_Timeout;
	s_Returning = false;
	if (IsHosting()) {
		s_Roster.SetPlayer(0, GetPlayerName(), GetOwnControlSchemeText(), Agrees(agreement, agreement));
		bool complete = true;
		s_HasPeer = false;
		for (int slot = 1; slot < 4; ++slot) {
			if (!(s_Roster.occupied & (1 << slot))) {
				continue;
			}
			const auto& player = s_Roster.GetPlayer(slot);
			// A direct hello can reach P1 while its answer is blocked. Allow the
			// same pending session time to finish its relay handshake.
			const auto deadline = IsOnline() && player.name.empty() ? c_PunchTime + c_RelayTimeout : timeout;
			if (now - s_Links->LastHeard(slot) > deadline || (player.name.empty() && now - s_Guests[slot].admitted > deadline)) {
				if (!IsOnline() && player.name.empty()) {
					g_ConsoleMan.PrintString(s_Guests[slot].slotReplySent ? "Lobby: LAN slot unconfirmed after sending a reply." :
					                                                       "Lobby: LAN join request received, but every slot reply failed to send.");
				}
				RemoveGuest(slot);
			} else if (player.name.empty()) {
				complete = false;
			} else {
				s_Roster.SetPlayer(slot, player.name, player.scheme, Agrees(agreement, s_Guests[slot].agreement));
				if (!s_HasPeer) {
					s_PeerName = player.name;
				}
				s_HasPeer = true;
			}
		}
		if (s_RestartUntil != Clock::time_point{} && !IsRestarting()) {
			EndRestart();
		}
		if (s_Starting && (now - s_PreparingSince > c_StartTimeout || s_Roster.revision != s_Setup.Revision)) {
			CancelStart("The group didn't confirm the setup.");
		}
		if (s_Starting) {
			s_GameIsToStart = s_Confirmed == s_Roster.occupied && (!IsOnline() || (s_Acknowledged && s_Acknowledged >= s_FirstRevision));
		} else {
			s_Setup = s_Roster.GetSetup();
			if (complete && s_HasPeer) {
				const std::string snapshot = (IsRestarting() ? "relaunch\n" : "snapshot\n") + s_Roster.Snapshot() + '\x1d' + agreement;
				const bool tooLong = snapshot.size() > NetFragments::c_MaxPieces * NetFragments::c_LinkPieceBytes;
				for (int slot = 1; slot < 4; ++slot) {
					auto& sent = s_Guests[slot].sent;
					if ((s_Roster.occupied & (1 << slot)) && sent != snapshot && SendLobby(slot, tooLong ? "too long" : snapshot)) {
						sent = snapshot;
					}
				}
			}
		}
	} else {
		if (now - s_Links->LastHeard(0) > timeout || (s_Starting && now - s_PreparingSince > c_StartTimeout)) {
			LeaveBecause("Lost the connection to " + s_PeerName + ".");
			return;
		}
		const auto identity = "identity\n" + GetPlayerName() + "\n" + GetOwnControlSchemeText() + "\n" + agreement;
		if (identity.size() > NetFragments::c_MaxPieces * NetFragments::c_LinkPieceBytes) {
			LeaveBecause("Your mod list is too long to send.");
			return;
		}
		if (!s_Starting && identity != s_LastIdentity && SendLobby(0, identity)) {
			s_LastIdentity = identity;
		}
	}
	// The guest initiates one comparison with the host for the first differing mod.
	for (int slot = 0; !s_Starting && slot < 4; ++slot) {
		if (!(s_Roster.occupied & (1 << slot)) || (IsHosting() ? slot == 0 : slot != 0)) {
			continue;
		}
		auto& check = s_Guests[slot].check;
		const auto& peer = slot ? s_Guests[slot].agreement : s_HostAgreement;
		const auto& name = s_Roster.GetPlayer(slot).name;
		if (check.done || peer.empty() || agreement == peer || (slot && check.incoming.empty())) {
			continue;
		}
		if (!check.files) {
			DescribeDisagreement(agreement, peer, name, &check.mod);
			if (check.mod.empty()) {
				continue;
			}
			const auto& mods = s_ModFileHashes.get();
			auto found = mods.find(check.mod);
			if (found == mods.end() || !found->second.hash) {
				check.done = true;
				continue;
			}
			check.files = &found->second;
		}
		check.Update(*s_Links, slot, name);
	}
	s_Links->Flush();
}

void NetLobby::HandleServerMessage(std::string_view datagram, const sockaddr_in& sender) {
	if (!IsFromServer(sender)) {
		return;
	}
	// Server notices can contain private keys. Never record the raw traffic.
	using Kind = NetLobbyServer::Reply::Kind;
	NetLobbyServer::Reply reply = NetLobbyServer::Parse(datagram);
	if (reply.What == Kind::None) {
		return;
	}
	const bool relayNotice = reply.What == Kind::RelayAsked || reply.What == Kind::Relayed;
	if (s_Links && (relayNotice || reply.What == Kind::Pair)) {
		s_Links->AcceptFrom(sender, datagram);
	}
	if (reply.What == Kind::Pair) {
		return;
	}
	if (!relayNotice && reply.What != Kind::Peer && reply.What != Kind::Hosted && reply.What != Kind::Expired && reply.What != Kind::YouAre) {
		Fuzzing::SaveSeed("lobby-server-message", std::string(datagram));
	}
	s_ServerAnswered = true;
	s_ServerAskedAt.reset();
	auto now = Clock::now();
	// Anything else that the server sends is not what this machine is waiting for, and is dropped.
	if (s_State == State::Browsing && reply.What == Kind::Games && reply.Page == s_ListingPage) {
		for (const NetLobbyServer::ListedGame& listed: reply.Games) {
			s_Listing.push_back({0, 0, listed.Name, listed.Activity, listed.Scene, listed.Full, true, listed.Occupied, listed.Capacity, c_SimVersion, listed.Code});
		}
		if (reply.More && s_ListingPage + 1 < c_ListPages) {
			SendToServer(s_ListSocket, NetLobbyServer::List(std::to_string(c_SimVersion), ++s_ListingPage), true);
			return;
		}
		// The whole list is in, and the online games that it doesn't have are gone.
		s_ListingPage = -1;
		s_HasOnlineListing = true;
		auto firstOnline = std::find_if(s_Games.begin(), s_Games.end(), [](const Game& game) { return game.Online; });
		s_Games.erase(firstOnline, s_Games.end());
		for (Game& game: s_Listing) {
			s_Games.push_back(std::move(game));
		}
		s_Listing.clear();
	} else if (s_State == State::Hosting && s_HostedReach != Reach::LAN) {
		auto introduction = std::find_if(s_Introductions.begin(), s_Introductions.end(), [&reply](const Introduction& introduced) { return introduced.Peer.Token == reply.Token; });
		if (reply.What == Kind::Expired) {
			// A rejection never acknowledges a refresh or evicts a confirmed player.
			if (reply.Secret != s_HostSecret || reply.Revision != s_HostRevision ||
			    reply.Revision < s_FirstRevision || reply.Revision <= s_Acknowledged) {
				return;
			}
			for (int slot = 1; slot < 4; ++slot) {
				const auto& guest = s_Guests[slot];
				if (guest.token == reply.Token && guest.pendingRevision && guest.pendingRevision <= reply.Revision) {
					if (!guest.relayed) {
						SendOnGameSocket(std::format("L reply\n{}\nexpired", guest.nonce), &guest.address);
					}
					RemoveGuest(slot);
					s_Error = "A join request expired. Ask the player to try again.";
					break;
				}
			}
		} else if (reply.What == Kind::Hosted) {
			if (!s_FirstRevision || reply.Revision < s_FirstRevision || reply.Revision > s_HostRevision || reply.Revision <= s_Acknowledged) {
				return;
			}
			if (s_HostSecret != "-" && s_HostSecret != reply.Secret) {
				// After eviction or a service restart an empty refresh creates a new
				// game. Verify its secret on a fresh revision before showing the code.
				// Never transfer players or pending introductions between games.
				if (s_Roster.occupied == 1 && !s_Starting && reply.Revision == s_HostRevision) {
					s_HostSecret = reply.Secret;
					s_HostedCode.clear();
					s_Introductions.clear();
					s_Released.clear();
					s_Acknowledged = 0;
					s_FirstRevision = s_HostRevision + 1;
					s_LastHostRequest.clear();
				}
				return;
			}
			if (!s_HostedCode.empty() && s_HostedCode != reply.Code) {
				return;
			}
			s_HostSecret = reply.Secret;
			s_HostedCode = reply.Code;
			s_Acknowledged = reply.Revision;
			for (auto& guest: s_Guests) {
				if (guest.pendingRevision <= s_Acknowledged) {
					guest.pendingRevision = 0;
				}
			}
			s_Released.erase(s_Released.begin(), s_Released.begin() + std::min<size_t>(s_Released.size(), 3));
			if (!s_Released.empty()) {
				s_FirstRevision = s_HostRevision + 1;
			}
		} else if (reply.What == Kind::Peer && reply.AsHost && reply.Code == s_HostedCode && introduction == s_Introductions.end()) {
			if (std::ranges::any_of(s_Revoked, [&](const Revoked& old) { return old.token == reply.Token; }) ||
			    std::ranges::any_of(s_Guests, [&](const Guest& guest) { return guest.token == reply.Token; })) {
				return;
			}
			if (s_Starting || s_Introductions.size() >= 3 || std::popcount(s_Roster.occupied) >= GetCapacity()) {
				Revoke(0, reply.Token);
				return;
			}
			s_Introductions.push_back({reply, now});
			g_ConsoleMan.PrintString("Lobby: the game server introduced a player.");
		} else if (reply.What == Kind::RelayAsked && introduction != s_Introductions.end()) {
			introduction->RelayIsAsked = true;
		} else if (reply.What == Kind::Relayed && introduction != s_Introductions.end()) {
			introduction->Relayed = true;
		}
	} else if (s_State == State::Joined && !s_JoinCode.empty()) {
		bool answersJoin = !s_Session && reply.Code == s_JoinCode;
		if (reply.What == Kind::Peer && !reply.AsHost && answersJoin) {
			s_Session = reply;
			s_SessionTime = now;
			s_LastSend = {};
			if (!reply.Name.empty()) {
				s_PeerName = reply.Name;
			}
			g_ConsoleMan.PrintString("Lobby: the game server introduced the host.");
		} else if (reply.What == Kind::NoGame && answersJoin) {
			LeaveBecause("No game has the code " + s_JoinCode + ".");
		} else if (reply.What == Kind::Mismatch && answersJoin) {
			LeaveBecause("This host uses a different multiplayer version.");
		} else if (reply.What == Kind::Full && answersJoin) {
			LeaveBecause(s_PeerName + "'s game is full.");
		} else if (reply.What == Kind::Relayed && s_RelayRequested && s_Session && reply.Token == s_Session->Token && !s_Links && !s_RelayedTime) {
			s_RelayedTime = now;
			s_LastSend = {};
			g_ConsoleMan.PrintString("Lobby: the game server relays what the two machines send each other.");
		}
	}
}

void NetLobby::UpdateHosting() {
	const auto now = Clock::now();
	const auto capacity = GetCapacity();
	if (!s_ServerAddress || capacity < 2) {
		return;
	}
	std::erase_if(s_Introductions, [&](const Introduction& intro) { return now - intro.Time > c_IntroductionTime; });
	// Cancel unused offers on launch or shrink. Keep the oldest offers that fit.
	int room = s_Starting ? 0 : capacity - std::popcount(s_Roster.occupied);
	std::vector<std::string> declined;
	const bool probe = now - s_LastPunch > c_PunchInterval;
	for (const Introduction& intro: s_Introductions) {
		const auto& peer = intro.Peer;
		auto guest = std::ranges::find(s_Guests, peer.Token, &Guest::token);
		if (guest != s_Guests.end()) {
			if (!s_Roster.GetPlayer(static_cast<int>(guest - s_Guests.begin())).name.empty()) {
				continue;
			}
		} else if (room-- <= 0) {
			declined.push_back(peer.Token);
			continue;
		}
		if (probe && !intro.Relayed) {
			if (!s_ForceRelay && !intro.RelayIsAsked && now - intro.Time < c_PunchTime) {
				for (const sockaddr_in& address: {peer.Public, peer.LAN}) {
					if (MaySendTo(address)) {
						SendOnGameSocket("L punch", &address);
					}
				}
			}
			if (intro.RelayIsAsked) {
				SendToServer(s_GameSocket, NetLobbyServer::Relay(peer.Key), false);
			}
		}
	}
	if (probe) {
		s_LastPunch = now;
	}
	for (const auto& token: declined) {
		Revoke(0, token);
	}

	// A lost acknowledgement can leave old releases queued while a new
	// group joins. Send them in protocol-sized batches and retire only on ACK.
	NetLobbyServer::Admission admission{s_Starting || std::popcount(s_Roster.occupied) >= capacity, capacity, {}, {}};
	admission.Released.assign(s_Released.begin(), s_Released.begin() + std::min<size_t>(s_Released.size(), 3));
	for (int slot = 1; slot < 4; ++slot) {
		if (s_Roster.occupied & (1 << slot)) {
			admission.Accepted.push_back(s_Guests[slot].token);
		}
	}
	auto request = [&](uint64_t revision) {
		return NetLobbyServer::Host(s_HostSecret, s_HostedReach == Reach::Online, std::to_string(c_SimVersion), GetPlayerName(),
		                            ShortPresetName(s_Setup.ActivityPreset), ShortPresetName(s_Setup.ScenePreset), GetOwnAddress(), revision, admission);
	};
	const bool changed = s_LastHostRequest.empty() || request(s_HostRevision) != s_LastHostRequest;
	const auto retry = s_HostSecret == "-" ? c_ServerAnswerTimeout : s_Starting ? c_JoinInterval : c_HostInterval;
	// Before the first acknowledgement another request creates a different game.
	if (s_LastHostRequest.empty() || (changed && s_HostSecret != "-") || now - s_LastHostRequestTime >= retry) {
		if (changed || s_HostSecret == "-") {
			s_FirstRevision = s_HostRevision + 1;
		}
		s_LastHostRequest = request(++s_HostRevision);
		s_LastHostRequestTime = now;
		SendToServer(s_GameSocket, s_LastHostRequest, true);
	}
}

void NetLobby::Update(Clock::time_point now) {
	char buffer[16384];
	TakeServerLookup();
	UpdateServerStatus();

	if (s_State == State::Browsing) {
		sockaddr_in sender{};
		socklen_t senderSize = sizeof(sender);
		for (int received; (received = NetSocket::ReceiveNow(s_AnnounceSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			std::string text(buffer, static_cast<size_t>(received));
			Fuzzing::SaveSeed("lobby-announce", text);
			HandleAnnouncement(text, sender);
		}
		for (auto game = s_Games.begin(); game != s_Games.end() && !game->Online;) {
			std::erase_if(game->Addresses, [&](const auto& path) { return now - path.heard > c_Timeout; });
			game = game->Addresses.empty() ? s_Games.erase(game) : std::next(game);
		}
		for (int received; s_ListSocket >= 0 && (received = NetSocket::ReceiveNow(s_ListSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			HandleServerMessage(std::string_view(buffer, static_cast<size_t>(received)), sender);
		}
		if (s_ListSocket >= 0 && s_ServerAddress && now - s_LastListing > c_ListInterval) {
			s_LastListing = now;
			s_ListingPage = 0;
			s_Listing.clear();
			SendToServer(s_ListSocket, NetLobbyServer::List(std::to_string(c_SimVersion), 0), true);
		}
	} else if (s_State == State::Hosting) {
		std::erase_if(s_Revoked, [&](const Revoked& old) { return now - old.time > c_IntroductionTime; });
		sockaddr_in sender{};
		socklen_t senderSize = sizeof(sender);
		for (int received; (received = NetSocket::ReceiveNow(s_GameSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			std::string_view datagram(buffer, static_cast<size_t>(received));
			if (datagram.size() > NetFragments::c_MaxDatagramSize) {
				continue;
			}
			if (datagram.starts_with("L hello\n") || (!IsOnline() && datagram.starts_with("L probe\n")) ||
			    (IsFromServer(sender) && datagram.starts_with(NetLobbyServer::c_DataPrefix) && datagram.size() > NetFragments::c_RelayHeaderBytes &&
			     datagram.substr(NetFragments::c_RelayHeaderBytes).starts_with("L hello\n"))) {
				if (!IsOnline()) {
					Fuzzing::SaveSeed("lobby-host", std::string(datagram));
				}
				HandleHostSide(std::string(datagram), sender);
			} else if (NetLobbyServer::IsServerMessage(datagram) && !datagram.starts_with(NetLobbyServer::c_DataPrefix)) {
				HandleServerMessage(datagram, sender);
			} else {
				s_Links->AcceptFrom(sender, datagram);
			}
		}
		UpdateRoster();
		if (s_HostedReach == Reach::LAN && !s_Starting && now - s_LastAnnouncement > c_AnnounceInterval && !s_Setup.ActivityPreset.empty()) {
			s_LastAnnouncement = now;
			const int occupied = std::popcount(s_Roster.occupied);
			const int capacity = GetCapacity();
			Announce(std::format("{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}", c_AnnounceMark, s_GamePort, occupied >= capacity ? 1 : 0,
			                     GetPlayerName().substr(0, 32), ShortPresetName(s_Setup.ActivityPreset).substr(0, 64),
			                     ShortPresetName(s_Setup.ScenePreset).substr(0, 64), c_SimVersion, occupied, capacity, s_LANID));
		} else if (s_HostedReach != Reach::LAN) {
			UpdateHosting();
		}
	} else if (s_State == State::Joined) {
		sockaddr_in sender{};
		socklen_t senderSize = sizeof(sender);
		for (int received; (received = NetSocket::ReceiveNow(s_GameSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			std::string_view datagram(buffer, static_cast<size_t>(received));
			if (NetLobbyServer::IsServerMessage(datagram) && !datagram.starts_with(NetLobbyServer::c_DataPrefix)) {
				HandleServerMessage(datagram, sender);
				if (s_State != State::Joined) {
					return;
				}
				continue;
			}
			if (s_Links) {
				s_Links->AcceptFrom(sender, datagram);
				continue;
			}
			if (datagram.size() > NetFragments::c_MaxDatagramSize) {
				continue;
			}
			if (s_RelayedTime) {
				if (!IsFromServer(sender) || !datagram.starts_with(NetLobbyServer::RelayHeader(s_Session->Token, s_Session->Key))) {
					continue;
				}
				datagram.remove_prefix(NetFragments::c_RelayHeaderBytes);
			} else if (s_JoinCode.empty()) {
				auto path = std::ranges::find_if(s_LANPaths, [&](const auto& p) { return IsSameAddress(sender, p.endpoint); });
				if (path == s_LANPaths.end()) {
					continue;
				}
				if (s_LANPaths.size() > 1) {
					constexpr std::string_view prefix = "L path\n";
					uint64_t challenge;
					if (datagram.starts_with(prefix) && ReadNumber(datagram.substr(prefix.size()), challenge) && path->Confirm(challenge)) {
						s_LANPaths.front() = *path;
						s_LANPaths.resize(1);
						s_JoinTime = now; // Probing must not use up the seat request's reply window.
					}
					continue;
				}
			} else if (s_RelayRequested || s_ForceRelay || IsFromServer(sender) || !s_Session ||
			           (!IsSameAddress(sender, s_Session->Public) && !IsSameAddress(sender, s_Session->LAN))) {
				continue;
			}
			if (!datagram.starts_with("L reply\n")) {
				continue;
			}
			const auto lines = SplitLines(std::string(datagram));
			if (lines.size() < 3 || lines[1] != std::to_string(s_JoinNonce)) {
				continue;
			}
			if (lines[2] == "expired") {
				LeaveBecause("Your join request expired. Try joining again.");
				return;
			}
			if (lines[2] == "full" || lines[2] == "version") {
				LeaveBecause(lines[2] == "full" ? s_PeerName + "'s game is full." : "This host uses a different multiplayer version.");
				return;
			}
			int slot;
			uint64_t session;
			if (lines.size() == 4 && ReadNumber(lines[2], slot) && slot >= 1 && slot < 4 && ReadNumber(lines[3], session) && session) {
				s_LocalPlayer = slot;
				s_Links.emplace(slot, s_GameSocket);
				if (!s_Links->Bind(0, sender, session) || (s_RelayedTime && !s_Links->SetRelay(0, s_Session->Token, s_Session->Key))) {
					LeaveBecause("Could not establish the host link.");
					return;
				}
				if (s_Session) {
					s_Links->SetService(*s_ServerAddress, s_ForceRelay);
					s_Links->AddOffer(0, *s_Session);
				}
			}
		}
		if (s_Links) {
			UpdateRoster();
			return;
		}
		auto joinText = [] {
			return std::format("L hello\n{}\n{}\n{}", c_SimVersion, s_JoinNonce, s_Session ? s_Session->Token : std::to_string(s_LANID));
		};
		// The host's introduction can be lost independently of ours. Repeating
		// join from the same socket asks for both notices under the same token.
		if (!s_JoinCode.empty() && !s_RelayedTime && s_ServerAddress && now - s_LastJoin > c_JoinInterval) {
			s_LastJoin = now;
			SendToServer(s_GameSocket, NetLobbyServer::Join(s_JoinCode, GetOwnAddress(), std::to_string(c_SimVersion)), !s_Session);
		}
		if (!s_JoinCode.empty() && !s_Session) {
			if (s_ServerLookupFailed || now - s_JoinTime > c_ServerAnswerTimeout) {
				LeaveBecause(c_CantReachServer);
			}
			return;
		} else if (!s_JoinCode.empty() && !s_RelayedTime) {
			if (now - s_SessionTime > c_PunchTime + c_RelayTimeout) {
				LeaveBecause("Can't connect to " + s_PeerName + ".");
			} else if (now - s_LastSend > c_PunchInterval) {
				s_LastSend = now;
				if (s_RelayRequested || s_ForceRelay || now - s_SessionTime > c_PunchTime) {
					// A delayed direct answer would strand an idle relay. Its expiry
					// would then remove this guest's confirmed session on the server.
					s_RelayRequested = true;
					SendToServer(s_GameSocket, NetLobbyServer::Relay(s_Session->Key), false);
				} else {
					const std::string text = joinText();
					for (const sockaddr_in& address: {s_Session->Public, s_Session->LAN}) {
						if (MaySendTo(address)) {
							SendOnGameSocket(text, &address);
						}
					}
				}
			}
			return;
		} else if (s_RelayedTime && now - *s_RelayedTime > c_RelayTimeout) {
			LeaveBecause("Can't connect to " + s_PeerName + ".");
			return;
		} else if (s_JoinCode.empty() && s_JoinTime == Clock::time_point{}) {
			// Start at the first attempt, even if the socket rejects the send.
			s_JoinTime = now;
		} else if (s_JoinCode.empty() && now - s_JoinTime > c_Timeout) {
			g_ConsoleMan.PrintString(std::format("Lobby: sent {} LAN join requests and {} route probes without a valid join reply.", s_LANRequestsSent, s_LANProbesSent));
			const bool sent = s_LANPaths.size() > 1 ? s_LANProbesSent > 0 : s_LANRequestsSent > 0;
			LeaveBecause(sent ? "No LAN reply. Check both firewalls or try an online code." : "Couldn't send a LAN join request. Check your network.");
			return;
		}
		// Different guest interfaces can have different source IPs. Reserve a slot on only one.
		if (s_LANPaths.size() > 1) {
			for (auto& path: s_LANPaths) {
				if (path.Challenge(now) && SendOnGameSocket(std::format("L probe\n{}\n{}", s_LANID, path.nonce), &path.endpoint)) {
					++s_LANProbesSent;
				}
			}
			return;
		}
		if (s_LastSend == Clock::time_point{} || now - s_LastSend > c_SendInterval) {
			s_LastSend = now;
			if (s_RelayedTime) {
				SendToServer(s_GameSocket, NetLobbyServer::RelayHeader(s_Session->Token, s_Session->Key) + joinText(), false);
			} else if (!s_LANPaths.empty() && SendOnGameSocket(joinText(), &s_LANPaths.front().endpoint)) {
				++s_LANRequestsSent;
			}
		}
	}
}

std::optional<uint64_t> NetLobby::SceneAgreement(const Scene& scene) {
	const auto name = scene.GetModuleAndPresetName();
	const auto hash = HashSceneSources(name, SceneSources(scene));
	if (s_State == State::Playing) {
		if (name != s_Setup.ScenePreset || s_ReadyGeneration != DataModule::SceneGeneration() ||
		    s_SceneCheck.selected != name || !s_SceneCheck.result || *s_SceneCheck.result != hash) {
			return std::nullopt;
		}
	}
	return hash;
}

std::string NetLobby::GetAgreementText() {
	std::ostringstream text;
	if (IsJoined() || IsHosting()) {
		text << s_SceneCheck.Poll(s_Setup);
	}
	text << "game version\t" << c_VersionString << "\n";
	text << "multiplayer version\t" << c_SimVersion << "\n";
	// Windows builds use a different math runtime.
#ifdef _WIN32
	// The 32-bit and 64-bit runtimes have math functions of their own, too.
	text << "system\tWindows " << sizeof(void*) * 8 << "-bit\n";
#else
	text << "system\tmacOS or Linux\n";
#endif
	// shortcut: mouse positions are shared in game pixels, so both games have to be as many across. Share them in scene units to let this go.
	text << "game resolution\t" << g_WindowMan.GetResX() << " x " << g_WindowMan.GetResY() << "\n";
	text << "setting DeltaTime\t" << g_TimerMan.GetDeltaTimeSecs() << "\n";
	text << "setting EnableCrabBombs\t" << g_SettingsMan.CrabBombsEnabled() << "\n";
	text << "setting CrabBombThreshold\t" << (g_SettingsMan.CrabBombsEnabled() ? g_SettingsMan.GetCrabBombThreshold() : 0) << "\n";
	text << "setting AutomaticGoldDeposit\t" << g_SettingsMan.GetAutomaticGoldDeposit() << "\n";
	text << "setting DisableLuaJIT\t" << g_SettingsMan.DisableLuaJIT() << "\n";
	text << "setting RecommendedMOIDCount\t" << g_SettingsMan.RecommendedMOIDCount() << "\n";
	text << "setting PathFinderGridNodeSize\t" << g_SettingsMan.GetPathFinderGridNodeSize() << "\n";
	text << "setting AIUpdateInterval\t" << g_SettingsMan.GetAIUpdateInterval() << "\n";
	text << "setting Lua state count\t" << g_LuaMan.GetThreadedScriptStates().size() << "\n";
	text << "setting EnableLuaDebugging\t" << g_SettingsMan.EnableLuaDebugging() << "\n";
	text << "setting SubPieMenuHoverOpenDelay\t" << g_SettingsMan.GetSubPieMenuHoverOpenDelay() << "\n";
	text << "setting ScrapCompactingHeight\t" << g_SceneMan.GetScrapCompactingHeight() << "\n";
	text << "setting EnableParticleSettling\t" << g_MovableMan.IsParticleSettlingEnabled() << "\n";
	text << "setting EnableMOSubtraction\t" << g_MovableMan.IsMOSubtractionEnabled() << "\n";
	text << "setting MaxUnheldItems\t" << g_MovableMan.GetMaxDroppedItems() << "\n";
	std::set<std::string> globalScripts;
	for (const auto& [scriptName, enabled]: g_SettingsMan.GetEnabledGlobalScriptMap()) {
		// Settings can retain scripts from disabled or removed mods. Lookup can fall back to another module.
		const auto* script = enabled ? g_PresetMan.GetEntityPreset("GlobalScript", scriptName) : nullptr;
		if (script && script->GetModuleAndPresetName() == scriptName) {
			globalScripts.insert(scriptName);
		}
	}
	for (const std::string& scriptName: globalScripts) {
		text << "global script " << scriptName << "\ton\n";
	}
	// A mod's files go in too, since two copies of a mod with the same name and version can differ (a Mappack particle did, in alpha 19). Until they're hashed, that is said instead, rather than holding up the lobby.
	StartHashingModFiles();
	bool modFilesHashed = s_ModFileHashes.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
	if (!modFilesHashed) {
		text << c_CheckingModFilesLine << "\tyes\n";
	}
	std::string moduleOrder;
	for (int module = 0; module < g_PresetMan.GetTotalModuleCount(); ++module) {
		const DataModule* dataModule = g_PresetMan.GetDataModule(module);
		if (dataModule && !dataModule->IsUserdata()) {
			text << "mod " << dataModule->GetFileName() << "\tversion " << dataModule->GetVersionNumber();
			// Six hex digits tell copies apart well enough and keep a long mod list inside the lobby message.
			if (modFilesHashed) {
				text << ", copy " << std::format("{:06x}", s_ModFileHashes.get().at(dataModule->GetFileName()).hash & 0xFFFFFF);
			}
			text << "\n";
			moduleOrder += dataModule->GetFileName() + " ";
		}
	}
	// Which mod comes before which decides the numbers that the game knows them by.
	text << "mod loading order\t" << moduleOrder << "\n";
	// For trying messages longer than a datagram.
	if (const char* pad = std::getenv("CCCP_NET_AGREEMENT_PAD")) {
		text << "test pad\t" << std::string(static_cast<size_t>(std::clamp(std::atoi(pad), 0, 8000)), 'x') << "\n";
	}
	return text.str();
}

bool NetLobby::CheckModFilesAgreement() {
	bool allPassed = true;
	auto expect = [&allPassed](const char* name, bool passed) {
		if (!passed) {
			std::cerr << "Mod files case " << name << " failed." << std::endl;
			allPassed = false;
		}
	};
	std::filesystem::path folder = std::filesystem::temp_directory_path() / std::format("cccp-mod-hash-check-{}", std::random_device()());
	std::filesystem::create_directories(folder / "Effects");
	auto write = [&folder](const char* file, const char* text) { std::ofstream(folder / file, std::ios::binary) << text; };
	write("Index.ini", "DataModule\n\tModuleName = Check\n");
	write("Effects/Blast.wav", "sound");
	std::set<std::string> filesRead{Utf8Path(folder / "Index.ini")};
	auto original = HashModFiles(Utf8Path(folder), filesRead);
	write("Effects/Blast.wav", "other sound");
	expect("sound left out", HashModFiles(Utf8Path(folder), filesRead).hash == original.hash);
	write("Settings.ini", "Volume = 3\n");
	expect("INI that wasn't loaded left out", HashModFiles(Utf8Path(folder), filesRead).hash == original.hash);
	write("Index.ini", "DataModule\r\n\tModuleName = Check\r\n");
	expect("line endings left out", HashModFiles(Utf8Path(folder), filesRead).hash == original.hash);
	write("Index.ini", "DataModule\n\tModuleName = Changed\n");
	auto changedFiles = HashModFiles(Utf8Path(folder), filesRead);
	expect("loaded INI counted", changedFiles.hash != original.hash);
	auto compare = [&](const ModFiles& a, const ModFiles& b) {
		NetLinks host, guest(1);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(1234);
		expect("bind mod checks", host.Bind(1, address, 1) && guest.Bind(0, address, 1));
		host.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return guest.Accept(0, wire); });
		guest.SetSender([&](int, const sockaddr_in&, std::string_view wire) { return host.Accept(1, wire); });
		ModCheck left, right;
		left.mod = right.mod = "Mappack.rte";
		left.files = &a;
		right.files = &b;
		for (int round = 0; round < 10 && !right.done; ++round) {
			right.Update(guest, 0, "Host");
			guest.Flush();
			if (auto request = host.Take(Channel::Control)) {
				left.incoming = request->payload;
				left.Update(host, 1, "Guest");
				host.Flush();
			}
			if (auto reply = guest.Take(Channel::Control)) {
				right.incoming = reply->payload;
			}
		}
		expect("both peers diagnosed", left.done && right.done);
		return std::pair{left.detail, right.detail};
	};
	expect("changed INI named", compare(original, changedFiles).first == "Mappack.rte/Index.ini differs from Guest's copy.");
	write("Effects/Extra.lua", "return 1");
	const auto extra = HashModFiles(Utf8Path(folder), filesRead);
	auto missing = compare(changedFiles, extra);
	expect("extra file attributed", missing.first == "You are missing Mappack.rte/Effects/Extra.lua." && missing.second == "Host is missing Mappack.rte/Effects/Extra.lua.");
	write("Index.ini", "DataModule\n\tSupportedGameVersion = 7.0.0\n\tVersion = 1\n");
	const auto supported = HashModFiles(Utf8Path(folder), filesRead, "7.0.0");
	write("Index.ini", "DataModule\r\n\tSupportedGameVersion=7.0.1\r\n\tVersion = 1\r\n");
	const auto patched = HashModFiles(Utf8Path(folder), filesRead, "7.0.1");
	expect("loaded version metadata only", supported.hash == patched.hash && supported.prefixes == patched.prefixes);
	expect("unverified version counted", HashModFiles(Utf8Path(folder), filesRead, "7.0.0").hash != supported.hash);
	write("Effects/Extra.lua", "return 2");
	expect("metadata doesn't mask changed Lua", compare(supported, HashModFiles(Utf8Path(folder), filesRead, "7.0.1")).first == "Mappack.rte/Effects/Extra.lua differs from Guest's copy.");
	write("Effects/Extra.lua", "return 1");
	write("Index.ini", "DataModule\n\tSupportedGameVersion = 7.0.1\n\tVersion = 2\n");
	expect("mod version counted", HashModFiles(Utf8Path(folder), filesRead, "7.0.1").hash != supported.hash);
	ModFiles many;
	for (int i = 0; i < 1634; ++i) {
		many.prefixes.emplace_back(std::format("Scenes/{:04}.png", i), i);
	}
	auto edited = many;
	for (size_t i = 1500; i < edited.prefixes.size(); ++i) {
		++edited.prefixes[i].second;
	}
	expect("first changed image in large mod", compare(many, edited).second == "Mappack.rte/Scenes/1500.png differs from Host's copy.");
	edited = many;
	edited.prefixes.pop_back();
	expect("missing last file", compare(many, edited).second == "You are missing Mappack.rte/Scenes/1633.png.");
	expect("unsafe paths", !ModCheck::ValidPath("../outside") && !ModCheck::ValidPath("a\nb"));
	// Parse a tiny real module. This check runs before the usual managers are
	// constructed and exits before normal game startup.
	PresetMan::Construct();
	TimerMan::Construct();
	const auto cwd = std::filesystem::current_path();
	const auto caseSensitive = System::FilePathsCaseSensitive();
	System::EnableFilePathCaseSensitivity(false);
	std::filesystem::current_path(folder);
	std::filesystem::create_directories("Userdata/UserScenes.rte");
	const std::string scene = "UserScenes.rte/Cliffs";
	write("Userdata/UserScenes.rte/Index.ini", "DataModule\n\tIncludeFile = UserScenes.rte/Base.ini\n\tIncludeFile = UserScenes.rte/Object.ini\n\tIncludeFile = UserScenes.rte/Derived.ini\n");
	write("Userdata/UserScenes.rte/Base.ini", "AddScene = Scene\n\tPresetName = Hills\n\tTerrain = SLTerrain\n\t\tBackgroundTexture = ContentFile\n\t\t\tFilePath = UserScenes.rte/ground.png\n");
	write("Userdata/UserScenes.rte/Object.ini", "AddTerrainObject = TerrainObject\n\tPresetName = Wall\n\tGoldValue = 2\n");
	const char* definition = "AddScene = Scene\n\tCopyOf = Hills\n\tPresetName = Cliffs\n\tPlaceSceneObject = TerrainObject\n\t\tCopyOf = Wall\nIncludeFile = UserScenes.rte/Shared.ini\n";
	write("Userdata/UserScenes.rte/Derived.ini", definition);
	write("Userdata/UserScenes.rte/Shared.ini", "ModuleName = Sample\n");
	write("Userdata/UserScenes.rte/ground.png", "pixels");
	auto fingerprint = [&]() -> SceneHash {
		g_PresetMan.Destroy();
		expect("load scene module", g_PresetMan.LoadDataModule(c_UserScenesModuleName, false, true));
		auto derived = dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", scene));
		expect("parsed derived scene", derived != nullptr);
		return derived ? SceneAgreement(*derived) : std::nullopt;
	};
	const auto first = fingerprint();
	// Replace the path after Reader opened A, before it reads the first property.
	// Agreement must identify the parsed A and reject the replacement B.
	{
		const auto path = "Userdata/UserScenes.rte/Swapped.ini";
		write(path, "ModuleName = Original\n");
		write("New.ini", "ModuleName = Replacement\n");
		Reader reader(path, false, [&](std::string, bool) { std::filesystem::rename("New.ini", path); });
		const auto source = Reader::LoadedSource(path);
		expect("replacement after open", reader.ReadPropName() == "ModuleName" && reader.ReadPropValue() == "Original" &&
		       source && source->LoadedHash && !HashSceneSources(scene, {source}));
		write(path, "ModuleName = Original\n");
		expect("restored parsed source", source && HashSceneSources(scene, {source}));
	}
	write("Userdata/UserScenes.rte/Other.ini", "AddScene = Scene\n");
	const auto unrelatedEdit = fingerprint();
	write("Userdata/UserScenes.rte/Derived.ini", "AddScene = Scene\r\n\tCopyOf = Hills\r\n\tPresetName = Cliffs\r\n\tPlaceSceneObject = TerrainObject\r\n\t\tCopyOf = Wall\r\nIncludeFile = UserScenes.rte/Shared.ini\r\n");
	expect("scope", first && first == unrelatedEdit && first == fingerprint());
	auto changed = [&] {
		const auto edited = fingerprint();
		return edited && edited != first;
	};
	write("Userdata/UserScenes.rte/Derived.ini", ("// new version\n" + std::string(definition)).c_str());
	expect("defining INI", changed());
	write("Userdata/UserScenes.rte/Derived.ini", definition);
	write("Userdata/UserScenes.rte/Shared.ini", "ModuleName = Changed\n");
	expect("included INI", changed());
	write("Userdata/UserScenes.rte/Shared.ini", "ModuleName = Sample\n");
	auto derived = dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", scene));
	expect("loaded include changed on disk", derived && !SceneAgreement(*derived));
	write("Userdata/UserScenes.rte/ground.png", "pixels\r");
	expect("inherited raw image", changed());
	write("Userdata/UserScenes.rte/ground.png", "pixels");
	write("Userdata/UserScenes.rte/Object.ini", "AddTerrainObject = TerrainObject\n\tPresetName = Wall\n\tGoldValue = 3\n");
	const auto placed = fingerprint();
	expect("placed terrain", placed && placed != first);
	SceneCheck check;
	Setup selection;
	selection.ScenePreset = scene;
	auto pending = check.Poll(selection);
	expect("pending", !Agrees(pending, pending) && check.pending.valid());
	if (check.pending.valid()) {
		check.pending.wait();
		++selection.Revision;
		expect("old result discarded", check.Poll(selection) == pending);
		if (check.pending.valid()) {
			check.pending.wait();
		}
		expect("ready after check", check.Poll(selection) == SceneLine(scene, placed));
	}
	auto select = [&](const std::string& name) {
		selection.ScenePreset = name;
		++selection.Revision;
		auto line = check.Poll(selection);
		while (check.pending.valid()) {
			check.pending.wait();
			line = check.Poll(selection);
		}
		return line;
	};
	select("UserScenes.rte/Hills");
	std::filesystem::remove("Userdata/UserScenes.rte/ground.png");
	expect("reselect deleted asset", select(scene) == SceneLine(scene, std::nullopt));
	select("UserScenes.rte/Hills");
	write("Userdata/UserScenes.rte/ground.png", "pixels");
	expect("reselect restored asset", select(scene) == SceneLine(scene, placed));
	expect("reload guidance", DescribeDisagreement(SceneLine(scene, std::nullopt), SceneLine(scene, placed), "Host").find("Reload") != std::string::npos);
	std::filesystem::remove("Userdata/UserScenes.rte/ground.png");
	const auto missingA = fingerprint(), missingB = fingerprint();
	const auto failed = SceneLine(scene, missingA);
	expect("missing", !missingA && !missingB && !Agrees(failed, failed));
	expect("reload invalidates ready", check.Poll(selection) == pending);
	if (check.pending.valid()) {
		check.pending.wait();
		expect("reload failed", check.Poll(selection) == failed);
	}
	write("Userdata/UserScenes.rte/ground.bmp", "alternate");
	const auto fallback = fingerprint();
	write("Userdata/UserScenes.rte/ground.bmp", "changed");
	const auto newFallback = fingerprint();
	expect("alternate extension", fallback && newFallback && newFallback != fallback);
	// A real indexed bitmap lets TerrainDebris exercise the frame loader
	// before any renderer or palette manager has been constructed.
	auto frame = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_INDEX8);
	SDL_CreateSurfacePalette(frame);
	SDL_FillSurfaceRect(frame, nullptr, 1);
	expect("first frame", SDL_SaveBMP(frame, "Userdata/UserScenes.rte/rock000.bmp"));
	expect("second frame", SDL_SaveBMP(frame, "Userdata/UserScenes.rte/rock001.bmp"));
	SDL_DestroySurface(frame);
	write("Userdata/UserScenes.rte/Base.ini", "AddScene = Scene\n\tPresetName = Hills\n\tTerrain = SLTerrain\n\t\tAddTerrainDebris = TerrainDebris\n\t\t\tDebrisFile = ContentFile\n\t\t\t\tFilePath = UserScenes.rte/rock.bmp\n\t\t\tDebrisPieceCount = 2\n");
	const auto numbered = fingerprint();
	expect("numbered only", numbered.has_value());
	write("Userdata/UserScenes.rte/rock.bmp", "unused");
	const auto withLiteral = fingerprint();
	expect("unused literal", withLiteral && withLiteral == numbered);
	std::ofstream("Userdata/UserScenes.rte/rock001.bmp", std::ios::app) << "extra";
	const auto newFrame = fingerprint();
	expect("second frame counted", newFrame && newFrame != withLiteral);
	expect("named scene", DescribeDisagreement(SceneLine(scene, first), SceneLine(scene, 42), "Host").find("Cliffs") != std::string::npos);
	NetRoster roster;
	roster.Join(123, 2);
	const auto previous = roster.GetSetup();
	expect("ready", roster.Ready(123, previous.Revision, true));
	roster.ResetReady();
	expect("stale revision", !roster.ready && !roster.Ready(123, previous.Revision, true) && !MatchesReadySetup(previous, roster.GetSetup()));
	expect("Alpha 33 protocol", !AcceptsVersion(30) && AcceptsVersion(31) && !AcceptsVersion(32));
	g_PresetMan.Destroy();
	System::EnableFilePathCaseSensitivity(caseSensitive);
	std::filesystem::current_path(cwd);
	std::filesystem::remove_all(folder);

	std::string ownText = "mod Mappack.rte\tversion 1, copy 00a1b2\n";
	const auto superset = ownText + "mod Extra.rte\tversion 1, copy 123456\nglobal script Extra.rte/Foo\ton\n";
	expect("extra loaded mod", !Agrees(superset, ownText) && DescribeDisagreement(superset, ownText, "Host").find("Disable Extra.rte") != std::string::npos);
	expect("required mod", DescribeDisagreement(ownText, superset, "Host").find("Extra.rte") != std::string::npos);
	expect("platform mismatch", DescribeDisagreement("system\tmacOS or Linux\n", "system\tWindows 64-bit\n", "Renkar").find("different system") != std::string::npos);
	expect("resolution mismatch", DescribeDisagreement("game resolution\t960 x 540\n", "game resolution\t640 x 360\n", "Renkar").find("different game resolution") != std::string::npos);
	expect("simulation version", DescribeDisagreement("multiplayer version\t31\n", "multiplayer version\t30\n", "Renkar").find("different multiplayer version") != std::string::npos);
	expect("unfinished agreement", !Agrees("checking mod files\tyes\n", "checking mod files\tyes\n"));
	expect("waiting for identity", DescribeDisagreement(ownText, "", "") == "Waiting for compatibility checks.");
	std::string differingMod;
	expect("names the mod", DescribeDisagreement(ownText, "mod Mappack.rte\tversion 1, copy 00c3d4\n", "Renkar", &differingMod) == "Comparing Mappack.rte files with Renkar.");
	expect("selects the differing mod", differingMod == "Mappack.rte");
	expect("waits for the other's hashes", DescribeDisagreement(ownText, c_CheckingModFilesLine + "\tyes\nmod Mappack.rte\tversion 1\n", "Renkar") == "Renkar is still checking their mods' files.");
	return allPassed;
}

std::string NetLobby::DescribeDisagreement(const std::string& ownText, const std::string& peerText, const std::string& peerName, std::string* differingMod) {
	if (differingMod) {
		differingMod->clear();
	}
	if (Agrees(ownText, peerText)) {
		return "";
	}
	if (peerText.empty()) {
		return "Waiting for compatibility checks.";
	}
	auto readValues = [](const std::string& text) {
		std::map<std::string, std::string> values;
		for (const std::string& line: SplitLines(text)) {
			if (size_t tab = line.find('\t'); tab != std::string::npos) {
				values[line.substr(0, tab)] = line.substr(tab + 1);
			}
		}
		return values;
	};
	std::map<std::string, std::string> ownValues = readValues(ownText);
	std::map<std::string, std::string> peerValues = readValues(peerText);
	if (peerValues.empty()) {
		return peerName + " has a version of the game that can't play with yours.";
	}
	if (ownValues.contains("checking scene") || peerValues.contains("checking scene")) {
		return "Checking the selected map.";
	}
	if (ownValues.contains("scene") &&
	    (ownValues.contains("invalid scene") || peerValues.contains("invalid scene") ||
	     ownValues["scene copy"] != peerValues["scene copy"] || ownValues["scene"] != peerValues["scene"])) {
		const auto map = ShortPresetName(ownValues["scene"]).substr(0, 80);
		if (ownValues.contains("invalid scene")) {
			return "Cannot verify " + map + ". Reload the game after saving or installing the map.";
		}
		return map + (IsHosting() ? " differs from " + peerName + "'s copy." : " differs from the host's copy.") + " Install the same map version.";
	}
	if (ownValues.contains(c_CheckingModFilesLine)) {
		return "Checking your mods' files.";
	}
	if (peerValues.contains(c_CheckingModFilesLine)) {
		return peerName + " is still checking their mods' files.";
	}
	// The other machine is not to be trusted with how much text it gets shown.
	auto shown = [](const std::string& text) { return text.substr(0, 48); };
	// A mod can also add global scripts. Resolve the mod list first.
	for (const auto& [key, value]: ownValues) {
		if (key.starts_with("mod ") && key != "mod loading order" && !peerValues.contains(key)) {
			const auto mod = shown(key.substr(4));
			return IsHosting() ? peerName + " needs to install or enable " + mod + " and restart." : "Disable " + mod + " in Mod Manager and restart to match the host.";
		}
	}
	for (const auto& [key, value]: peerValues) {
		if (key.starts_with("mod ") && key != "mod loading order" && !ownValues.contains(key)) {
			const auto mod = shown(key.substr(4));
			return IsHosting() ? peerName + " needs to disable " + mod + " and restart." : "Install or enable " + mod + " and restart to match the host.";
		}
	}
	// What only one of the two has comes first, since a mod that one is missing also throws off the loading order.
	for (const auto& [name, value]: ownValues) {
		if (!peerValues.contains(name)) {
			return "You have the " + shown(name) + ", and " + peerName + " doesn't.";
		}
	}
	for (const auto& [name, value]: peerValues) {
		if (!ownValues.contains(name)) {
			return peerName + " has the " + shown(name) + ", and you don't.";
		}
	}
	for (const auto& [name, value]: ownValues) {
		if (const std::string& peerValue = peerValues.at(name); value != peerValue) {
			if (name.starts_with("mod ") && name != "mod loading order") {
				if (differingMod) {
					*differingMod = name.substr(4);
				}
				return "Comparing " + shown(name.substr(4)) + " files with " + peerName + ".";
			}
			if (value.size() > 24 || peerValue.size() > 24) {
				return "You and " + peerName + " have a different " + shown(name) + ".";
			}
			return "You and " + peerName + " have a different " + shown(name) + ": yours is " + value + ", theirs is " + peerValue + ".";
		}
	}
	return "";
}

std::string NetLobby::GetDisagreement() {
	if (!s_HasPeer || (!IsHosting() && !IsJoined())) {
		return "";
	}
	if (s_Setup.Difficulty < Activity::MinDifficulty || s_Setup.Difficulty > Activity::MaxDifficulty ||
	    s_Setup.StartingGold < 0 || s_Setup.StartingGold > 1000000000 ||
	    std::ranges::any_of(s_Setup.TeamAISkills, [](int skill) { return skill < Activity::MinSkill || skill > Activity::UnfairSkill; })) {
		return "The host sent invalid game settings.";
	}
	const auto own = GetAgreementText();
	const auto& local = s_Roster.GetPlayer(s_LocalPlayer);
	if (local.scheme != GetOwnControlSchemeText() || local.name != GetPlayerName()) {
		return "Waiting for your controls.";
	}
	for (int slot = 0; slot < 4; ++slot) {
		if (!(s_Roster.occupied & (1 << slot)) || slot == s_LocalPlayer) {
			continue;
		}
		const auto& player = s_Roster.GetPlayer(slot);
		if (IsHosting() || !slot) {
			const auto& peer = slot ? s_Guests[slot].agreement : s_HostAgreement;
			if (!Agrees(own, peer)) {
				std::string mod;
				const auto difference = DescribeDisagreement(own, peer, player.name, &mod);
				const auto& check = s_Guests[slot].check;
				if (!mod.empty() && mod == check.mod && check.done) {
					return check.detail.empty() ? "Could not compare " + mod.substr(0, 48) + " files with " + player.name + "." : check.detail;
				}
				return difference.empty() ? "Checking game compatibility." : difference;
			}
		}
		if (!player.compatible) {
			return "Waiting for " + player.name + " to match the host's game.";
		}
	}
	return local.compatible ? "" : "Waiting for compatibility checks.";
}

int NetLobby::GetOwnDevice() {
	return s_LobbyControls ? s_LobbyControls->GetDevice() : g_UInputMan.GetControlScheme(Players::PlayerOne)->GetDevice();
}

bool NetLobby::HasPlayerName() {
	const std::string& name = g_SettingsMan.GetPlayerNetworkName();
	return !name.empty() && name != "Dummy";
}

std::string NetLobby::GetPlayerName() {
	std::string name;
	if (const char* testName = std::getenv("CCCP_NET_NAME")) {
		name = testName; // For trying things out with two games on one machine, which would both be called the same.
	} else if (HasPlayerName()) {
		name = g_SettingsMan.GetPlayerNetworkName();
	}
	name = SettingsMan::PlayerNameSafe(name);
	if (!name.empty()) {
		return name;
	}

	// Pair a stock location with a unit or piece of gear once per process, outside the simulation RNG.
	static const auto fallback = [] {
		constexpr std::string_view places[] = {
		    "Alezer", "Bessor", "Burraki", "Buskur", "Croco", "Danosia", "Dvorak", "Eleann",
		    "Irthan", "Isoun", "Ketanot", "Kyndal", "Metra", "Monsual", "Imdunt", "Zyss",
		    "Niylar", "Oshqi", "Paeterra", "Rackur", "Rayvord", "Rhias", "Slodran", "Tithur",
		    "Treadur", "Turon", "Vesod", "Volar", "Yskely", "Zekarra", "Maginot", "Doainar"};
		constexpr std::string_view callsigns[] = {
		    "Bandit", "Brain", "Clone", "Commander", "Dummy", "Hivemind", "Jumper", "Raider",
		    "Ronin", "Medic", "Sniper", "Skeleton", "Warrior", "Whitebot", "Crab", "MegaCrab",
		    "Drone", "Turret", "Rocklet", "Dropship", "Digger", "Gunsword", "Blaster", "Lancer",
		    "Rocket", "Mauler", "Boomstick", "Pulsar", "Nailgun", "Shovel", "Dreadnought", "Engineer"};
		const auto roll = NewID();
		return std::format("{}{}", places[roll % std::size(places)], callsigns[(roll / std::size(places)) % std::size(callsigns)]);
	}();
	return fallback;
}

void NetLobby::SetPlayerName(const std::string& name) {
	std::string clean = SettingsMan::PlayerNameSafe(name);
	if (clean.empty() || clean == GetPlayerName()) {
		return;
	}
	g_SettingsMan.SetPlayerNetworkName(clean);
	g_SettingsMan.UpdateSettingsFile();
}

std::string NetLobby::GetServerAddressText() {
	const char* fromEnvironment = std::getenv("CCCP_LOBBY_SERVER");
	std::string text = (fromEnvironment != nullptr && *fromEnvironment != '\0') ? std::string(fromEnvironment) : g_SettingsMan.GetLobbyServerAddress();
	// "-" is no server, which keeps test runs off the public one.
	return text == "-" ? "" : text;
}

std::string NetLobby::GetOwnControlsName() {
	int device = GetOwnDevice();
	return device == InputDevice::DEVICE_KEYB_ONLY ? "Keyboard" : (device == InputDevice::DEVICE_MOUSE_KEYB ? "Mouse + Keys" : "Gamepad");
}

void NetLobby::CycleOwnControls() {
	const InputScheme& configured = *g_UInputMan.GetControlScheme(Players::PlayerOne);
	int next = GetOwnDevice();
	do {
		next = (next + 1) % InputDevice::DEVICE_COUNT;
	} while (next >= InputDevice::DEVICE_GAMEPAD_1 && !g_UInputMan.JoystickActive(next - InputDevice::DEVICE_GAMEPAD_1));

	if (next == configured.GetDevice()) {
		s_LobbyControls.reset();
		return;
	}
	auto& scheme = s_LobbyControls.emplace();
	// Reuse this machine's bindings for the chosen device when another local player has configured it.
	for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
		const InputScheme& local = *g_UInputMan.GetControlScheme(player);
		if (local.GetDevice() == next) {
			scheme.Create(local);
			return;
		}
	}
	scheme.SetDevice(static_cast<InputDevice>(next));
	scheme.SetPreset(next == InputDevice::DEVICE_KEYB_ONLY ? InputScheme::PresetWASDKeys : (next == InputDevice::DEVICE_MOUSE_KEYB ? InputScheme::PresetMouseWASDKeys : InputScheme::PresetGenericDualAnalog));
}

bool NetLobby::HasContentFor(const Setup& setup) {
	return dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset(setup.ActivityClass, setup.ActivityPreset)) && g_PresetMan.GetEntityPreset("Scene", setup.ScenePreset);
}

bool NetLobby::LaunchGame() {
	const GameActivity* activityPreset = dynamic_cast<const GameActivity*>(g_PresetMan.GetEntityPreset(s_Setup.ActivityClass, s_Setup.ActivityPreset));
	const Scene* scene = dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", s_Setup.ScenePreset));
	if (!s_GameIsToStart || s_ReadyGeneration != DataModule::SceneGeneration() || !activityPreset || !scene || !s_Roster.CanStart(*activityPreset) ||
	    !MatchesReadySetup(s_Roster.GetSetup(), s_Setup) || !GetDisagreement().empty()) {
		return false;
	}

	// Every machine builds the activity in identical slot and team order.
	GameActivity* gameActivity = dynamic_cast<GameActivity*>(activityPreset->Clone());
	gameActivity->SetDifficulty(s_Setup.Difficulty);
	gameActivity->SetStartingGold(s_Setup.StartingGold);
	gameActivity->SetRequireClearPathToOrbit(s_Setup.RequireClearPathToOrbit);
	gameActivity->SetFogOfWarEnabled(s_Setup.FogOfWar);
	g_SceneMan.SetSceneToLoad(scene, true, s_Setup.DeployUnits);
	gameActivity->ClearPlayers(false);
	for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
		if (s_Setup.Occupied & (1 << player)) {
			gameActivity->AddPlayer(player, true, s_Setup.PlayerTeams[player], 0);
		}
	}
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		if (s_Setup.CPUs & (1 << team)) {
			gameActivity->SetCPUTeam(team);
		}
		gameActivity->SetTeamTech(team, s_Setup.TeamTechs[team]);
		gameActivity->SetTeamAISkill(team, s_Setup.TeamAISkills[team]);
	}
	g_ActivityMan.SetStartActivity(gameActivity);

	UnhostOnline();
	if (IsHosting()) {
		// First command in the new scope. NetMatch retains it until each
		// guest acknowledges it, even while the host is loading.
		s_Links->SetScope(s_MatchID, 0);
		for (int slot = 1; slot < 4; ++slot) {
			if (s_Roster.occupied & (1 << slot)) {
				SendLobby(slot, "load");
			}
		}
		s_Links->Flush();
	}
	NetLockstep::StartWhenGameStarts(std::move(*s_Links), s_Roster, s_LocalPlayer, s_MatchID);
	s_Links.reset();
	NetLockstep::SetRelayed(IsRelayed());
	NetLockstep::SetPeerName(s_PeerName);
	s_HostReturnIsPending = false;
	s_JoinerReturnIsPending = false;
	s_RestartUntil = {};
	s_GameSocket = -1;
	s_HasPeer = s_Ready = s_GameIsToStart = s_Starting = false;
	s_State = State::Playing;
	return true;
}
