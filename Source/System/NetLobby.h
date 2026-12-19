#pragma once

#include "NetRules.h"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sockaddr_in;

namespace RTE {

	class GameActivity;
	class Scene;

	class NetLinks;
	class NetMesh;
	class NetRoster;

	/// Discovery, admission, setup and launch for a host and up to three guests.
	class NetLobby {

	public:
		static constexpr auto c_OnlineNotice = "In listed and private online games, all players may see your IP address.\nRelays do not encrypt traffic.";
		static constexpr int c_SimVersion = 31; //!< Increment for each multiplayer alpha so all players in a lobby use the same release.

		/// Who can join a hosted game: machines on the network, anyone through the lobby server's list, or only those who have its code.
		enum class Reach { LAN, Online, OnlinePrivate };

		/// A game that a machine on the network is hosting.
		struct Game {
			uint64_t LANID = 0; //!< Random for each new LAN lobby, shared by its interfaces.
			int Port = 0; //!< The port that the host plays on.
			std::string HostName; //!< What the host calls itself.
			std::string Activity; //!< The name of the Activity that is set up.
			std::string Scene; //!< The name of the Scene that is set up.
			bool Full = false; //!< Whether all available slots are taken.
			bool Online = false; //!< Whether the lobby server listed it, rather than the host announcing it on the network. Online games have no address or port, only a code.
			int Occupied = 0;
			int Capacity = 0;
			int Version = 0;
			std::string Code; //!< The code that the lobby server knows an online game by.
			struct LANAddress {
				uint32_t ip; //!< Observed IPv4 source in network byte order.
				std::chrono::steady_clock::time_point heard;
			};
			std::vector<LANAddress> Addresses;
		};

		/// How a game is set up, which is all that the two machines need to agree on to start the same one.
		struct Setup {
			std::string ActivityClass;
			std::string ActivityPreset;
			std::string ScenePreset;
			int Difficulty = 0;
			int StartingGold = 0;
			bool FogOfWar = false;
			bool RequireClearPathToOrbit = false;
			bool DeployUnits = true;
			Teams PlayerTeams = {0, 1, -1, -1};
			Mask Occupied = 3;
			Mask CPUs = 0;
			uint64_t Revision = 0;
			int CPUTeam = -1; //!< Single CPU selection of the legacy two-player menu.
			std::string TeamTechs[4];
			int TeamAISkills[4] = {};
			bool Picking = false; //!< Whether the host is on the planet screen picking another activity or map.

			bool operator==(const Setup&) const = default;

			/// Writes the setup out for sending to the other machine.
			std::string ToText() const;

			/// Reads a setup that the other machine sent.
			/// @return Whether it was all there.
			bool FromText(const std::string& text);

			/// Checks roster and legacy setup formats, including Alpha 18 without Picking.
			/// @return Whether it all held.
			static bool Check();

			/// Checks the assignments against the local activity preset.
			std::string TeamError(const GameActivity& activity) const;

			/// Whether this setup can start with the teams in the locally loaded preset.
			bool HasPlayersOnTeams() const;
		};

		/// Starts listening for the games that are being hosted on the network, and asking the lobby server for its list if there is one. Does nothing if already listening.
		static void StartBrowsing();
		static bool HasOnlineListing();

		/// Gets the games that are being hosted right now: the ones on the network, then the online ones.
		static const std::vector<Game>& GetGames() { return s_Games; }

		/// Starts hosting a game, and announcing it to the network or putting it on the lobby server.
		/// @param reach Who can join it.
		/// @return Whether that worked.
		static bool StartHosting(Reach reach = Reach::LAN);

		/// Gets who can join the hosted game.
		static Reach GetHostedReach();

		/// Give only the online host authority to request introductions for this match.
		static void ConfigurePairs(NetMesh& mesh, int socket);

		/// Keep an unlisted match's code reserved on the original game socket.
		static void MaintainCode(int socket);

		/// Release an online host's reservations before closing the original socket.
		static void DisbandOnline(int socket);

		/// Gets the code of the online session, or nothing until the server has answered.
		static const std::string& GetHostedCode();

		/// Gets what kind of game is hosted and who is in it, or that it is waiting for a player, as a sentence for the planet screen; nothing when not hosting.
		static std::string GetHostingText();

		/// Sets how the hosted game is set up, for the other player to see.
		static void SetHostedSetup(const Setup& setup);

		/// Sets whether the host is on the planet screen picking another activity or map, for the other player to see. Does nothing unless hosting a game that isn't starting.
		static void SetPicking(bool picking);

		/// Joins a game that is being hosted. An online game is joined by its code, see JoinByCode.
		/// @return Whether that could be tried. It takes hearing from the host for it to have worked, see HasPeer.
		static bool Join(Game game);

		/// Joins an online game by its code, through the lobby server.
		/// @param typedCode The code as the player typed it.
		/// @return Whether that could be tried. If it isn't a code, false, and GetError says so.
		static bool JoinByCode(const std::string& typedCode);

		/// Gets whether this machine is hosting a game online, or joined to an online game.
		static bool IsOnline();

		/// Gets whether the lobby server passes on what the two machines send each other, since they couldn't reach each other directly.
		static bool IsRelayed();

		/// Gets what there is to say about the lobby server, or nothing: "Contacting the game server..." or "Can't reach the game server. LAN games still work."
		static const std::string& GetServerStatus();

		/// Sets whether this machine's player is ready to start, when it joined a game. Being ready is for the game as it is set up right then, and ends when the setup changes.
		static void SetReady(bool ready);

		/// Gets what about the setup changed that ended this machine's player being ready, as a sentence to show, or nothing if nothing did since they last said to be ready.
		static const std::string& GetChangeSinceReady() { return s_ChangeSinceReady; }

		/// Asks the host for something that only it can change, when joined to a game: "team N" to be put on a team (-1 for none), or "tech NAME" for the tech of the team that this machine's player is on.
		/// Asking again before the host heard of it replaces what was asked for.
		static void SendRequest(const std::string& request);

		/// Lobby-only chat, independent of match input and setup revisions.
		static bool CanSendChat(std::string_view text);
		static bool SendChat(const std::string& text);
		static const std::vector<std::string>& ChatLines();
		/// Includes messages evicted from the local history, to anchor the visible page.
		static size_t ChatCount();

		static const NetRoster& GetRoster();
		static int GetLocalPlayer();
		static uint64_t GetLANID();
		static uint64_t GetMatchID();
		static int GetCapacity();
		static bool CanSelect(const GameActivity* activity);
		static void CancelStart(std::string_view reason);
		static void ReturnFromStart(NetLinks&& links, std::string_view reason);
		static bool WasCancelled();

		/// Dismiss a guest from the host's lobby.
		static void Kick(int slot);

		/// Keep the current sessions. Ended matches use a fresh scope within the same connection.
		static void ReturnFromMatch(NetLinks&& links, Mask guests);
		static void GameEnded(bool restart = false);
		static bool IsRestarting();
		static void EndRestart();

		/// Takes the setup of the lobby to open again, on the machine that hosted the game that just ended.
		/// @param setup Gets set to how the lobby was set up when the game started.
		/// @param reach Gets set to who could join the lobby.
		/// @return Whether there is one to open again, which there is once after each game.
		static bool TakeHostReturn(Setup& setup, Reach& reach);

		/// Takes whether this machine joined the game that just ended, and so is to go back to where games are joined.
		static bool TakeJoinerReturn();

		/// Stops being joined to a game, as Leave does, and has GetError give why.
		static void LeaveBecause(const std::string& error);

		/// Gets whether this machine's player said to be ready to start.
		static bool IsReady() { return s_Ready; }

		/// Stops browsing, hosting or being joined to a game, and lets the other machine know.
		static void Leave();

		/// Sends and receives what there is to. Has to be called every frame while the menus that use this are showing.
		static void Update(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

		/// Takes in an announcement of a game on the network, while browsing.
		/// @param text What arrived.
		/// @param sender Where it came from.
		static void HandleAnnouncement(const std::string& text, const sockaddr_in& sender);

		/// Takes in what a machine that joined, or wants to, sent, while hosting.
		/// @param message What arrived.
		/// @param sender Where it came from.
		static void HandleHostSide(const std::string& message, const sockaddr_in& sender);

		/// Takes in what the host sent, while joined. Leaves the game if the host says it's full or closed.
		/// @param text What arrived.
		static void HandleJoinerSide(const std::string& text);

		static bool IsHosting() { return s_State == State::Hosting; }
		static bool IsJoined() { return s_State == State::Joined; }

		/// Includes connected lobbies, launch transitions and command-line lockstep games.
		static bool IsInSession();

		/// Whether a host has at least one identified guest, or a guest has the host's roster.
		static bool HasPeer() { return s_HasPeer; }

		/// The host's advertised name or invite code, including while connecting.
		static const std::string& GetHostName() { return s_PeerName; }

		/// Gets how the game is set up: by this machine when hosting, or by the host when joined.
		static const Setup& GetSetup() { return s_Setup; }

		/// Freeze the roster and ask all guests to confirm the launch.
		static void StartGame(const Setup& setup);

		/// Whether launch confirmation is in progress.
		static bool IsStarting() { return s_Starting; }

		/// Whether every player has confirmed and it is time for LaunchGame.
		static bool GameIsToStart() { return s_GameIsToStart; }

		/// Sets the game up to be started, as ActivityMan::SetStartActivity does, and hands the connection over to NetLockstep.
		/// @return Whether that worked. It doesn't if this machine doesn't have the Activity or Scene.
		static bool LaunchGame();

		/// Gets whether this machine has the Activity and Scene of a setup.
		static bool HasContentFor(const Setup& setup);

		/// Gets what this machine's player plays a game with: the device of player 1's control scheme, as a few words to show.
		static std::string GetOwnControlsName();

		/// @return Whether the player has set a name for lobbies: PlayerNetworkName is neither empty nor "Dummy".
		static bool HasPlayerName();

		/// Gets the name this machine goes by in lobbies, as letters and digits only, 32 at most.
		/// @return CCCP_NET_NAME if set (for testing two games on one machine), else the set name, else a random name for this session.
		static std::string GetPlayerName();

		/// Sets the player's name and saves settings.
		/// @param name Cut down to letters and digits, 32 at most. If nothing is left the name stays as it is.
		static void SetPlayerName(const std::string& name);

		/// @return CCCP_LOBBY_SERVER if set and not empty, else the lobby server address setting; nothing if that is "-".
		static std::string GetServerAddressText();

		/// Changes what this machine's player plays with to the next kind of device: keyboard, mouse and keyboard, or gamepad.
		static void CycleOwnControls();
		static int GetOwnDevice();

		/// Gets what the simulation depends on that this machine could have differently from another one: the game version, the mods, the resolution and some settings.
		/// @return A line for each of those, as what it is called, a tab, and what this machine has for it.
		static std::string GetAgreementText();

		/// Finds what two machines have differently, out of what their simulations depend on.
		/// @param ownText What this machine has, as GetAgreementText gives it.
		/// @param peerText What the other machine has.
		/// @param peerName What the other machine calls itself.
		/// @param differingMod Receives the module name when two copies differ.
		/// @return The first difference as a sentence to show to the player, or nothing if a game between the two can stay in sync.
		static std::string DescribeDisagreement(const std::string& ownText, const std::string& peerText, const std::string& peerName, std::string* differingMod = nullptr);

		/// Checks that a mod's files hash goes by its INI, Lua and images only, ignoring line endings, and that a difference in it names the mod.
		/// @return Whether every case passed.
		static bool CheckModFilesAgreement();

		/// Revalidate the actual loaded scene at launch, including direct play.
		static std::optional<uint64_t> SceneAgreement(const Scene& scene);

		/// Gets why this machine and the other one can't play together, if they can't.
		/// @return The reason as a sentence to show to the player, or nothing if they can, or if the other machine isn't there.
		static std::string GetDisagreement();

		/// Gets what went wrong last, to show to the player.
		static const std::string& GetError() { return s_Error; }

	private:
		/// Takes in a datagram that starts like a lobby server's message. It is believed only from the server's address, and only when it is what this machine is waiting for.
		/// @param datagram What arrived.
		/// @param sender Where it came from.
		static void HandleServerMessage(std::string_view datagram, const sockaddr_in& sender);

		static void UpdateRoster();
		static void UpdateHosting();
		static void HandleRequest(int slot, const std::string& message);
		static void RemoveGuest(int slot);
		enum class State { Idle, Browsing, Hosting, Joined, Playing };

		static State s_State;
		static std::vector<Game> s_Games;
		static Setup s_Setup;
		static bool s_HasPeer;
		static std::string s_PeerName;
		static bool s_Ready;
		static std::string s_ChangeSinceReady;
		static bool s_Starting;
		static bool s_GameIsToStart;
		static std::string s_Error;
	};
} // namespace RTE
