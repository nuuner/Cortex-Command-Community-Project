#pragma once

#include "NetRules.h"

#include <string>
#include <string_view>
#include <vector>

struct sockaddr_in;

namespace RTE {

	class GameActivity;

	/// Gets two machines together for a game of NetLockstep, from the menus.
	/// On a LAN the machine that hosts keeps announcing its game to the network, and the other one picks it from the games that it hears of. Online the lobby server lists the game or knows it by code, introduces the two machines so that they can reach each other through their routers, and passes their traffic on when they still can't. The host then shows the other machine how the game is set up, and starts it once the other player is ready.
	/// shortcut: two players.
	class NetLobby {

	public:
		static constexpr int c_SimVersion = 20; //!< Goes up with every change to the game that makes its simulation play out differently, or that an older build couldn't start a game with, since builds of the same game version can't be told apart otherwise.

		/// Who can join a hosted game: machines on the network, anyone through the lobby server's list, or only those who have its code.
		enum class Reach { LAN, Online, OnlinePrivate };

		/// A game that a machine on the network is hosting.
		struct Game {
			std::string Address; //!< The address of the host.
			int Port = 0; //!< The port that the host plays on.
			std::string HostName; //!< What the host calls itself.
			std::string Activity; //!< The name of the Activity that is set up.
			std::string Scene; //!< The name of the Scene that is set up.
			bool Full = false; //!< Whether someone has already joined it.
			bool Online = false; //!< Whether the lobby server listed it, rather than the host announcing it on the network. Online games have no address or port, only a code.
			std::string Code; //!< The code that the lobby server knows an online game by.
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

		/// Gets the games that are being hosted right now: the ones on the network, then the online ones.
		static const std::vector<Game>& GetGames() { return s_Games; }

		/// Starts hosting a game, and announcing it to the network or putting it on the lobby server.
		/// @param reach Who can join it.
		/// @return Whether that worked.
		static bool StartHosting(Reach reach = Reach::LAN);

		/// Gets who can join the hosted game.
		static Reach GetHostedReach();

		/// Gets the code of the game hosted online, or nothing until the server has answered.
		static const std::string& GetHostedCode();

		/// Gets what kind of game is hosted and who is in it, or that it is waiting for a player, as a sentence for the planet screen; nothing when not hosting.
		static std::string GetHostingText();

		/// Sets how the hosted game is set up, for the other player to see.
		static void SetHostedSetup(const Setup& setup);

		/// Sets whether the host is on the planet screen picking another activity or map, for the other player to see. Does nothing unless hosting a game that isn't starting.
		static void SetPicking(bool picking);

		/// Joins a game that is being hosted. An online game is joined by its code, see JoinByCode.
		/// @return Whether that could be tried. It takes hearing from the host for it to have worked, see HasPeer.
		static bool Join(const Game& game);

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

		/// Takes what the machine that joined last asked for, when hosting.
		/// @return What it asked for, see SendRequest, or nothing if there is nothing new.
		static std::string TakeRequest();

		/// Gets which input device the other machine's player plays with.
		/// @return The InputDevice, or -1 if the other machine isn't there.
		static int GetPeerDevice();

		/// Lets the lobby know that the game it started has ended, for both players to get back to it: the host opens it again as it was, and the player who joined looks for it.
		/// @param restart Whether the game is to start again by itself once both are back, see IsRestarting.
		static void GameEnded(bool restart = false);

		/// Gets whether the game that just ended was restarted and the player from it is back in its lobby: the host then puts them on their team again, they get ready, and the host starts the game, all by themselves.
		static bool IsRestarting();

		/// Stops the restart, on the machine that joined once it got ready, so that its player can still cancel being ready.
		static void EndRestart();

		/// Takes the setup of the lobby to open again, on the machine that hosted the game that just ended.
		/// @param setup Gets set to how the lobby was set up when the game started.
		/// @param reach Gets set to who could join the lobby.
		/// @return Whether there is one to open again, which there is once after each game.
		static bool TakeHostReturn(Setup& setup, Reach& reach);

		/// Takes whether this machine joined the game that just ended, and so is to go back to where games are joined.
		static bool TakeJoinerReturn();

		/// Gets whether a game is the lobby of the game that just ended, which the player who joined goes back to by themselves.
		static bool IsLobbyToRejoin(const Game& game);

		/// Gets what the host is called whose lobby is being looked for after a game, or nothing if none is.
		static std::string GetHostToRejoin();

		/// Stops being joined to a game, as Leave does, and has GetError give why.
		static void LeaveBecause(const std::string& error);

		/// Gets whether this machine's player said to be ready to start.
		static bool IsReady() { return s_Ready; }

		/// Stops browsing, hosting or being joined to a game, and lets the other machine know.
		static void Leave();

		/// Sends and receives what there is to. Has to be called every frame while the menus that use this are showing.
		static void Update();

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

		/// Gets whether the other machine is there: the one that joined when hosting, or the host when joined.
		static bool HasPeer() { return s_HasPeer; }

		/// Gets what the other machine calls itself.
		static const std::string& GetPeerName() { return s_PeerName; }

		/// Gets whether the player that joined is ready to start the game as it is set up right now.
		static bool IsPeerReady();

		/// Gets how the game is set up: by this machine when hosting, or by the host when joined.
		static const Setup& GetSetup() { return s_Setup; }

		/// Has the host start the game, as it is set up, once the other machine has confirmed that it is starting it too.
		static void StartGame(const Setup& setup);

		/// Gets whether the host is waiting for the other machine to confirm that it is starting the game.
		static bool IsStarting() { return s_Starting; }

		/// Gets whether both machines are starting the game, so that it is time for LaunchGame.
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

		/// Gets the name this machine goes by in lobbies, as letters and digits only, 32 at most ("Player" if none are left).
		/// @return CCCP_NET_NAME if set (for testing two games on one machine), else the set name, else the computer's name.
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
		/// @return The first difference as a sentence to show to the player, or nothing if a game between the two can stay in sync.
		static std::string DescribeDisagreement(const std::string& ownText, const std::string& peerText, const std::string& peerName);

		/// Checks that a mod's files hash goes by its INI, Lua and images only, ignoring line endings, and that a difference in it names the mod.
		/// @return Whether every case passed.
		static bool CheckModFilesAgreement();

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

		enum class State { Idle, Browsing, Hosting, Joined };

		static State s_State;
		static std::vector<Game> s_Games;
		static Setup s_Setup;
		static bool s_HasPeer;
		static std::string s_PeerName;
		static bool s_PeerReady;
		static bool s_Ready;
		static std::string s_ChangeSinceReady;
		static bool s_Starting;
		static bool s_GameIsToStart;
		static std::string s_Error;
	};
} // namespace RTE
