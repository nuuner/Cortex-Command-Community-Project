#include "NetLobby.h"

#include "ActivityMan.h"
#include "GameActivity.h"
#include "InputScheme.h"
#include "UInputMan.h"
#include "NetLockstep.h"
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

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

#include "NetSocket.h"

using namespace RTE;

NetLobby::State NetLobby::s_State = NetLobby::State::Idle;
std::vector<NetLobby::Game> NetLobby::s_Games;
NetLobby::Setup NetLobby::s_Setup;
bool NetLobby::s_HasPeer = false;
std::string NetLobby::s_PeerName;
bool NetLobby::s_PeerReady = false;
bool NetLobby::s_Ready = false;
std::string NetLobby::s_ChangeSinceReady;
bool NetLobby::s_Starting = false;
bool NetLobby::s_GameIsToStart = false;
std::string NetLobby::s_Error;

namespace {
	using Clock = std::chrono::steady_clock;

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
	sockaddr_in s_PeerAddress{}; //!< Where the machine that joined is, when hosting.
	Clock::time_point s_LastSend; //!< When the other machine was last told how things are.
	Clock::time_point s_LastAnnouncement; //!< When the hosted game was last announced.
	Clock::time_point s_PeerLastHeardFrom; //!< When the other machine was last heard from.
	std::vector<Clock::time_point> s_GamesLastHeardFrom; //!< When each of the games on the network was last heard from.

	std::vector<std::string> SplitLines(const std::string& text) {
		std::vector<std::string> lines;
		std::istringstream stream(text);
		for (std::string line; std::getline(stream, line);) {
			lines.push_back(line);
		}
		return lines;
	}

	constexpr char c_ControlSchemeMark = '\x1e'; //!< What comes before the sender's control scheme at the end of a message, which no text has in it.
	std::string s_PeerControlScheme; //!< The control scheme that the other machine's player plays with, as text.

	constexpr char c_AgreementMark = '\x1d'; //!< What comes before what the sender's simulation depends on, after everything else in a message.
	constexpr int c_SimVersion = 12; //!< Goes up with every change to the game that makes its simulation play out differently, or that an older build couldn't start a game with, since builds of the same game version can't be told apart otherwise.
	std::string s_PeerAgreement; //!< What the other machine's simulation depends on, as its GetAgreementText gave it.

	constexpr char c_ExtrasMark = '\x1c'; //!< What comes before the rest of what the lobby screen needs, at the very end of a message: the sender's input device on the first line, and from the machine that joined its request number, its request, and the setup that it is ready for.
	NetLobby::Setup s_LobbySetup; //!< How the hosted game was set up when it was started, before its random techs were settled, for opening the lobby again after it.
	bool s_LastGameWasHosted = false; //!< Whether this machine hosted the game that was last started.
	std::string s_LastHostName; //!< What the host of the game that this machine last joined is called.
	bool s_HostReturnIsPending = false; //!< Whether the lobby is to be opened again after the game.
	bool s_JoinerReturnIsPending = false; //!< Whether this machine is to go back to where games are joined after the game.
	Clock::time_point s_RejoinUntil; //!< Until when the lobby of the game that just ended is looked for.
	std::optional<InputScheme> s_LobbyControls;
	int s_PeerDevice = -1; //!< The input device that the other machine's player plays with.
	std::string s_ReadySetup; //!< The setup that this machine's player said to be ready for, as text.
	std::string s_PeerReadySetup; //!< The setup that the machine that joined said to be ready for.
	std::string GetOwnControlSchemeText() {
		return (s_LobbyControls ? *s_LobbyControls : *g_UInputMan.GetControlScheme(0)).ToFixedFields();
	}

	int s_RequestCount = 0; //!< How many requests this machine has made of the host.
	std::string s_Request; //!< The last of them.
	int s_PeerRequestCount = 0; //!< The number of the last request that the machine that joined was heard to make.
	std::string s_PeerRequest; //!< That request, until it is taken.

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
		} else if (from.PlayerTeams[0] != to.PlayerTeams[0] || from.PlayerTeams[1] != to.PlayerTeams[1] || from.CPUTeam != to.CPUTeam) {
			return "The teams changed.";
		}
		for (int team = 0; team < 4; ++team) {
			if (from.TeamTechs[team] != to.TeamTechs[team]) {
				return "A team's Technology changed.";
			}
		}
		return "A team's AI Skill changed.";
	}

	/// Takes what comes after a mark off the end of a message, and returns it.
	std::string TakePart(std::string& message, char partMark) {
		size_t mark = message.find(partMark);
		if (mark == std::string::npos) {
			return "";
		}
		std::string controlScheme = message.substr(mark + 1);
		message.erase(mark);
		return controlScheme;
	}

	/// What puts back together the pieces from one machine, and which machine that is. A machine that sends from another address starts over, since its message numbers start over too.
	struct PieceSource {
		sockaddr_in From{};
		NetFragments::Joiner Joiner;
		bool HasFrom = false;
	};
	PieceSource s_PeerPieces; //!< For the machine in the lobby with this one.
	PieceSource s_StrangerPieces; //!< For anyone else, so that a stranger's pieces can't drop the peer's message.

	/// Sends a lobby message on the game socket, in pieces if it is long. With no address, to whom the socket is connected.
	void SendOnGameSocket(std::string_view text, const sockaddr_in* to = nullptr) {
		// A whole message that started like a piece would be taken for one.
		RTEAssert(!text.starts_with(NetFragments::c_PieceMark), "A lobby message starts like a piece of a split one.");
		std::vector<std::string> pieces = NetFragments::Split(text, NetFragments::NextMessageID());
		static bool s_TooLongLogged = false;
		if (pieces.empty() && !s_TooLongLogged) {
			s_TooLongLogged = true;
			g_ConsoleMan.PrintString("Lobby: a message of " + std::to_string(text.size()) + " bytes is too long to send.");
		}
		static bool s_SplitLogged = false;
		if (pieces.size() > 1 && !s_SplitLogged) {
			s_SplitLogged = true;
			g_ConsoleMan.PrintString("Lobby: a message of " + std::to_string(text.size()) + " bytes went out in " + std::to_string(pieces.size()) + " pieces.");
		}
		for (const std::string& piece: pieces) {
			if (to) {
				sendto(s_GameSocket, piece.data(), piece.size(), 0, reinterpret_cast<const sockaddr*>(to), sizeof(*to));
			} else {
				send(s_GameSocket, piece.data(), piece.size(), 0);
			}
		}
	}

	/// Takes a datagram that arrived on the game socket and gives the whole message once it is there.
	std::optional<std::string> TakeFromGameSocket(std::string_view datagram, const sockaddr_in& sender) {
		// A whole datagram needs no joining, and from a new address it must not take over the slot of the one gathering pieces.
		if (!datagram.starts_with(NetFragments::c_PieceMark)) {
			return std::string(datagram);
		}
		bool fromPeer = NetLobby::IsJoined() || (NetLobby::HasPeer() && sender.sin_addr.s_addr == s_PeerAddress.sin_addr.s_addr && sender.sin_port == s_PeerAddress.sin_port);
		PieceSource& source = fromPeer ? s_PeerPieces : s_StrangerPieces;
		if (!source.HasFrom || source.From.sin_addr.s_addr != sender.sin_addr.s_addr || source.From.sin_port != sender.sin_port) {
			source.Joiner.Clear();
			source.From = sender;
			source.HasFrom = true;
		}
		return source.Joiner.Take(datagram);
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
} // namespace

std::string NetLobby::Setup::ToText() const {
	std::ostringstream text;
	text << ActivityClass << "\n" << ActivityPreset << "\n" << ScenePreset << "\n";
	text << Difficulty << " " << StartingGold << " " << FogOfWar << " " << RequireClearPathToOrbit << " " << DeployUnits << " " << PlayerTeams[0] << " " << PlayerTeams[1] << " " << CPUTeam;
	for (int teamAISkill: TeamAISkills) {
		text << " " << teamAISkill;
	}
	for (const std::string& teamTech: TeamTechs) {
		text << "\n" << teamTech;
	}
	return text.str();
}

bool NetLobby::Setup::FromText(const std::string& text) {
	std::vector<std::string> lines = SplitLines(text);
	// A team without a tech makes for an empty line, and the last of those doesn't come out as a line at all.
	lines.resize(std::max<size_t>(lines.size(), 8));
	ActivityClass = lines[0];
	ActivityPreset = lines[1];
	ScenePreset = lines[2];
	std::istringstream numbers(lines[3]);
	numbers >> Difficulty >> StartingGold >> FogOfWar >> RequireClearPathToOrbit >> DeployUnits >> PlayerTeams[0] >> PlayerTeams[1] >> CPUTeam;
	for (int& teamAISkill: TeamAISkills) {
		numbers >> teamAISkill;
	}
	for (int team = 0; team < 4; ++team) {
		TeamTechs[team] = lines[4 + team];
	}
	return !numbers.fail() && !ActivityPreset.empty() && !ScenePreset.empty();
}

bool NetLobby::Setup::HasPlayersOnTeams() const {
	// The other machine is not to be trusted with which teams there are.
	auto teamIsValid = [](int team) { return team >= Activity::Teams::TeamOne && team < Activity::Teams::MaxTeamCount; };
	return teamIsValid(PlayerTeams[0]) && teamIsValid(PlayerTeams[1]) && !DuelTeamsConflict() && (CPUTeam == Activity::Teams::NoTeam || teamIsValid(CPUTeam));
}

void NetLobby::StartBrowsing() {
	if (s_State != State::Idle) {
		return;
	}
	s_Games.clear();
	s_GamesLastHeardFrom.clear();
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
}

bool NetLobby::StartHosting() {
	Leave();
	s_AnnounceSocket = NetSocket::OpenUDP();
	NetSocket::Enable(s_AnnounceSocket, SO_BROADCAST);

	// Any port that is free will do for the game, since the announcements say which one it is.
	s_GameSocket = NetSocket::OpenUDP();
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(s_TestLobbyPort ? INADDR_LOOPBACK : INADDR_ANY);
	socklen_t addressSize = sizeof(address);
	if (s_AnnounceSocket < 0 || s_GameSocket < 0 || bind(s_GameSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || getsockname(s_GameSocket, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0) {
		NetSocket::Close(s_AnnounceSocket);
		NetSocket::Close(s_GameSocket);
		s_Error = "Can't host a game on this network.";
		return false;
	}
	s_GamePort = ntohs(address.sin_port);
	s_LastAnnouncement = {};
	s_State = State::Hosting;
	return true;
}

void NetLobby::SetHostedSetup(const Setup& setup) {
	if (!s_Starting) {
		s_Setup = setup;
	}
}

bool NetLobby::Join(const Game& game) {
	Leave();
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<uint16_t>(game.Port));
	s_GameSocket = NetSocket::OpenUDP();
	if (s_GameSocket < 0 || inet_pton(AF_INET, game.Address.c_str(), &address.sin_addr) != 1 || connect(s_GameSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
		NetSocket::Close(s_GameSocket);
		s_Error = "Can't connect to " + game.HostName + ".";
		return false;
	}
	s_PeerName = game.HostName;
	s_PeerLastHeardFrom = Clock::now();
	s_LastSend = {};
	s_State = State::Joined;
	return true;
}

void NetLobby::Leave() {
	if (s_GameSocket >= 0 && (s_State == State::Joined || s_HasPeer)) {
		SendOnGameSocket("L leave", s_State == State::Joined ? nullptr : &s_PeerAddress);
	}
	NetSocket::Close(s_AnnounceSocket);
	NetSocket::Close(s_GameSocket);
	s_PeerPieces = {};
	s_StrangerPieces = {};
	s_State = State::Idle;
	s_Games.clear();
	s_GamesLastHeardFrom.clear();
	s_HasPeer = false;
	s_PeerReady = false;
	s_Ready = false;
	s_Starting = false;
	s_GameIsToStart = false;
	s_ChangeSinceReady.clear();
	s_PeerRequest.clear();
	s_RejoinUntil = {};
	s_Error.clear();
}

void NetLobby::SetReady(bool ready) {
	s_Ready = ready;
	if (ready) {
		s_ReadySetup = s_Setup.ToText();
		s_ChangeSinceReady.clear();
	}
}

bool NetLobby::IsPeerReady() {
	// The setup is the one of the game that is starting by then, which has the random techs settled.
	return s_HasPeer && s_PeerReady && (s_Starting || s_PeerReadySetup == s_Setup.ToText());
}

void NetLobby::SendRequest(const std::string& request) {
	++s_RequestCount;
	s_Request = request;
	s_LastSend = {};
}

std::string NetLobby::TakeRequest() {
	return std::exchange(s_PeerRequest, "");
}

int NetLobby::GetPeerDevice() {
	return s_HasPeer ? s_PeerDevice : -1;
}

void NetLobby::GameEnded() {
	if (s_LastGameWasHosted) {
		s_HostReturnIsPending = true;
	} else {
		s_JoinerReturnIsPending = true;
		// The host has to get back to its menus and open the lobby again first, which takes it about as long as it takes this machine.
		s_RejoinUntil = Clock::now() + std::chrono::seconds(30);
	}
}

bool NetLobby::TakeHostReturn(Setup& setup) {
	setup = s_LobbySetup;
	return std::exchange(s_HostReturnIsPending, false);
}

bool NetLobby::TakeJoinerReturn() {
	return std::exchange(s_JoinerReturnIsPending, false);
}

bool NetLobby::IsLobbyToRejoin(const Game& game) {
	return s_State == State::Browsing && Clock::now() < s_RejoinUntil && game.HostName == s_LastHostName && !game.Full;
}

std::string NetLobby::GetHostToRejoin() {
	return Clock::now() < s_RejoinUntil ? s_LastHostName : "";
}

void NetLobby::LeaveBecause(const std::string& error) {
	Leave();
	s_Error = error;
}

void NetLobby::StartGame(const Setup& setup) {
	if (s_State == State::Hosting && setup.HasPlayersOnTeams() && IsPeerReady() && GetDisagreement().empty()) {
		s_LobbySetup = s_Setup;
		s_Setup = setup;
		s_Starting = true;
		s_LastSend = {};
	}
}

void NetLobby::HandleAnnouncement(const std::string& text, const sockaddr_in& sender) {
	std::vector<std::string> lines = SplitLines(text);
	if (lines.size() < 6 || lines[0] != c_AnnounceMark) {
		return;
	}
	char address[INET_ADDRSTRLEN] = {};
	inet_ntop(AF_INET, &sender.sin_addr, address, sizeof(address));
	Game game{address, std::atoi(lines[1].c_str()), lines[3].substr(0, 32), lines[4].substr(0, 64), lines[5].substr(0, 64), lines[2] == "1"};
	// A host on this same machine is heard both directly and over the network, and only has to be listed once.
	size_t index = 0;
	while (index < s_Games.size() && (s_Games[index].Port != game.Port || s_Games[index].HostName != game.HostName)) {
		++index;
	}
	if (index == s_Games.size() && s_Games.size() < 32) {
		s_Games.emplace_back();
		s_GamesLastHeardFrom.emplace_back();
	}
	if (index < s_Games.size()) {
		// The direct way to a host on this machine is the one that is sure to work.
		if (s_Games[index].Address == "127.0.0.1") {
			game.Address = s_Games[index].Address;
		}
		s_Games[index] = game;
		s_GamesLastHeardFrom[index] = Clock::now();
	}
}

void NetLobby::HandleHostSide(const std::string& received, const sockaddr_in& sender) {
	std::string message = received;
	std::string extras = TakePart(message, c_ExtrasMark);
	std::string agreement = TakePart(message, c_AgreementMark);
	std::string controlScheme = TakePart(message, c_ControlSchemeMark);
	std::vector<std::string> lines = SplitLines(message);
	bool fromPeer = s_HasPeer && sender.sin_addr.s_addr == s_PeerAddress.sin_addr.s_addr && sender.sin_port == s_PeerAddress.sin_port;
	if (lines.empty()) {
		return;
	} else if (lines[0] == "L join" && lines.size() >= 3 && (fromPeer || !s_HasPeer)) {
		// The device, the request number and the request are a line each, and the setup that the player is ready for is the rest.
		std::vector<std::string> extraLines = SplitLines(extras);
		extraLines.resize(std::max<size_t>(extraLines.size(), 3));
		size_t readySetupStart = 0;
		for (int line = 0; line < 3 && readySetupStart != std::string::npos; ++line) {
			readySetupStart = extras.find('\n', readySetupStart);
			readySetupStart += readySetupStart == std::string::npos ? 0 : 1;
		}
		s_PeerDevice = std::atoi(extraLines[0].c_str());
		s_PeerReadySetup = readySetupStart == std::string::npos ? "" : extras.substr(readySetupStart);
		int requestCount = std::atoi(extraLines[1].c_str());
		if (s_HasPeer && requestCount != s_PeerRequestCount) {
			s_PeerRequest = extraLines[2].substr(0, 80);
		}
		s_PeerRequestCount = requestCount;
		// A player who stops being ready while the game is being started calls the start off.
		if (lines[1] != "1") {
			s_Starting = false;
		}
		s_HasPeer = true;
		s_PeerAddress = sender;
		s_PeerLastHeardFrom = Clock::now();
		s_PeerReady = lines[1] == "1";
		s_PeerName = lines[2].substr(0, 32);
		s_PeerControlScheme = controlScheme;
		s_PeerAgreement = agreement;
	} else if (lines[0] == "L join") {
		SendOnGameSocket("L full", &sender);
	} else if (fromPeer && lines[0] == "L leave") {
		s_HasPeer = false;
		s_Starting = false;
		s_PeerRequest.clear();
	} else if (fromPeer && lines[0] == "L started" && s_Starting) {
		s_GameIsToStart = true;
	}
}

void NetLobby::HandleJoinerSide(const std::string& received) {
	std::string text = received;
	std::string extras = TakePart(text, c_ExtrasMark);
	std::string agreement = TakePart(text, c_AgreementMark);
	std::string controlScheme = TakePart(text, c_ControlSchemeMark);
	size_t nameStart = text.find('\n');
	size_t setupStart = nameStart == std::string::npos ? nameStart : text.find('\n', nameStart + 1);
	bool isStart = text.starts_with("L start\n");
	if (text == "L full" || text == "L leave") {
		s_Error = text == "L full" ? s_PeerName + "'s game is full." : s_PeerName + " closed the game.";
		std::string error = s_Error;
		Leave();
		s_Error = error;
	} else if ((isStart || text.starts_with("L lobby\n")) && setupStart != std::string::npos && !s_GameIsToStart) {
		Setup setup;
		if (setup.FromText(text.substr(setupStart + 1))) {
			s_HasPeer = true;
			s_PeerLastHeardFrom = Clock::now();
			s_PeerName = text.substr(nameStart + 1, setupStart - nameStart - 1).substr(0, 32);
			// Being ready was for the game as it was set up then. The game that starts is that one with its random techs settled, so it differing is as it should be.
			if (!isStart && s_Ready && setup.ToText() != s_ReadySetup) {
				Setup readySetup;
				readySetup.FromText(s_ReadySetup);
				s_ChangeSinceReady = DescribeChange(readySetup, setup);
				s_Ready = false;
			}
			s_Setup = setup;
			s_PeerDevice = std::atoi(extras.c_str());
			s_PeerControlScheme = controlScheme;
			s_PeerAgreement = agreement;
			// The host only starts a game that this machine said it was ready for, but it may have changed its mind and that not have got there yet.
			s_GameIsToStart = isStart && s_Ready && setup.HasPlayersOnTeams() && HasContentFor(setup) && GetDisagreement().empty();
		}
	}
}

void NetLobby::Update() {
	auto now = Clock::now();
	char buffer[16384];

	if (s_State == State::Browsing) {
		sockaddr_in sender{};
		socklen_t senderSize = sizeof(sender);
		for (int received; (received = NetSocket::ReceiveNow(s_AnnounceSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			std::string text(buffer, static_cast<size_t>(received));
			Fuzzing::SaveSeed("lobby-announce", text);
			HandleAnnouncement(text, sender);
		}
		for (size_t index = s_Games.size(); index-- > 0;) {
			if (now - s_GamesLastHeardFrom[index] > c_Timeout) {
				s_Games.erase(s_Games.begin() + static_cast<std::ptrdiff_t>(index));
				s_GamesLastHeardFrom.erase(s_GamesLastHeardFrom.begin() + static_cast<std::ptrdiff_t>(index));
			}
		}
	} else if (s_State == State::Hosting) {
		sockaddr_in sender{};
		socklen_t senderSize = sizeof(sender);
		for (int received; (received = NetSocket::ReceiveNow(s_GameSocket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&sender), &senderSize)) > 0; senderSize = sizeof(sender)) {
			std::optional<std::string> message = TakeFromGameSocket(std::string_view(buffer, static_cast<size_t>(received)), sender);
			if (!message) {
				continue;
			}
			Fuzzing::SaveSeed("lobby-host", *message);
			HandleHostSide(*message, sender);
		}
		// Once the game is starting, the machine that joined only answers again when it has loaded the game, if its one "L started" got lost.
		if (s_HasPeer && now - s_PeerLastHeardFrom > (s_Starting ? c_StartTimeout : c_Timeout) && !s_GameIsToStart) {
			s_HasPeer = false;
			s_Starting = false;
		}
		if (s_HasPeer && now - s_LastSend > c_SendInterval) {
			s_LastSend = now;
			std::string text = (s_Starting ? "L start\n" : "L lobby\n") + GetPlayerName() + "\n" + s_Setup.ToText() + c_ControlSchemeMark + GetOwnControlSchemeText() + c_AgreementMark + GetAgreementText() + c_ExtrasMark + std::to_string(GetOwnDevice());
			SendOnGameSocket(text, &s_PeerAddress);
		}
		if (now - s_LastAnnouncement > c_AnnounceInterval) {
			s_LastAnnouncement = now;
			// The names are cut to what listeners keep of them, which keeps an announcement far under the datagram limit.
			Announce(std::string(c_AnnounceMark) + "\n" + std::to_string(s_GamePort) + "\n" + (s_HasPeer ? "1" : "0") + "\n" + GetPlayerName().substr(0, 32) + "\n" + s_Setup.ActivityPreset.substr(s_Setup.ActivityPreset.find('/') + 1).substr(0, 64) + "\n" + s_Setup.ScenePreset.substr(s_Setup.ScenePreset.find('/') + 1).substr(0, 64));
		}
	} else if (s_State == State::Joined) {
		for (int received; (received = NetSocket::ReceiveNow(s_GameSocket, buffer, sizeof(buffer))) > 0;) {
			std::optional<std::string> text = TakeFromGameSocket(std::string_view(buffer, static_cast<size_t>(received)), sockaddr_in{});
			if (!text) {
				continue;
			}
			Fuzzing::SaveSeed("lobby-joiner", *text);
			HandleJoinerSide(*text);
			if (s_State != State::Joined) {
				return;
			}
		}
		if (now - s_PeerLastHeardFrom > c_Timeout && !s_GameIsToStart) {
			std::string error = s_HasPeer ? "Lost the connection to " + s_PeerName + "." : s_PeerName + " didn't answer.";
			Leave();
			s_Error = error;
			return;
		}
		if (now - s_LastSend > c_SendInterval) {
			s_LastSend = now;
			std::string text = "L join\n" + std::string(s_Ready ? "1" : "0") + "\n" + GetPlayerName() + c_ControlSchemeMark + GetOwnControlSchemeText() + c_AgreementMark + GetAgreementText();
			text += c_ExtrasMark + std::to_string(GetOwnDevice()) + "\n" + std::to_string(s_RequestCount) + "\n" + s_Request + "\n" + (s_Ready ? s_ReadySetup : "");
			SendOnGameSocket(text);
		}
	}
}

std::string NetLobby::GetAgreementText() {
	std::ostringstream text;
	text << "game version\t" << c_VersionString << "\n";
	text << "multiplayer version\t" << c_SimVersion << "\n";
	// shortcut: MSVC builds use Windows' own sine, cosine and the like rather than PortableMath's, so they only play each other. Get PortableMath into them to let Windows play the rest.
#ifdef _MSC_VER
	// The 32-bit and 64-bit runtimes have math functions of their own, too.
	text << "system\tWindows " << sizeof(void*) * 8 << "-bit\n";
#else
	text << "system\tmacOS or Linux\n";
#endif
	// shortcut: mouse positions are shared in game pixels, so both games have to be as many across. Share them in scene units to let this go.
	text << "game resolution\t" << g_WindowMan.GetResX() << " x " << g_WindowMan.GetResY() << "\n";
	text << "setting DeltaTime\t" << g_TimerMan.GetDeltaTimeSecs() << "\n";
	text << "setting EnableCrabBombs\t" << g_SettingsMan.CrabBombsEnabled() << "\n";
	text << "setting CrabBombThreshold\t" << g_SettingsMan.GetCrabBombThreshold() << "\n";
	text << "setting AutomaticGoldDeposit\t" << g_SettingsMan.GetAutomaticGoldDeposit() << "\n";
	text << "setting DisableLuaJIT\t" << g_SettingsMan.DisableLuaJIT() << "\n";
	text << "setting RecommendedMOIDCount\t" << g_SettingsMan.RecommendedMOIDCount() << "\n";
	text << "setting PathFinderGridNodeSize\t" << g_SettingsMan.GetPathFinderGridNodeSize() << "\n";
	text << "setting AIUpdateInterval\t" << g_SettingsMan.GetAIUpdateInterval() << "\n";
	text << "setting NumberOfLuaStatesOverride\t" << g_SettingsMan.GetNumberOfLuaStatesOverride() << "\n";
	text << "setting EnableLuaDebugging\t" << g_SettingsMan.EnableLuaDebugging() << "\n";
	text << "setting SubPieMenuHoverOpenDelay\t" << g_SettingsMan.GetSubPieMenuHoverOpenDelay() << "\n";
	text << "setting ScrapCompactingHeight\t" << g_SceneMan.GetScrapCompactingHeight() << "\n";
	text << "setting EnableParticleSettling\t" << g_MovableMan.IsParticleSettlingEnabled() << "\n";
	text << "setting EnableMOSubtraction\t" << g_MovableMan.IsMOSubtractionEnabled() << "\n";
	text << "setting MaxUnheldItems\t" << g_MovableMan.GetMaxDroppedItems() << "\n";
	std::set<std::string> globalScripts;
	for (const auto& [scriptName, enabled]: g_SettingsMan.GetEnabledGlobalScriptMap()) {
		if (enabled) {
			globalScripts.insert(scriptName);
		}
	}
	for (const std::string& scriptName: globalScripts) {
		text << "global script " << scriptName << "\ton\n";
	}
	// shortcut: a mod is told by its name and version number alone, so two machines with different files under the same name and version pass. Compare a hash of each mod's files if that bites.
	std::string moduleOrder;
	for (int module = 0; module < g_PresetMan.GetTotalModuleCount(); ++module) {
		const DataModule* dataModule = g_PresetMan.GetDataModule(module);
		if (dataModule && !dataModule->IsUserdata()) {
			text << "mod " << dataModule->GetFileName() << "\tversion " << dataModule->GetVersionNumber() << "\n";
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

std::string NetLobby::DescribeDisagreement(const std::string& ownText, const std::string& peerText, const std::string& peerName) {
	if (ownText == peerText) {
		return "";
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
	// The other machine is not to be trusted with how much text it gets shown.
	auto shown = [](const std::string& text) { return text.substr(0, 48); };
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
			if (value.size() > 24 || peerValue.size() > 24) {
				return "You and " + peerName + " have a different " + shown(name) + ".";
			}
			return "You and " + peerName + " have a different " + shown(name) + ": yours is " + value + ", theirs is " + peerValue + ".";
		}
	}
	return "";
}

std::string NetLobby::GetDisagreement() {
	if (!s_HasPeer) {
		return "";
	}
	std::string disagreement = DescribeDisagreement(GetAgreementText(), s_PeerAgreement, s_PeerName);
	if (disagreement.empty() && !s_PeerControlScheme.empty() && !InputScheme().FromFixedFields(s_PeerControlScheme)) {
		disagreement = s_PeerName + "'s controls can't be read.";
	}
	return disagreement;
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
	} else {
		char host[256] = {};
		gethostname(host, sizeof(host) - 1);
		name = host;
		name = name.substr(0, name.find('.'));
	}
	name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return c == '\n' || c == '\r'; }), name.end()); // Names go into line-based messages.
	return name.substr(0, 32);
}

void NetLobby::SetPlayerName(const std::string& name) {
	std::string clean;
	for (char c : name) {
		if (c >= ' ' && c <= '~') {
			clean += c;
		}
	}
	size_t first = clean.find_first_not_of(' ');
	if (first == std::string::npos) {
		return;
	}
	clean = clean.substr(first, clean.find_last_not_of(' ') - first + 1).substr(0, 32);
	clean.erase(clean.find_last_not_of(' ') + 1); // The cut can leave a space at the end.
	g_SettingsMan.SetPlayerNetworkName(clean);
	g_SettingsMan.UpdateSettingsFile();
}

std::string NetLobby::GetServerAddressText() {
	const char* fromEnvironment = std::getenv("CCCP_LOBBY_SERVER");
	return (fromEnvironment != nullptr && *fromEnvironment != '\0') ? std::string(fromEnvironment) : g_SettingsMan.GetLobbyServerAddress();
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
	if (!s_GameIsToStart || !activityPreset || !scene || !s_Setup.HasPlayersOnTeams()) {
		return false;
	}

	// Both machines make the game from the setup alone, so that it comes out the same on both.
	GameActivity* gameActivity = dynamic_cast<GameActivity*>(activityPreset->Clone());
	gameActivity->SetDifficulty(s_Setup.Difficulty);
	gameActivity->SetStartingGold(s_Setup.StartingGold);
	gameActivity->SetRequireClearPathToOrbit(s_Setup.RequireClearPathToOrbit);
	gameActivity->SetFogOfWarEnabled(s_Setup.FogOfWar);
	g_SceneMan.SetSceneToLoad(scene, true, s_Setup.DeployUnits);
	gameActivity->ClearPlayers(false);
	for (int player = Players::PlayerOne; player <= Players::PlayerTwo; ++player) {
		gameActivity->AddPlayer(player, true, s_Setup.PlayerTeams[player], 0);
	}
	if (s_Setup.CPUTeam != Activity::Teams::NoTeam) {
		gameActivity->SetCPUTeam(s_Setup.CPUTeam);
	}
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		gameActivity->SetTeamTech(team, s_Setup.TeamTechs[team]);
		gameActivity->SetTeamAISkill(team, s_Setup.TeamAISkills[team]);
	}
	g_ActivityMan.SetStartActivity(gameActivity);

	if (s_State == State::Hosting) {
		connect(s_GameSocket, reinterpret_cast<sockaddr*>(&s_PeerAddress), sizeof(s_PeerAddress));
	} else {
		// The host keeps saying to start until it hears that this machine is, and NetLockstep answers it from here on.
		SendOnGameSocket("L started");
	}
	// Each player plays with the controls that their own machine has for its first player.
	std::string ownControlScheme = GetOwnControlSchemeText();
	NetLockstep::SetPlayerControlSchemeTexts(s_State == State::Hosting ? ownControlScheme : s_PeerControlScheme, s_State == State::Hosting ? s_PeerControlScheme : ownControlScheme);
	NetLockstep::StartWhenGameStarts(s_GameSocket, s_State == State::Hosting ? 0 : 1);
	NetLockstep::SetPeerName(s_PeerName);
	s_LastGameWasHosted = s_State == State::Hosting;
	s_LastHostName = s_PeerName;
	s_HostReturnIsPending = false;
	s_JoinerReturnIsPending = false;
	// The connection is NetLockstep's now, and isn't to be closed or said goodbye over.
	s_GameSocket = -1;
	s_HasPeer = false;
	Leave();
	return true;
}
