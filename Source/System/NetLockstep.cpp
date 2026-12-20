#include "NetLockstep.h"

#include "Actor.h"
#include "AHuman.h"
#include "Attachable.h"
#include "ActivityMan.h"
#include "BuyMenuGUI.h"
#include "GameActivity.h"
#include "GAScripted.h"
#include "LuaMan.h"
#include "MovableMan.h"
#include "PresetMan.h"
#include "SceneMan.h"
#include "SceneEditorGUI.h"
#include "SettingsMan.h"
#include "FrameMan.h"
#include "SLTerrain.h"
#include "TimerMan.h"
#include "WindowMan.h"

#include "DeterminismChecker.h"
#include "Fuzzing.h"
#include "GameVersion.h"
#include "GUISound.h"
#include "ConsoleMan.h"
#include "InputRecorder.h"
#include "InputScheme.h"
#include "InstantAim.h"
#include "InputDelayRule.h"
#include "InstantInput.h"
#include "NetChatGlyphs.h"
#include "NetFragments.h"
#include "NetLobby.h"
#include "NetMatch.h"
#include "NetRecovery.h"
#include "NetRoster.h"
#include "UInputMan.h"
#include "RTETools.h"
#include "SecurityCheck.h"
#include "System.h"
#include "RebuildPacket.h"
#include "TerrainSync.h"
#include "SceneLayer.h"
#include "Base64/base64.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "NetSocket.h"

#include <zlib.h>

using namespace RTE;

std::string NetLockstep::s_HostPort;
std::string NetLockstep::s_JoinAddress;
long long NetLockstep::s_InputDelay = 3;
bool NetLockstep::s_InputDelayIsFixed = false;
int NetLockstep::s_ArtificialLatencyMS = 0;
int NetLockstep::s_ArtificialLossPercent = 0;
int NetLockstep::s_ReceiveBufferBytes = 0;
int NetLockstep::s_ArtificialBandwidthKBps = 0;
int NetLockstep::s_ArtificialJitterMS = 0;
int NetLockstep::s_ArtificialHitchMS = 0;
int NetLockstep::s_ArtificialSlowMS = 0;
long long NetLockstep::s_SpikeFromUpdate = -1;
int NetLockstep::s_SpikeExtraMS = 0;
int NetLockstep::s_SpikeSeconds = 0;
bool NetLockstep::s_Active = false;
bool NetLockstep::s_Desynced = false;
int NetLockstep::s_LocalPlayer = 0;
std::string NetLockstep::s_LastGameEnding;
long long NetLockstep::s_ForcedResyncUpdate = -1;
long long NetLockstep::s_ForcedDesyncUpdate = -1;
long long NetLockstep::s_ForcedFogDesyncUpdate = -1;
long long NetLockstep::s_ForcedGoldDesyncUpdate = -1;
std::string NetLockstep::s_Attack;
bool NetLockstep::s_StatsDisabled = false;

namespace {
	using Clock = std::chrono::steady_clock;

	constexpr size_t c_MaxMessageSize = 7000; //!< How long a message's input can get before the rest is left for the next one, in bytes. Each message starts over from what the other machine last confirmed, so this has to hold all the input of a round trip at high ping. A message over 1,200 bytes is split into pieces of that size when it is sent, and put back together when it comes in.
	constexpr auto c_ChatShownTime = std::chrono::seconds(10);
	constexpr const char* c_NoPeerName = "the other player"; //!< What the other machine's player is called when no name was set.
	constexpr int c_PlayerCount = Players::MaxPlayerCount;
	Mask s_Participants = 3; //!< The original pair unless a roster was supplied.
	Teams s_TestTeams{0, 1, -1, -1};
	bool s_TestRoster = false;
	std::array<std::string, 4> s_PlayerNames;
	std::optional<NetMatch> s_Match;
	std::optional<NetMatch> s_PendingMatch;
	constexpr long long c_HashInterval = 1; //!< Compare every simulation update so neither sweep skips slices.
	constexpr int c_TerrainHashSlices = 60;
	constexpr int c_FogHashSlices = 60; //!< How many slices of rows the fog is hashed in, one slice an update, so that all of it is compared once a second. All of it every update took about 7 ms on the biggest modded scenes, which slowed the game down.
	constexpr size_t c_ResentHashCount = 3; //!< Send the current hash and up to two oldest unacknowledged hashes.
	constexpr long long c_StallNoticeInterval = 30; //!< The fewest simulation updates there are between this machine's notices to the other one that it waited for its input.
	constexpr long long c_StartSettleUpdates = 60; //!< How many simulation updates at the start of a game the waits aren't told to the other machine for, since the machines are still falling into step then.
	constexpr long long c_StallAllowanceDuration = 300; //!< How many simulation updates each extra update of input delay that the other machine asked for is kept for.
	constexpr long long c_RepeatedStallWindow = 120; //!< How many simulation updates the other machine's waits are counted over, for telling whether they keep coming.
	constexpr size_t c_RepeatedStallCount = 3; //!< How many times the other machine has to say that it waited within that many updates for the input delay to get longer. It says so once every c_StallNoticeInterval updates at most.
	constexpr long long c_MaxStallAllowance = 2; //!< The most simulation updates of input delay that the other machine can ask to have added.
	constexpr long long c_MaxUpdatesAhead = 120; //!< How many simulation updates ahead of this machine the other one is believed about.
	constexpr int c_StartPingIntervalMS = 100; //!< How long there is between measurements of the ping while the machines wait for each other at the start, in milliseconds.
	constexpr size_t c_StartPingCount = 5; //!< How many measurements of the ping the host waits for at the start before it says when to begin.
	constexpr int c_StartPingTimeoutMS = 2000; //!< How long after the first measurement at the start the host begins with fewer, when some got lost, in milliseconds.
	constexpr int c_ResendIntervalMS = 20; //!< How long to wait for the other machine's input before repeating what this machine last sent, in case that got lost.
	constexpr int c_WaitTimeoutS = 120; //!< How long to wait for the other machine's first input before giving up on it. It has to cover the other machine loading the game, which takes as long as that machine, its disk and its mods make it, and sends nothing by itself: the keep-alive sends meanwhile, since a home router can forget a connection after about 30 s without anything sent on it. One M1 Pro loaded Bunker Breach on Grasslands Mining Outpost or Duel on Highlands Bunkers with the stock content in 1.3-1.4 s.
	constexpr int c_SilenceTimeoutS = 10; //!< How long the other machine can go without being heard from, once it has been, before it is taken to be gone.

	constexpr size_t c_BlobPartSize = 1000; //!< How much of something big each message carries, in bytes.
	constexpr size_t c_MaxBlobSize = NetRecovery::c_MaxBlobSize; //!< The biggest thing that the other machine is believed about, in bytes.
	constexpr size_t c_MaxRebuildTextSize = 8 * 1024 * 1024; //!< The longest game text that a rebuild is taken with, in bytes. The biggest seen was 313 KB, 15 s into Bunker Breach; a long game holds more objects.
	const std::string c_ReloadSaveName = "LockstepReload"; //!< The name that the game a rebuild is made from is written and launched under. Nothing is written to disk under it.
	constexpr double c_FirstBlobPartsPerSecond = 4000.0; //!< How many parts of something big get sent each second to begin with.
	constexpr double c_MinBlobPartsPerSecond = 250.0; //!< How few parts of something big get sent each second at the least, however few get through.
	constexpr double c_MaxBlobPartsPerSecond = 16000.0; //!< How many parts of something big get sent each second at the most.
	constexpr double c_MaxBlobBurst = 16.0; //!< How many parts of something big get sent at once at the most.
	constexpr int c_SocketBufferBytes = 4 * 1024 * 1024; //!< How much the socket keeps of what is sent and of what comes in before it is taken, in bytes.
	constexpr int c_MaxReloadCount = 10; //!< How many times the machines get rebuilt from the host's game before giving up on keeping them matching.
	constexpr int c_RebuildAttempts = 2; //!< One retry per snapshot, independent of the match's epoch limit.
	constexpr int c_CorrectionTimeoutS = 60; //!< How long correcting the other machine can wait on it for its input or for an answer before it is given up on.
	constexpr char c_DigestBlob = 'D'; //!< What the host's digest of its objects, for the other machine to find its differences by, starts with.
	constexpr char c_RemovalsBlob = 'R'; //!< A correction that removes guest-only objects on at least one peer.
	constexpr char c_ObjectsBlob = 'O'; //!< What the host's copies of the objects that the other machine asked for start with.
	constexpr long long c_ObjectCorrectionHoldUpdates = 90; //!< How many simulation updates the machines have to keep matching for after objects were recreated, for the next correction to be tried that way too. Sooner than that, what is off isn't something that recreating objects gets at.
	constexpr size_t c_MaxWantedSize = 800; //!< How long the other machine's answer about which objects it wants can get, in bytes, since it has to fit in a message. It takes a byte for every four objects and tiles there are.
	constexpr char c_ReloadBlob = 'L'; //!< What the host's game for both machines to rebuild theirs from starts with.

	constexpr int c_MaxEvidenceCaptures = 8; //!< How many desyncs of a match get their evidence sent to the lobby server.
	constexpr size_t c_MaxEvidencePieces = 256; //!< The most pieces that the evidence of a desync is sent in. What doesn't fit in them is left out.
	constexpr size_t c_MaxEvidencePieceSize = 825; //!< How long a piece of the evidence can be once compressed, in bytes. Base64 makes that 1,100 characters, which keeps its datagram within the lobby server's 1,200 bytes.
	constexpr size_t c_EvidenceSliceSize = 800; //!< How much of a line that is too long for a piece each piece takes, in bytes. That much fits in a piece however badly it compresses.
	constexpr size_t c_MaxEvidenceSize = 2 * 1024 * 1024; //!< How much of the log is kept for the evidence of a desync at most, in bytes.
	constexpr std::chrono::seconds c_EvidenceInputSpan(30); //!< How far back before a desync the timing and input lines in its evidence go.
	constexpr std::chrono::seconds c_EvidenceCaptureTime(60); //!< How long the log is kept for the evidence of a desync at most, when its correction takes longer.
	constexpr std::chrono::milliseconds c_EvidencePieceInterval(200); //!< How long there is between the pieces of evidence that this machine sends, for all of its desyncs together, which makes 5 a second.
	constexpr std::chrono::seconds c_EvidenceResendDelay(60); //!< How long after the pieces of evidence were sent they are all sent again, so that a short outage doesn't lose both.
	constexpr int c_EvidenceLookupWaitS = 600; //!< How long sending the evidence waits for the lobby server's address to be found, in seconds.
	constexpr const char* c_EvidenceLeftOutLine = "Lockstep: the rest of this desync's log was left out.\n"; //!< What the evidence of a desync ends with when some of it was left out for its size.

	int s_Epoch = 0; //!< How many times the machines have been rebuilt from the host's game. Messages say which time they are from, so that ones from before can be told apart.
	std::string s_RebuildVerification; //!< Expected first input header for the new pair epoch.
	bool s_CorrectionIsWanted = false; //!< Whether the machines have stopped matching, and the other one is to be corrected from the host's state.
	bool s_ReloadIsForced = false; //!< Whether the next correction is to rebuild the machines from the host's game, without first trying to do with less.
	long long s_CorrectionUpdate = 0; //!< The simulation update that the host corrects the other machine at, or 0 if it isn't about to. The host holds its input for it back until then, so that the other machine can't get past it.
	int s_PatchCount = 0; //!< How many times the other machine's state was set to the host's.

	int s_LastBlobID = 0; //!< The number of the last thing the host sent, or that arrived here in full.
	int s_IncomingBlobID = 0; //!< The number of the thing that is arriving.
	std::string s_Blob; //!< What is being sent or is arriving.
	std::vector<bool> s_BlobPartsDone; //!< Which parts of it the other machine has confirmed having, or which have arrived.
	size_t s_BlobPartsLeft = 0; //!< How many parts of it are still to be confirmed, or to arrive.
	struct Repair {
		Clock::time_point start{};
		long long update = 0;
		std::string_view type = "patch";
		std::string_view reason = "host-request";
	};
	Repair s_Repair;
	std::string s_ReceivedBlob; //!< What has arrived in full and is yet to be used, which has to wait for the simulation update it is for.
	int s_VerdictBlobID = 0; //!< The number of the host's state that the other machine has said how it went with, or that this machine has to say it about.
	bool s_Verdict = false; //!< Whether setting this machine's state to the host's got the machines matching.
	bool s_WantedRemovals = false;
	int s_WantedBlobID = 0; //!< The number of the host's digest that the other machine has said which objects it wants for, or that this machine has to say it about.
	std::string s_Wanted; //!< Which of the host's objects the other machine wants copies of, as hexadecimal digits of four objects each, in the order of the host's digest.
	std::string s_SyncDigest; //!< The host's digest that this machine is getting the objects for.
	long long s_LastObjectCorrectionUpdate = -c_ObjectCorrectionHoldUpdates; //!< The simulation update that the other machine last had objects recreated at.
	long long s_DumpedAtUpdate = -1; //!< The simulation update that this machine last wrote its Actors to the log at, for a correction.

	int s_Socket = -1; //!< The UDP socket that is connected to the other machine.
	int s_PendingLocalPlayer = 0; //!< Which player this machine is in the game that is about to start.
	bool s_Relayed = false; //!< Whether the connection made in the menus goes through the game server's relay.
	bool s_StartedFromMenus = false; //!< Whether the game was set up in the menus, which it then goes back to when it is over, rather than the program quitting.
	bool s_LeaveIsWanted = false; //!< Whether this machine's player asked to leave the game.
	InputScheme s_OwnControlSchemes[c_PlayerCount]; //!< The control schemes that the players of this machine had before the game took them over.
	std::string s_ControlSchemeTexts[c_PlayerCount]; //!< The control scheme that each player's machine asked for, as text. Empty for mouse and keyboard.
	bool s_ControlSchemesAreTakenOver = false; //!< Whether the control schemes are the game's, and the players' own are to be put back.
	Clock::time_point s_LastHeardFrom; //!< When something last arrived from the other machine.
	uint64_t s_LaunchAgreement = 0;
	std::string s_PairLaunchReply;
	bool s_AligningPair = false;
	bool s_SentStart = false;
	uint64_t s_LaunchSceneHash = 0; //!< Full qualified scene agreement for both launch transports.
	bool s_PeerIsGone = false; //!< Whether the other machine has disconnected.
	std::atomic<bool> s_SendWasRefused = false; //!< Whether the other machine refused something that it was sent, which a machine does when the game on it is no longer there.
	std::string s_PeerName = c_NoPeerName; //!< What the other machine's player is called.
	std::function<void()> s_WaitCallback; //!< What keeps the window alive and drawn while this machine waits for the other one.
	std::string s_WaitText; //!< What the player is shown about the wait that is going on, if one is.
	std::optional<MatchAction> s_ConfirmAction;
	Mask s_WaitKickSlots = 0;
	struct OverlayMouse {
		SDL_FPoint cursor{};
		SDL_Rect bounds{};
		int width = 0, height = 0;
		NetLockstep::Overlay displayed;
		bool clicked = false;
	};
	OverlayMouse s_Mouse;
	int s_KickTarget = -1;
	std::string s_EndingText; //!< What ended the game, shown over it for a moment before the lobby.
	std::string s_LagReason; //!< Why this machine's player noticed waiting lately, for the status line, or nothing.
	Clock::time_point s_LagWindowStart; //!< When the few seconds that s_LagReason is worked out from began.
	double s_LagWindowWaitedMS = 0.0; //!< How long this machine waited for the other one's input in them.
	int s_LagWindowConnectionSigns = 0; //!< How many times in them the other machine said that it waited, or a ping came back too late for the input delay.
	bool s_ChatOpen = false; //!< Whether this machine's player is typing a chat line, which keeps their key presses from the simulation.
	std::string s_ChatText; //!< What this machine's player has typed so far.
	std::set<SDL_Scancode> s_HeldKeys; //!< The keys of this machine that the simulation has been told are down.
	struct ChatEntry {
		int Player;
		std::string Text;
		Clock::time_point Applied;
	};
	std::deque<ChatEntry> s_ChatLines; //!< The chat lines that have been applied this match.
	int s_ChatScroll = 0; //!< Messages below the visible window. Zero follows incoming chat.
	int s_ChatRowLimit = SettingsMan::c_MaxChatHeight + 1;
	float s_ChatWheelRemainder = 0;
	Clock::time_point s_ChatLingerUntil;
	bool s_Paused = false; //!< Whether a player has paused the game.
	int s_PausedBy = 0; //!< Which player paused it.
	long long s_ResumeAtUpdate = 0; //!< The simulation update at which the paused game carries on, or 0 if it hasn't been resumed. The players get a few seconds of warning.
	bool s_ApplyingInput = false; //!< Whether input is being handed back to UInputMan, and so shouldn't be captured.

	long long s_SimUpdate = 0; //!< How many simulation updates have begun.
	long long s_LocalCompleteThrough = 0; //!< The last simulation update that all of this machine's input has been decided for.
	long long s_RemoteAckedThrough = 0; //!< The last simulation update that the other machine has confirmed having all of this machine's input for.
	long long s_RemoteCompleteThrough = 0; //!< The last simulation update that all of the other machine's input has arrived for.
	std::vector<std::string> s_PendingLines; //!< This machine's input since the last simulation update began.
	std::map<long long, std::vector<std::string>> s_UnconfirmedLines; //!< This machine's input that the other machine hasn't confirmed having, by the simulation update it gets applied in.
	std::map<long long, std::vector<std::string>> s_InputLines[c_PlayerCount]; //!< The input of each player that is yet to be applied, by the simulation update it gets applied in.

	std::map<long long, uint64_t> s_StateHashes[c_PlayerCount]; //!< The state hashes of each machine that haven't been compared yet, by simulation update.
	/// What a state hash is made from, the objects' hash and the next random number, with more of the state beside it that a desync's log line tells.
	struct StateHashParts {
		TerrainSync::Descriptor Terrain{};
		int TerrainSlice = -1;
		uint64_t Objects = 0;
		uint32_t RandomNumber = 0;
		uint32_t MasterLuaRandomNumber = 0;
		std::vector<uint32_t> LuaRandomNumbers;
		std::array<float, Activity::MaxTeamCount> Gold{};
		int ActivityState = 0;
		std::vector<MovableMan::ActorDumpValues> Actors; //!< Written out if this is the hash a desync is found at, so the two machines' logs tell which Actors differed then.
	};
	std::map<long long, StateHashParts> s_StateHashParts; //!< What this machine's state hashes that haven't been compared yet were made from, and more of the state at the time. The two machines' logs tell which of those stopped matching.
	std::deque<std::pair<long long, uint64_t>> s_UnconfirmedHashes; //!< Local samples awaiting contiguous confirmation, independent of input ACKs.
	long long s_LastComparedHashUpdate = 0; //!< The latest simulation update that state hashes have been compared for.
	long long s_MatchedHashCount = 0; //!< How many state hashes have been compared and matched.

	bool s_LeaveInputUpdateOpen = false; //!< Whether the input delay shrinks by one after this simulation update. The next update's input then goes to the same update as this one's, so that update isn't complete yet.
	long long s_StallAllowance = 0; //!< How many simulation updates of input delay are added because the other machine had to wait for this one's input.
	long long s_LastStallAllowanceChange = 0; //!< The simulation update that the stall allowance last changed in.
	std::deque<long long> s_StallNoticesReceived; //!< The simulation updates that the other machine lately said it had to wait in.
	long long s_LastStallNotice = 0; //!< The simulation update that this machine last told the other one that it had to wait in.
	std::deque<double> s_PingSamplesMS; //!< The latest measurements of how long a message takes to get to the other machine and back, in milliseconds.
	struct GroupTiming {
		Clock::time_point lastReady;
		double workMS = 0;
		bool slow = false;
		std::optional<Clock::time_point> blocked;
		std::array<double, 4> waitedMS{};
		bool logEvents = false;
		Mask testDrops = 0;
		Tick stopAfter = 0;
		std::string_view meshCase;
		std::array<std::optional<Route>, 4> paths{};
		uint64_t changes = 0, duplicates = 0;
	};
	GroupTiming s_Group;
	InputDelayRule s_InputDelayRule; //!< Decides the input delay from the measurements.
	bool s_MeetingAtStart = false; //!< Whether the machines are measuring the ping while they wait for each other at the start of the game.
	long long s_FirstStartAnswerUS = -1; //!< When the first answer to a measurement at the start came, by GetClockUS, or -1. Measurements sent before then waited for the other machine to load, and are left out.
	bool s_StartLineReceived = false; //!< Whether the host said to send the first input.

	long long s_StalledUpdateCount = 0; //!< How many simulation updates had to wait for the other machine's input.
	double s_StalledMS = 0; //!< How long simulation updates have waited for the other machine's input in total, in milliseconds.
	long long s_SentMessageCount = 0; //!< How many datagrams this machine has sent, counting the pieces of a split message one by one, and those the artificial loss threw away. For menu matches this comes from NetLinks.
	long long s_LostMessageCount = 0; //!< How many of those datagrams the artificial loss has thrown away.
	std::mt19937_64 s_SendRandom{std::random_device{}()}; //!< Which datagrams the artificial loss throws away. Apart from s_LocalRandom, which is the main thread's, since the sender thread sends too. Guarded by s_SendMutex.
	std::mutex s_SendMutex; //!< Keeps the pieces of a message together, and guards the numbers below, since the sender thread sends too.
	size_t s_BenchmarkBytes = 0;
	size_t s_LargestDatagramSent = 0; //!< The most bytes a datagram this machine sent had.
	long long s_SplitMessageCount = 0; //!< How many messages went as more than one piece.
	bool s_TooLongLogged = false; //!< Whether a message that was too long to send has been logged.
	Clock::time_point s_LastSentAt; //!< When this machine last sent something. Guarded by s_SendMutex.
	Clock::duration s_LongestSilence{}; //!< The longest this machine went without sending since the lobby handed over the connection. Guarded by s_SendMutex.
	NetFragments::Joiner s_Joiner; //!< Puts what comes in back together.

	std::mutex s_HeldBackMutex; //!< Guards what is being held back, which the sender thread shares with the main thread.
	struct HeldMessage {
		Clock::time_point when;
		std::string text;
		int socket = -1;
		sockaddr_in endpoint{};
	};
	std::deque<HeldMessage> s_HeldBackMessages; //!< What is being held back for the artificial latency, with when each is to be sent.
	Clock::time_point s_ArtificialLinkFreeAt; //!< When the artificially slow connection is done sending what it was given so far.
	double s_WaitedMS = 0.0; //!< How long this machine waited for the other one's input in all, since the first wait, in milliseconds.
	double s_WaitedSinceTakenS = 0.0; //!< How long this machine waited for the other one's input since TakeWaitedSeconds last took it, in seconds.
	Clock::time_point s_WaitedLastTaken; //!< When TakeWaitedSeconds was last called.
	double s_LastUpdateWaitS = 0.0; //!< How long this machine waited for the other one's input in the latest update, in seconds.
	bool s_NewFrame = false; //!< Whether a frame began since the last update, which TakeWaitedSeconds is called at the start of.
	int s_FramesSinceTiming = 0; //!< How many frames had updates in them since the last timing line.
	std::optional<Clock::time_point> s_WaitCountingStart; //!< When the first wait ended. That one is the other machine loading, so the waiting is counted from there.
	std::optional<Clock::time_point> s_SpikeStartedAt; //!< When the artificial lag spike started, once it has.
	constexpr std::chrono::milliseconds c_ArtificialLinkQueue(500); //!< How long what the artificially slow connection was given can wait to be sent before more of it is thrown away, as a router's buffer does.
	std::thread s_SenderThread; //!< Sends what is being held back when its time comes, so that the artificial latency doesn't also wait for the next simulation update.
	std::atomic<bool> s_SenderThreadRunning = false; //!< Whether the sender thread is to keep going.
	std::thread s_KeepAliveThread; //!< Tells the other machine that this one is still there while it does something long that sends nothing, such as loading.
	std::atomic<bool> s_KeepAliveRunning = false; //!< Whether the keep-alive thread is to keep going.
	std::mt19937_64 s_LocalRandom{std::random_device{}()}; //!< Random numbers for what has nothing to do with the simulation: how long the artificial jitter holds a message, and new seeds for the simulation's random numbers.

	uint64_t s_MatchID = 0; //!< The number that the host picked for the match, which all players report it to the lobby server by.
	/// Where the reports about the match go, which a thread looks up so that the game doesn't wait for it, as the lobby does. The thread has a share of its own, so a game that quits first leaves it nothing freed to write to.
	struct StatsLookup {
		std::mutex Mutex;
		std::optional<sockaddr_in> Address; //!< Set once the look-up has found it.
		bool Done = false; //!< Whether the look-up is over, found or not.
		double Seconds = 0.0; //!< How long the look-up took.
	};
	/// What the reports to the lobby server about the match go by, besides what the game keeps for itself. All of it is for the whole match so far, so that the last report tells all of it.
	struct MatchReport {
		std::shared_ptr<StatsLookup> Lookup; //!< Where the reports go, or nothing when they are off.
		bool Released = false; //!< A cancelled menu launch never became a match.
		int Sent = 0; //!< How many reports there have been, which the next one is numbered after.
		bool LookupIsLogged = false; //!< Whether the log says yet where the server was found, or that it wasn't.
		bool SendFailureIsLogged = false; //!< Whether the log says yet that a report couldn't be sent.
		Clock::time_point NextAt; //!< When the next report is due, besides the one at the end.
		const char* End = nullptr; //!< How the match ended, once EndGame said. One that ends without, as when the program is closed, was left.
		long long Updates = 0; //!< How many simulation updates have begun, counted on through rebuilds, which count s_SimUpdate over.
		long long LargestDelay = 0; //!< The longest the input delay has been, in simulation updates.
		long long Desyncs = 0; //!< How many times the machines were found to have stopped matching.
		long long Repairs = 0; //!< How many times they were got matching again.
		long long RepairBytes = 0; //!< How much the host sent to get them matching, or this machine got from it, in bytes.
		std::array<long long, 1000> PingsByMS{}; //!< How many ping measurements took each whole number of milliseconds.
		double WorstPingMS = 0.0;
		std::array<long long, 1000> FramesByMS{}; //!< How many frames took this machine each whole number of milliseconds, apart from waiting for the other one. The last counts those of a second or more.
		double WorstFrameMS = 0.0;
	};
	MatchReport s_Report; //!< About the match being played, started over with each.

	/// Counts a time by the whole millisecond, the last count taking all that are longer.
	void CountMS(std::array<long long, 1000>& countsByMS, double ms) {
		++countsByMS[static_cast<size_t>(std::clamp(std::llround(ms), 0LL, 999LL))];
	}

	/// Gets the typical one of the times counted: the middle one, or the higher of the two in the middle, as the ping that the input delay goes by.
	/// @return The time in milliseconds, or 0 when none were counted.
	long long GetTypicalMS(const std::array<long long, 1000>& countsByMS) {
		long long total = std::accumulate(countsByMS.begin(), countsByMS.end(), 0LL);
		long long counted = 0;
		for (size_t ms = 0; ms < countsByMS.size(); ++ms) {
			counted += countsByMS[ms];
			if (counted > total / 2) {
				return static_cast<long long>(ms);
			}
		}
		return 0;
	}

	/// Adds a value to the end of something to send, as its bytes.
	template <typename ValueType>
	void AppendValue(std::string& blob, const ValueType& value) {
		blob.append(reinterpret_cast<const char*>(&value), sizeof(value));
	}

	/// Takes a value off the front of something that arrived. Returns whether there was enough left for it.
	template <typename ValueType>
	bool TakeValue(std::string_view& blob, ValueType& value) {
		if (blob.size() < sizeof(value)) {
			return false;
		}
		std::memcpy(&value, blob.data(), sizeof(value));
		blob.remove_prefix(sizeof(value));
		return true;
	}

	// Keep small corrections in one datagram. Only digest and correction packets use this envelope.
	std::string PackCorrection(std::string raw) {
		if (raw.size() <= c_BlobPartSize || raw.size() > c_MaxBlobSize) {
			return raw;
		}
		std::string packed("Z");
		AppendValue(packed, static_cast<uint32_t>(raw.size()));
		const size_t header = packed.size();
		uLongf size = raw.size() - header - 1;
		packed.resize(header + size);
		if (compress2(reinterpret_cast<Bytef*>(packed.data() + header), &size, reinterpret_cast<const Bytef*>(raw.data()), raw.size(), Z_BEST_SPEED) != Z_OK) {
			return raw;
		}
		packed.resize(header + size);
		return packed;
	}

	bool UnpackCorrection(std::string& packet) {
		if (!packet.starts_with('Z')) {
			return true;
		}
		std::string_view input(packet);
		input.remove_prefix(1);
		uint32_t length;
		if (!TakeValue(input, length) || length <= packet.size() || length > c_MaxBlobSize) {
			return false;
		}
		std::string raw(length, '\0');
		uLongf size = length;
		uLong consumed = input.size();
		if (uncompress2(reinterpret_cast<Bytef*>(raw.data()), &size, reinterpret_cast<const Bytef*>(input.data()), &consumed) != Z_OK ||
		    size != length || consumed != input.size() || (raw.front() != c_DigestBlob && raw.front() != c_ObjectsBlob && raw.front() != c_RemovalsBlob)) {
			return false;
		}
		packet = std::move(raw);
		return true;
	}

	/// Gets the bitmap of a team's fog, its unseen layer.
	/// @return The bitmap, or nullptr if the team has no fog.
	BITMAP* GetFogBitmap(int team) {
		const Scene* scene = g_SceneMan.GetScene();
		const SceneLayer* unseenLayer = scene ? scene->GetUnseenLayer(team) : nullptr;
		return unseenLayer ? unseenLayer->GetBitmap() : nullptr;
	}

	/// Forgets the fog pixels that were revealed lately, which the fog's clean-up goes on from in the next update. The machines can have had them differently, so both forget them when a correction makes their fog the same.
	// shortcut: the clean-up around those is skipped, which leaves a few stray unseen pixels the same on both machines. Send the host's list instead if that shows.
	void ForgetRevealedFog() {
		if (Scene* scene = g_SceneMan.GetScene()) {
			for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
				// Its other list, of the pixels cleaned up, is moved into this one by the end of every Scene::Update.
				scene->GetSeenPixels(team).clear();
			}
		}
	}

	TerrainSync::Layers TerrainLayers() {
		auto* terrain = g_SceneMan.GetTerrain();
		return terrain ? TerrainSync::Layers{terrain->GetMaterialBitmap(), terrain->GetFGColorBitmap(), terrain->GetBGColorBitmap()} : TerrainSync::Layers{};
	}

	auto RecoveryLayers() {
		std::array<TerrainSync::Layers, 1 + Activity::MaxTeamCount> groups{};
		groups[0] = TerrainLayers();
		for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
			groups[team + 1][0] = GetFogBitmap(team);
		}
		return groups;
	}

	uint64_t VerificationHash();

	/// Gets a hash of every team's gold. Gold is the Activity's, so recreating objects doesn't set it, and gold that differs means the Activity itself went its own way.
	uint64_t GetGoldHash() {
		StateHasher hasher;
		if (const Activity* activity = g_ActivityMan.GetActivity()) {
			for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
				hasher.Add(activity->GetTeamFunds(team));
			}
		}
		return hasher.GetHash();
	}

	/// Gets a hash of each tile of the terrain and of the fog.
	std::vector<uint64_t> GetTileHashes() {
		return TerrainSync::Tiles(RecoveryLayers());
	}

	/// Gets the hash of the simulation state that the machines compare.
	/// @param parts Where to put what the hash is made from, and more of the state that a desync's log line tells, if anywhere.
	/// @param fogSlice Which of the c_FogHashSlices slices of the fog's rows to hash, or -1 for all of it.
	/// @param terrainSlice Live terrain slice, or -1 when launch or verification measures terrain separately.
	uint64_t GetStateHash(StateHashParts* parts = nullptr, int fogSlice = -1, int terrainSlice = -1) {
		StateHasher hasher;
		g_MovableMan.HashState(hasher);
		// The objects can stay the same for a good while after the random numbers have stopped matching, so those are compared too.
		uint32_t nextRandomNumber = g_RandomGenerator.PeekNext();
		if (parts) {
			parts->Objects = hasher.GetHash();
			parts->RandomNumber = nextRandomNumber;
			// The rest isn't compared, only logged, to tell which part of the state stopped matching first.
			parts->MasterLuaRandomNumber = g_LuaMan.GetMasterScriptState().GetRandomGenerator().PeekNext();
			parts->LuaRandomNumbers.clear();
			for (const LuaStateWrapper& luaState: g_LuaMan.GetThreadedScriptStates()) {
				parts->LuaRandomNumbers.push_back(luaState.GetRandomGenerator().PeekNext());
			}
			if (const Activity* activity = g_ActivityMan.GetActivity()) {
				for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
					parts->Gold[team] = activity->GetTeamFunds(team);
				}
				parts->ActivityState = activity->GetActivityState();
			}
			parts->Actors = g_MovableMan.GetActorDumpValues();
		}
		hasher.Add(nextRandomNumber);
		// The fog decides where the AI of the players' actors goes. Without Fog of War there is none, and the hash is as it was.
		for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
			if (const BITMAP* fog = GetFogBitmap(team)) {
				int firstRow = fogSlice < 0 ? 0 : fog->h * fogSlice / c_FogHashSlices;
				int endRow = fogSlice < 0 ? fog->h : fog->h * (fogSlice + 1) / c_FogHashSlices;
				for (int y = firstRow; y < endRow; ++y) {
					hasher.AddBytes(fog->line[y], static_cast<size_t>(fog->w));
				}
			}
		}
		if (terrainSlice >= 0) {
			const auto terrain = TerrainSync::Measure(TerrainLayers(), terrainSlice);
			for (const auto& layer: terrain) {
				hasher.Add(layer.present);
				hasher.Add(layer.width);
				hasher.Add(layer.height);
				hasher.Add(layer.hash);
			}
			if (parts) {
				parts->Terrain = terrain;
				parts->TerrainSlice = terrainSlice;
			}
		}
		return hasher.GetHash();
	}

	std::string DescribeTerrain(const TerrainSync::Descriptor& layers, long long tick, int slice) {
		std::string sample = std::format("terrain {} epoch {} update {} slice {}", slice < 0 ? "launch" : "live", s_Epoch, tick, slice);
		for (const auto& layer: layers) {
			sample += std::format(" {}x{}/{:016x}", layer.width, layer.height, layer.hash);
		}
		auto* scene = g_SceneMan.GetScene();
		std::string name = scene ? scene->GetPresetName() : "unknown";
		if (name.find_first_of("/\\\r\n\t") != name.npos) {
			name = "redacted";
		}
		return sample + " scene " + name;
	}

	/// Describes what a state hash was made from, and the rest of the state kept beside it, for the log.
	/// @param parts What GetStateHash put there.
	/// @return The description, as "objects …, random number …, master Lua random number …, Lua random numbers …, gold …, activity state …".
	std::string DescribeStateHashParts(const StateHashParts& parts, long long tick) {
		auto bits = [](float value) { uint32_t result; std::memcpy(&result, &value, sizeof(result)); return result; };
		std::string luaRandomNumbers;
		for (uint32_t luaRandomNumber: parts.LuaRandomNumbers) {
			luaRandomNumbers += std::format("{}{:08x}", luaRandomNumbers.empty() ? "" : " ", luaRandomNumber);
		}
		std::string gold;
		for (float teamGold: parts.Gold) {
			gold += std::format("{}{} [{:08x}]", gold.empty() ? "" : " ", teamGold, bits(teamGold));
		}
		return std::format("objects {:016x}, random number {:08x}, master Lua random number {:08x}, Lua random numbers {}, gold {}, activity state {}, {}", parts.Objects, parts.RandomNumber, parts.MasterLuaRandomNumber, luaRandomNumbers, gold, parts.ActivityState, DescribeTerrain(parts.Terrain, tick, parts.TerrainSlice));
	}


	/// Starts all the random number generators that the simulation uses over from a seed. Doing this with the same seed on both machines gets their random numbers matching, whatever they were up to.
	void SeedSimRandomGenerators(uint64_t seed) {
		// Every time the machines are made the same, what input each has seen so far has to be made the same along with the rest.
		g_UInputMan.ResetSharedInputState();
		g_RandomGenerator.Seed(seed);
		// Which script state the next scripted object goes to decides which random numbers its scripts get.
		g_LuaMan.RestartScriptStateAssignment();
		g_LuaMan.GetMasterScriptState().SeedRandomGenerators(seed + 1);
		uint64_t luaStateSeed = seed + 2;
		for (LuaStateWrapper& luaState: g_LuaMan.GetThreadedScriptStates()) {
			luaState.SeedRandomGenerators(luaStateSeed++);
		}
	}

	/// Gets the time on this machine's clock, in microseconds.
	long long GetClockUS() {
		return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
	}

	/// What is kept of the match's log for the evidence of its desyncs, which goes to the lobby server as the reports do, to tell why the machines stopped matching without asking the players for their logs.
	struct EvidenceCapture {
		int Count = 0; //!< How many desyncs of the match have had their evidence kept.
		bool IsOpen = false; //!< Whether the log is being kept for a desync now.
		Clock::time_point OpenedAt; //!< When it started being kept for that desync.
		bool HasDump = false; //!< Whether the Actors have been dumped since then.
		std::string Text; //!< The evidence of that desync so far.
		std::deque<std::pair<Clock::time_point, std::string>> InputLines; //!< The timing and input lines of the last c_EvidenceInputSpan, with when each was logged.
	};
	std::mutex s_EvidenceMutex; //!< Guards what is kept for the evidence, since a thread that sends can write to the log too.
	EvidenceCapture s_Evidence; //!< What is kept for the evidence of the match's desyncs, started over with each match.
	// Both are logged before the match's reports start over, so they are kept apart from the rest.
	std::string s_EvidenceHeader; //!< This game's "=== Lockstep:" line, which the evidence starts with so that it reads as a game of the log.
	std::string s_EvidenceSetup; //!< How the game was set up in the lobby, as logged, which the evidence has next. Empty for a game started from the command line.
	/// When the next piece of evidence can be sent, which the threads that send the evidence of different desyncs share so that together they keep to c_EvidencePieceInterval. Each has a share of its own, so a game that quits first leaves it nothing freed.
	struct EvidencePacer {
		std::mutex Mutex; //!< Held by a thread from waiting for its turn until it has sent, so the pieces go one at a time.
		Clock::time_point NextSendAt;
	};
	std::shared_ptr<EvidencePacer> s_EvidencePacer = std::make_shared<EvidencePacer>(); //!< Taken by each thread that sends evidence as it starts.

	/// Takes a finished line of the log, without its time, for the evidence of a desync.
	void OnLogLine(std::string_view line) {
		std::lock_guard<std::mutex> lock(s_EvidenceMutex);
		if (line.starts_with("=== Lockstep:")) {
			s_EvidenceHeader = line;
		} else if (line.starts_with("Lockstep timing") || line.starts_with("Lockstep input")) {
			s_Evidence.InputLines.emplace_back(Clock::now(), line);
			while (Clock::now() - s_Evidence.InputLines.front().first > c_EvidenceInputSpan) {
				s_Evidence.InputLines.pop_front();
			}
		}
		// Chat, and the lines that name the other player, aren't for sending.
		if (!s_Evidence.IsOpen || line.starts_with("Lockstep chat:") || line.starts_with("Lockstep removed:") || line.starts_with("Lockstep: still ") || line.starts_with("Lockstep: starting a game from the menus with")) {
			return;
		}
		s_Evidence.HasDump = s_Evidence.HasDump || line.starts_with("Lockstep dump at update");
		if (s_Evidence.Text.size() <= c_MaxEvidenceSize) {
			s_Evidence.Text.append(line) += '\n';
			if (s_Evidence.Text.size() > c_MaxEvidenceSize) {
				s_Evidence.Text += c_EvidenceLeftOutLine;
			}
		}
	}

	/// Cuts the evidence of a desync into pieces to send, each compressed on its own, so that a lost one loses only its own lines. A piece takes whole lines where it can, and a line that is too long for one is cut into slices.
	/// @param text The evidence.
	/// @return The pieces, base64 encoded, c_MaxEvidencePieces at most. When more would be needed, the last one says that the rest was left out instead.
	std::vector<std::string> PackEvidence(std::string_view text) {
		auto compress = [](std::string_view raw) {
			uLongf size = compressBound(static_cast<uLong>(raw.size()));
			std::string packed(size, '\0');
			compress2(reinterpret_cast<Bytef*>(packed.data()), &size, reinterpret_cast<const Bytef*>(raw.data()), static_cast<uLong>(raw.size()), Z_BEST_COMPRESSION);
			packed.resize(size);
			return packed;
		};
		// Where each line, or slice of a long one, ends.
		std::vector<size_t> ends;
		for (size_t start = 0; start < text.size(); start = ends.back()) {
			size_t lineEnd = text.find('\n', start);
			ends.push_back(std::min(lineEnd == std::string_view::npos ? text.size() : lineEnd + 1, start + c_EvidenceSliceSize));
		}
		std::vector<std::string_view> slices;
		// One more piece than can be sent tells that some has to be left out.
		for (size_t first = 0, start = 0; first < ends.size() && slices.size() <= c_MaxEvidencePieces;) {
			auto fits = [&](size_t last) { return compress(text.substr(start, ends[last] - start)).size() <= c_MaxEvidencePieceSize; };
			// The most lines from the first that fit, by doubling and then halving, since compressing again for each line added would take long. The first alone always fits.
			size_t good = first;
			size_t bad = ends.size();
			for (size_t step = 1; good + step < bad; step *= 2) {
				if (!fits(good + step)) {
					bad = good + step;
					break;
				}
				good += step;
			}
			while (bad - good > 1) {
				size_t middle = good + (bad - good) / 2;
				if (fits(middle)) {
					good = middle;
				} else {
					bad = middle;
				}
			}
			slices.push_back(text.substr(start, ends[good] - start));
			start = ends[good];
			first = good + 1;
		}
		std::string leftOut;
		if (slices.size() > c_MaxEvidencePieces) {
			slices.resize(c_MaxEvidencePieces - 1);
			// On a line of its own, after a slice of a long line too.
			leftOut = (slices.back().ends_with('\n') ? "" : "\n") + std::string(c_EvidenceLeftOutLine);
			slices.push_back(leftOut);
		}
		std::vector<std::string> pieces;
		for (std::string_view slice: slices) {
			pieces.push_back(base64_encode(compress(slice)));
		}
		return pieces;
	}

	/// Sends the evidence of a desync to the lobby server, from a thread of its own that has its own copy of everything it goes by, so that nothing waits for it and a game that quits first leaves it nothing freed.
	/// The thread packs the evidence, waits for the server's address if the look-up isn't over yet, and sends all of the pieces from a socket of its own, then all of them again a minute later. It takes turns with the threads of other desyncs, so that this machine sends 5 pieces a second at most. Whatever is unsent when the game closes is lost.
	/// @param text The evidence.
	/// @param number Which desync of the match it is, from 1.
	void SendEvidence(std::string text, int number) {
		// Test only: a line of this many letters, which don't compress much, to make the evidence take many pieces.
		static const char* s_TestPad = std::getenv("CCCP_NET_EVIDENCE_PAD");
		long long padSize = s_TestPad ? std::clamp(std::atoll(s_TestPad), 0LL, 4000000LL) : 0;
		std::thread([text = std::move(text), number, padSize, lookup = s_Report.Lookup, pacer = s_EvidencePacer, matchID = s_MatchID, player = NetLockstep::GetLocalPlayer() + 1]() mutable {
			if (padSize > 0) {
				std::minstd_rand letters;
				for (long long i = 0; i < padSize; ++i) {
					text += static_cast<char>('a' + letters() % 26);
				}
				text += '\n';
			}
			std::vector<std::string> pieces = PackEvidence(text);
			std::optional<sockaddr_in> address;
			bool isLookedUp = false;
			for (int waitedS = 0; !isLookedUp && waitedS <= c_EvidenceLookupWaitS; ++waitedS) {
				if (waitedS > 0) {
					std::this_thread::sleep_for(std::chrono::seconds(1));
				}
				std::lock_guard<std::mutex> lock(lookup->Mutex);
				address = lookup->Address;
				isLookedUp = lookup->Done;
			}
			int evidenceSocket = address ? NetSocket::OpenUDP() : -1;
			for (int pass = 0; pass < 2 && evidenceSocket >= 0; ++pass) {
				if (pass > 0) {
					std::this_thread::sleep_for(c_EvidenceResendDelay);
				}
				for (size_t part = 0; part < pieces.size(); ++part) {
					std::string datagram = std::format("CCO3 desync\nv=1\nmatch={:016x}\nplayer={}\nn={}\npart={}\nparts={}\ndata={}", matchID, player, number, part + 1, pieces.size(), pieces[part]);
					// One piece at a time for the whole machine, each one at least the interval after the last one actually went.
					std::lock_guard<std::mutex> lock(pacer->Mutex);
					std::this_thread::sleep_until(pacer->NextSendAt);
					sendto(evidenceSocket, datagram.data(), datagram.size(), 0, reinterpret_cast<const sockaddr*>(&*address), sizeof(sockaddr_in));
					pacer->NextSendAt = Clock::now() + c_EvidencePieceInterval;
				}
			}
			NetSocket::Close(evidenceSocket);
		}).detach();
	}

	/// Starts keeping the log for the evidence of a desync, after this game's header, how it was set up and its latest timing and input lines. Not when it is being kept already, the match's stats are off or c_MaxEvidenceCaptures desyncs were kept already.
	void OpenEvidenceCapture(bool launch = false) {
		std::lock_guard<std::mutex> lock(s_EvidenceMutex);
		if (NetLockstep::StatsDisabled() || !s_Report.Lookup || s_Evidence.IsOpen || s_Evidence.Count >= c_MaxEvidenceCaptures) {
			return;
		}
		++s_Evidence.Count;
		s_Evidence.IsOpen = true;
		s_Evidence.OpenedAt = Clock::now();
		s_Evidence.HasDump = false;
		s_Evidence.Text = s_EvidenceHeader + "\n" + (launch ? "" : s_EvidenceSetup);
		s_Evidence.Text += std::format("Lockstep participants: {}\n", s_Participants);
		if (launch) {
			return;
		}
		for (const auto& [loggedAt, line]: s_Evidence.InputLines) {
			s_Evidence.Text += line + "\n";
		}
	}

	/// Stops keeping the log for the evidence of a desync, if it is being kept, and sends what was kept.
	void CloseEvidenceCapture() {
		std::string text;
		int number = 0;
		{
			std::lock_guard<std::mutex> lock(s_EvidenceMutex);
			if (!s_Evidence.IsOpen) {
				return;
			}
			s_Evidence.IsOpen = false;
			text = std::exchange(s_Evidence.Text, {});
			number = s_Evidence.Count;
		}
		SendEvidence(std::move(text), number);
	}

	std::ofstream s_LogFile; //!< The log of the games that this machine plays, for players to send in when something goes wrong.

	/// Passes what is written to it on to the log file, with the time at the start of each line there, and to stderr if wanted. Each finished line goes to OnLogLine too.
	class LogBuffer : public std::streambuf {
	public:
		explicit LogBuffer(bool toStderr) :
		    m_ToStderr(toStderr) {}

	protected:
		int overflow(int character) override {
			if (character == traits_type::eof()) {
				return traits_type::not_eof(character);
			}
			if (m_ToStderr) {
				std::cerr.put(static_cast<char>(character));
			}
			if (s_LogFile.is_open()) {
				if (m_AtLineStart) {
					long long secondOfDay = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() % 86400;
					s_LogFile << std::format("{:02}:{:02}:{:02} ", secondOfDay / 3600, secondOfDay / 60 % 60, secondOfDay % 60);
				}
				s_LogFile.put(static_cast<char>(character));
			}
			m_AtLineStart = character == '\n';
			if (m_AtLineStart) {
				OnLogLine(m_Line);
				m_Line.clear();
			} else {
				m_Line += static_cast<char>(character);
			}
			return character;
		}

		int sync() override {
			if (m_ToStderr) {
				std::cerr.flush();
			}
			s_LogFile.flush();
			return 0;
		}

	private:
		bool m_ToStderr; //!< Whether what is written goes to stderr as well.
		bool m_AtLineStart = true; //!< Whether what is written next starts a line.
		std::string m_Line; //!< What has been written of the line so far.
	};

	LogBuffer s_LogBuffer(true);
	LogBuffer s_DetailLogBuffer(std::getenv("CCCP_NET_LOG") != nullptr);
	std::ostream s_Log(&s_LogBuffer); //!< Where what happens in a game is told: stderr, and the log file.
	std::ostream s_DetailLog(&s_DetailLogBuffer); //!< Where the details of a game go, like its timings once a second: the log file, and stderr too with CCCP_NET_LOG.

	// Keep the initial values until the whole roster is released, even if a
	// later verification fails or a player leaves after applying a patch.
	struct LaunchEvidence {
		bool Pending = false;
		bool Changed = false;
		size_t Tiles = 0;
		std::string Sample;
	} s_LaunchEvidence;

	void FinishLaunchEvidence(bool verified) {
		auto& launch = s_LaunchEvidence;
		if (!std::exchange(launch.Pending, false) || (verified && !launch.Changed)) {
			return;
		}
		if (launch.Sample.empty()) {
			launch.Sample = DescribeTerrain(TerrainSync::Measure(TerrainLayers()), 0, -1);
		}
		OpenEvidenceCapture(true);
		s_Log << "Lockstep: " << launch.Sample << std::endl;
		s_Log << std::format("Lockstep launch P{} tiles {} {}", NetLockstep::GetLocalPlayer() + 1, launch.Tiles, verified ? "verified" : "cancelled") << std::endl;
		CloseEvidenceCapture();
	}

	// EndGame can run inside a transfer. Close each attempt once, before its evidence is sealed.
	void FinishRepair(std::string_view failure = {}) {
		if (s_Repair.start == Clock::time_point{}) {
			return;
		}
		const auto repair = std::exchange(s_Repair, Repair{});
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - repair.start).count();
		s_Log << std::format("Lockstep repair: update {} type {} reason {} duration {} ms{}", repair.update, repair.type,
		                     failure.empty() ? repair.reason : failure, ms, failure.empty() ? "" : " outcome failed") << std::endl;
	}

	// The first pixel is in the quiet top row of slice zero. Change it just
	// after sampling so a purely visual difference must wait a whole sweep.
	void InjectLiveTerrainFault() {
		if (s_SimUpdate != 120 || s_StartedFromMenus) {
			return;
		}
		if (const char* test = std::getenv("CCCP_NET_TEST_TERRAIN")) {
			constexpr std::array names{"live:material", "live:foreground", "live:background"};
			for (size_t i = 0; i < names.size(); ++i) {
				if (std::string_view(test) == names[i]) {
					if (auto* bitmap = TerrainLayers()[i]) {
						bitmap->line[0][0] ^= 1;
						s_Log << "Injected " << test << " after sample " << s_SimUpdate << std::endl;
					}
				}
			}
		}
	}

	uint64_t LiveStateHash() {
		static_assert(c_HashInterval == 1, "The fog and terrain sweeps require a sample every update.");
		const auto hash = GetStateHash(&s_StateHashParts[s_SimUpdate], static_cast<int>(s_SimUpdate % c_FogHashSlices), static_cast<int>(s_SimUpdate % c_TerrainHashSlices));
		InjectLiveTerrainFault();
		return hash;
	}

	/// Writes this machine's Actors to the log, once per simulation update that a correction happens at. Both machines do it at the same update, so their logs can be compared to tell which Actors differed and how.
	void DumpActorsForCorrection() {
		// A correction without a desync found here, as when only the other machine found it, has its evidence too.
		OpenEvidenceCapture();
		if (s_DumpedAtUpdate == s_SimUpdate) {
			return;
		}
		s_DumpedAtUpdate = s_SimUpdate;
		std::ostringstream actors;
		g_MovableMan.DumpActors(actors, "Lockstep actor: ");
		std::string lines = actors.str();
		s_DetailLog << std::format("Lockstep dump at update {}: {} actors.\n", s_SimUpdate, std::count(lines.begin(), lines.end(), '\n')) << lines;
		s_DetailLog.flush();
	}

	/// Writes the saved-game text of some of the objects that differ to the log, Actors first.
	/// @param uniqueIDs The objects that differ.
	void DumpSyncTexts(const std::vector<int64_t>& uniqueIDs) {
		// A big desync could differ in thousands of objects, which would swell the log.
		for (const MovableObject* movableObject: g_MovableMan.FindObjects(uniqueIDs, 10)) {
			std::string text = g_MovableMan.GetSyncText(movableObject);
			// A loose MOPixel's copy is binary, starting with the '!' that GetSyncText marks it with, which would make the log unreadable as text, so it gets a line in its place.
			if (text.starts_with('!')) {
				text = std::format("MOPixel\n\tCopyOf = loose MOPixel at {} {}, vel {} {}, age {}", movableObject->GetPos().m_X, movableObject->GetPos().m_Y, movableObject->GetVel().m_X, movableObject->GetVel().m_Y, movableObject->GetAge());
			}
			s_DetailLog << "Lockstep text of " << movableObject->GetUniqueID() << ":\n" << text << "\nLockstep end of text.\n";
		}
		s_DetailLog.flush();
	}

	/// Starts this machine's log of a game, after those of the games before it, so that a game that crashed is still there once the next one is played.
	void OpenLog(int slot) {
		constexpr const char* names[] = {"LogMultiplayerHost.txt", "LogMultiplayerJoiner.txt", "LogMultiplayerP3.txt", "LogMultiplayerP4.txt"};
		const char* testPath = s_TestRoster ? std::getenv("CCCP_NET_TEST_LOG") : nullptr;
		const char* fileName = testPath ? testPath : names[slot];
		s_LogFile.close();
		std::error_code error;
		// shortcut: the log starts over once it is past 5 MB, losing the games before. Keep a file per game if older ones turn out to be wanted.
		bool startOver = std::filesystem::file_size(fileName, error) > 5 * 1024 * 1024;
#ifdef _WIN32
		const char* system = "Windows";
#elif defined(__APPLE__)
		const char* system = "macOS";
#else
		const char* system = "Linux";
#endif
		s_LogFile.open(fileName, startOver ? std::ios::trunc : std::ios::app);
		s_Log << std::format("=== Lockstep: game {}, built {} {}, on {} {}-bit. The times are UTC.", c_VersionString, __DATE__, __TIME__, system, sizeof(void*) * 8) << std::endl;
	}

	/// Gets whether it is time to say in the log again what this machine is still waiting on, which shows where a game that seems frozen is stuck.
	/// @param lastLogged When it was last said. Set to now when it is time.
	/// @return Whether it is time.
	bool IsTimeToLogProgress(Clock::time_point& lastLogged) {
		if (Clock::now() - lastLogged < std::chrono::seconds(5)) {
			return false;
		}
		lastLogged = Clock::now();
		return true;
	}

	/// Gets how many seconds have gone by since a point in time.
	double SecondsSince(Clock::time_point start) {
		return std::chrono::duration<double>(Clock::now() - start).count();
	}

	/// Merges a movement of a mouse into the one before it, if that was of the same mouse, as one movement to where the second ended up, by both distances.
	/// @param previous The input line before, which becomes the merged movement.
	/// @param line The input line to merge into it.
	/// @return Whether the two were merged.
	bool MergeMouseMotion(std::string& previous, const std::string& line) {
		if (!previous.starts_with("m ") || !line.starts_with("m ")) {
			return false;
		}
		std::istringstream previousValues(previous.substr(2));
		std::istringstream values(line.substr(2));
		unsigned long previousMouse = 0;
		unsigned long mouse = 0;
		float previousX = 0, previousY = 0, previousXRel = 0, previousYRel = 0, x = 0, y = 0, xRel = 0, yRel = 0;
		previousValues >> previousMouse >> previousX >> previousY >> previousXRel >> previousYRel;
		values >> mouse >> x >> y >> xRel >> yRel;
		if (previousValues.fail() || values.fail() || mouse != previousMouse) {
			return false;
		}
		previous = std::format("m {} {} {} {} {}", mouse, x, y, previousXRel + xRel, previousYRel + yRel);
		return true;
	}

	/// Drops the earlier position of a gamepad stick or trigger from the row of them that the lines end with, if the line about to be added moves the same one again, since only where it ends up counts.
	/// @param lines The input lines so far.
	/// @param line The input line about to be added.
	void DropEarlierAxisPosition(std::vector<std::string>& lines, const std::string& line) {
		if (!line.starts_with("j a ")) {
			return;
		}
		// Everything but the value, with the space before it, so that one gamepad or axis number can't pass for the start of another.
		std::string_view axis = std::string_view(line).substr(0, line.rfind(' ') + 1);
		for (auto previous = lines.rbegin(); previous != lines.rend() && previous->starts_with("j a "); ++previous) {
			if (previous->starts_with(axis)) {
				lines.erase(std::next(previous).base());
				return;
			}
		}
	}

	/// Reports a failure to set up the connection, and quits. There are no managers around yet to report through.
	[[noreturn]] void FailSetup(const std::string& message) {
		s_Log << "Lockstep: " << message << std::endl;
		std::exit(EXIT_FAILURE);
	}

	/// Sends a message right away. A lost message is made up for by the next, so whether it got there isn't checked.
	/// @param text The message.
	/// @param lossPercent How many of each hundred datagrams of it the artificial loss throws away, a piece of a split message on its own as well. -1 for no artificial loss at all, which is for what is not to be lost.
	void SendNow(const std::string& text, int lossPercent = -1) {
		// A whole message that started like a piece would be taken for one.
		RTEAssert(!text.starts_with(NetFragments::c_PieceMark), "A lockstep message starts like a piece of a split one.");
		std::lock_guard<std::mutex> lock(s_SendMutex);
		if (s_Socket < 0) {
			return;
		}
		s_LongestSilence = std::max(s_LongestSilence, Clock::now() - s_LastSentAt);
		s_LastSentAt = Clock::now();
		std::vector<std::string> pieces = NetFragments::Split(text, NetFragments::NextMessageID());
		if (pieces.empty() && !s_TooLongLogged) {
			s_TooLongLogged = true;
			s_Log << "Lockstep: a message of " << text.size() << " bytes was too long to send." << std::endl;
		}
		s_SplitMessageCount += pieces.size() > 1;
		for (const std::string& piece: pieces) {
			s_LargestDatagramSent = std::max(s_LargestDatagramSent, piece.size());
			if (lossPercent >= 0) {
				++s_SentMessageCount;
				if (lossPercent > 0 && static_cast<int>(s_SendRandom() % 100) < lossPercent) {
					++s_LostMessageCount;
					continue;
				}
			}
			s_BenchmarkBytes += piece.size();
			if (send(s_Socket, piece.data(), piece.size(), 0) < 0 && NetSocket::WasRefused()) {
				s_SendWasRefused = true;
			}
		}
	}

	/// Stops telling the other machine that this one is still there, if it is being told.
	void StopKeepAlive() {
		if (s_KeepAliveThread.joinable()) {
			s_KeepAliveRunning = false;
			s_KeepAliveThread.join();
		}
	}

	/// Tells the other machine once a second that this one is still there, until StopKeepAlive, for while this machine does something long that sends nothing, such as loading. A home router can forget a connection after about 30 s without anything sent on it.
	/// The other machine takes the message as being heard from, and nothing else.
	/// @param epoch Which count of the simulation updates the message is from.
	void StartKeepAlive(int epoch) {
		StopKeepAlive();
		s_KeepAliveRunning = true;
		s_KeepAliveThread = std::thread([epoch]() {
			auto start = Clock::now();
			auto nextSend = start;
			// The other machine gives up on this one after c_WaitTimeoutS anyway, so a load that never ends doesn't keep it going.
			while (s_KeepAliveRunning && Clock::now() - start < std::chrono::seconds(c_WaitTimeoutS)) {
				// By the clock rather than by counting the sleeps, which a busy machine makes longer.
				if (Clock::now() >= nextSend) {
					if (s_Match) {
						// Only this thread touches the socket while the simulation
						// thread is inside the synchronous save or loader.
						if (s_Match->ReleasedForPlay()) {
							s_Match->Links().Pump();
						} else {
							s_Match->Pump();
						}
					} else {
						SendNow(std::format("{} e\n", epoch));
					}
					nextSend = Clock::now() + (s_Match ? std::chrono::milliseconds(10) : std::chrono::milliseconds(1000));
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
		});
	}

	std::string StartOfSentence(std::string text) {
		if (!text.empty()) {
			text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
		}
		return text;
	}

	bool AllowsAction(int slot, MatchAction action, int target = -1) {
		// Only committed membership counts, including for the command-line pair.
		NetRoster players;
		players.occupied = s_Participants;
		return players.Allows(slot, action, s_Paused ? s_PausedBy : -1, target);
	}

	void HandleSessionKey(SDL_Scancode key) {
		const auto local = NetLockstep::GetLocalPlayer();
		if (key == SDL_SCANCODE_RETURN && s_ConfirmAction) {
			const auto action = *s_ConfirmAction;
			s_ConfirmAction.reset();
			if (!AllowsAction(local, action, s_KickTarget)) {
				return;
			}
			if (action == MatchAction::Leave) {
				s_LeaveIsWanted = true;
			} else if (action == MatchAction::Kick && !s_WaitText.empty() && s_Match) {
				s_Match->ContinueWithout(s_KickTarget);
			} else if (s_WaitText.empty()) {
				if (action == MatchAction::Kick) {
					s_PendingLines.emplace_back("K " + std::to_string(s_KickTarget));
				} else {
					s_PendingLines.emplace_back(action == MatchAction::Restart ? "R" : "X");
				}
			}
		} else if (!local && !s_WaitText.empty() && s_Match && key >= SDL_SCANCODE_F2 && key <= SDL_SCANCODE_F4 &&
		           s_Match->ReconnectSeconds(key - SDL_SCANCODE_F1, Clock::now())) {
			s_KickTarget = key - SDL_SCANCODE_F1;
			s_ConfirmAction = MatchAction::Kick;
		} else if (key == SDL_SCANCODE_F10) {
			s_ConfirmAction = s_WaitText.empty() && AllowsAction(local, MatchAction::End) ? MatchAction::End : MatchAction::Leave;
		} else if (s_WaitText.empty() && s_StartedFromMenus) {
			if (key == SDL_SCANCODE_F9 && AllowsAction(local, MatchAction::Restart)) {
				s_ConfirmAction = MatchAction::Restart;
			} else if (key >= SDL_SCANCODE_F2 && key <= SDL_SCANCODE_F4 && AllowsAction(local, MatchAction::Kick, key - SDL_SCANCODE_F1)) {
				s_ConfirmAction = MatchAction::Kick;
				s_KickTarget = key - SDL_SCANCODE_F1;
			} else if (key == SDL_SCANCODE_F8) {
				s_ConfirmAction = MatchAction::Leave;
			}
		}
	}

	/// Handles this machine's player pressing what pauses the game: Escape, or Start on a gamepad.
	void HandlePauseKey() {
		if (s_ConfirmAction) {
			s_ConfirmAction.reset();
		} else if (!s_WaitText.empty()) {
			s_ConfirmAction = MatchAction::Leave;
		} else if (!s_Paused) {
			// Pausing and resuming go to both machines as input does, so that both do it at the same simulation update.
			// The local buy menu takes it first, as in single player.
			GameActivity* gameActivity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
			if (!gameActivity || !gameActivity->UseLocalBuyMenuPauseKey()) {
				s_PendingLines.emplace_back("Z 1");
			}
		} else if (s_ResumeAtUpdate == 0 && AllowsAction(NetLockstep::GetLocalPlayer(), MatchAction::Resume)) {
			s_PendingLines.emplace_back("Z 0");
		}
	}

	int ChatPageSize() {
		return std::clamp(s_ChatRowLimit - (s_ChatOpen ? 1 : 0), 1, g_SettingsMan.GetChatHeight());
	}

	void ScrollChat(int amount) {
		const int oldest = std::max(0, static_cast<int>(s_ChatLines.size()) - ChatPageSize());
		s_ChatScroll = std::clamp(s_ChatScroll + amount, 0, oldest);
	}

	void AppendChat(int player, const std::string& text) {
		s_ChatLines.push_back({player, text, Clock::now()});
		if (s_ChatLines.size() > NetLockstep::c_ChatHistory) {
			s_ChatLines.pop_front();
		}
		if (s_ChatScroll) {
			ScrollChat(1); // Keep the visible messages in place as new ones arrive.
		}
	}

	/// Closes this machine's chat box and drops what was typed in it.
	void CloseChatBox() {
		if (s_ChatOpen) {
			SDL_StopTextInput(g_WindowMan.GetWindow());
			s_ChatLingerUntil = Clock::now() + std::chrono::seconds(4);
		}
		s_ChatOpen = false;
		s_ChatScroll = 0;
		s_ChatWheelRemainder = 0;
		s_ChatText.clear();
	}

	/// Closes this machine's chat box and forgets the match's chat.
	void ResetChat() {
		CloseChatBox();
		s_HeldKeys.clear();
		s_ChatLines.clear();
		s_ChatRowLimit = SettingsMan::c_MaxChatHeight + 1;
		s_ChatLingerUntil = {};
	}

	/// Handles an input event of this machine's player for the chat box: opens it, types into it and sends what was typed.
	/// @return Whether the box took the event.
	bool HandleChatEvent(const SDL_Event& inputEvent, Uint32 deviceID) {
		// Leave the draft open while the wait screen owns its shortcuts and confirmation.
		if (!s_WaitText.empty()) {
			const auto key = inputEvent.type == SDL_EVENT_KEY_DOWN ? inputEvent.key.scancode : SDL_SCANCODE_UNKNOWN;
			if (s_ConfirmAction || key == SDL_SCANCODE_ESCAPE || (key >= SDL_SCANCODE_F2 && key <= SDL_SCANCODE_F4)) {
				return false;
			}
		}
		Activity* activity = g_ActivityMan.GetActivity();
		if (s_ChatOpen && (s_ConfirmAction || (activity && activity->IsOver()))) {
			// The end screen's Enter, and the Enter of "Leave this match?", must not go to the box.
			CloseChatBox();
		}
		if (!s_ChatOpen) {
			if (inputEvent.type != SDL_EVENT_KEY_DOWN || inputEvent.key.scancode != SDL_SCANCODE_RETURN || s_ConfirmAction || (activity && activity->IsOver())) {
				return false;
			}
			if (!inputEvent.key.repeat) {
				// What is held goes up for the simulation now, since the key-ups would be swallowed by the box.
				for (SDL_Scancode scancode: s_HeldKeys) {
					SDL_Event keyUp{};
					keyUp.type = SDL_EVENT_KEY_UP;
					keyUp.key.scancode = scancode;
					keyUp.key.key = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
					keyUp.key.which = deviceID;
					g_UInputMan.ApplyLiveInput(keyUp);
					s_PendingLines.emplace_back(InputRecorder::EventToLine(keyUp));
				}
				s_Log << std::format("Lockstep chat: opened, released {} keys.", s_HeldKeys.size()) << std::endl;
				s_HeldKeys.clear();
				s_ChatOpen = true;
				SDL_StartTextInput(g_WindowMan.GetWindow());
			}
			return true;
		}
		if (inputEvent.type == SDL_EVENT_MOUSE_WHEEL) {
			const auto& wheel = inputEvent.wheel;
			const float amount = wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -wheel.y : wheel.y;
			ScrollChat(NetLockstep::ChatWheelSteps(amount, s_ChatWheelRemainder));
			return true;
		}
		if (inputEvent.type == SDL_EVENT_TEXT_INPUT) {
			s_ChatText = NetLockstep::CleanChatText(s_ChatText + inputEvent.text.text);
		} else if (inputEvent.type == SDL_EVENT_KEY_DOWN) {
			SDL_Scancode scancode = inputEvent.key.scancode;
			if (scancode == SDL_SCANCODE_PAGEUP || scancode == SDL_SCANCODE_PAGEDOWN) {
				s_ChatWheelRemainder = 0;
				ScrollChat(scancode == SDL_SCANCODE_PAGEUP ? ChatPageSize() : -ChatPageSize());
			} else if (scancode == SDL_SCANCODE_END) {
				s_ChatWheelRemainder = 0;
				s_ChatScroll = 0;
			} else if (scancode == SDL_SCANCODE_BACKSPACE && !s_ChatText.empty()) {
				// Whole letters go, not bytes of one.
				while (s_ChatText.size() > 1 && (static_cast<unsigned char>(s_ChatText.back()) & 0xC0) == 0x80) {
					s_ChatText.pop_back();
				}
				s_ChatText.pop_back();
			} else if (!inputEvent.key.repeat && (scancode == SDL_SCANCODE_RETURN || scancode == SDL_SCANCODE_ESCAPE)) {
				if (scancode == SDL_SCANCODE_RETURN && !s_ChatText.empty()) {
					s_PendingLines.emplace_back("Say\t" + s_ChatText);
				}
				CloseChatBox();
			}
		}
		// Every key event is the box's while it is open, and so are the text events.
		return inputEvent.type == SDL_EVENT_KEY_DOWN || inputEvent.type == SDL_EVENT_KEY_UP || inputEvent.type == SDL_EVENT_TEXT_INPUT;
	}

	bool SendLinkDatagram(int socket, const sockaddr_in& endpoint, std::string_view wire, int lossPercent) {
		std::lock_guard<std::mutex> lock(s_SendMutex);
		s_LargestDatagramSent = std::max(s_LargestDatagramSent, wire.size());
		++s_SentMessageCount;
		if (lossPercent > 0 && static_cast<int>(s_SendRandom() % 100) < lossPercent) {
			++s_LostMessageCount;
			return true; // Lost in transit, not backpressure on this socket.
		}
#ifdef _WIN32
		constexpr int flags = 0;
#else
		constexpr int flags = MSG_DONTWAIT;
#endif
		const int size = static_cast<int>(wire.size());
		return sendto(socket, wire.data(), size, flags, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == size;
	}

	/// Sends what has been held back for long enough, or all of it.
	void SendHeldBackMessages(int lossPercent, bool everything = false) {
		std::lock_guard<std::mutex> lock(s_HeldBackMutex);
		while (!s_HeldBackMessages.empty() && (everything || s_HeldBackMessages.front().when <= Clock::now())) {
			const auto& message = s_HeldBackMessages.front();
			if (message.socket >= 0) {
				SendLinkDatagram(message.socket, message.endpoint, message.text, lossPercent);
			} else {
				SendNow(message.text, lossPercent);
			}
			s_HeldBackMessages.pop_front();
		}
	}
} // namespace

bool NetLockstep::CheckEvidenceOptOut() {
	// No network. A previously available lookup must not override opt-out.
	const bool previous = s_StatsDisabled;
	s_Report.Lookup = std::make_shared<StatsLookup>();
	s_StatsDisabled = false;
	OpenEvidenceCapture(true);
	bool passed = s_Evidence.IsOpen && s_Evidence.Count == 1;
	for (int i = 2; i <= 9; ++i) {
		s_Evidence.IsOpen = false;
		OpenEvidenceCapture();
		passed &= s_Evidence.IsOpen == (i <= 8);
	}
	SetStatsDisabled();
	for (bool launch: {false, true}) {
		s_Evidence = {};
		OpenEvidenceCapture(launch);
		passed = passed && !s_Evidence.IsOpen && !s_Evidence.Count && s_Evidence.Text.empty();
	}
	s_Evidence = {};
	s_Report.Lookup.reset();
	s_StatsDisabled = previous;
	if (!passed) {
		std::cerr << "Evidence opt-out failed." << std::endl;
	}
	return passed;
}

void NetLockstep::SetTestRoster(const Teams& teams, int slot) {
	s_Participants = 0;
	for (int player = 0; player < c_PlayerCount; ++player) {
		if (teams[player] >= 0 && teams[player] < 4) {
			s_Participants |= 1 << player;
		} else if (teams[player] != -1) {
			FailSetup("Invalid team.");
		}
	}
	if (s_Participants <= 1 || !(s_Participants & 1) || slot < 0 || slot >= c_PlayerCount || !(s_Participants & (1 << slot))) {
		FailSetup("Invalid test roster or slot.");
	}
	s_TestRoster = true;
	s_TestTeams = teams;
	s_LocalPlayer = slot;
}

bool NetLockstep::IsParticipating(int slot) {
	return s_Active && slot >= 0 && slot < c_PlayerCount && (s_Participants & (1 << slot));
}

const std::string* NetLockstep::GetRemotePlayerName(int slot) {
	if (!IsParticipating(slot) || slot == s_LocalPlayer || s_PlayerNames[slot].empty()) {
		return nullptr;
	}
	return &s_PlayerNames[slot];
}

bool NetLockstep::CheckRemotePlayerNames() {
	const auto active = std::exchange(s_Active, true);
	const auto local = std::exchange(s_LocalPlayer, 1);
	const auto participants = std::exchange(s_Participants, 0b0111);
	auto names = std::exchange(s_PlayerNames, {"Hen", "Hen", "", "Elf"});

	const auto* remote = GetRemotePlayerName(0);
	bool passed = remote && *remote == "Hen" && !GetRemotePlayerName(1) && !GetRemotePlayerName(2) &&
	              !GetRemotePlayerName(3) && !GetRemotePlayerName(-1) && !GetRemotePlayerName(4);
	s_Active = false;
	passed = passed && !GetRemotePlayerName(0);

	s_PlayerNames = std::move(names);
	s_Participants = participants;
	s_LocalPlayer = local;
	s_Active = active;
	if (!passed) {
		std::cerr << "Remote player name check failed." << std::endl;
	}
	return passed;
}

void NetLockstep::SetUpTestPlayers(GameActivity& activity) {
	const int cpu = activity.GetCPUTeam();
	const bool twoCPUs = s_TestRoster && std::getenv("CCCP_NET_TEST_TWO_CPUS");
	if (s_TestRoster) {
		const Mask cpus = twoCPUs ? 12 : cpu >= 0 && cpu < 4 ? 1 << cpu : 0;
		if (auto error = NetRules::Error(activity, s_Participants, s_TestTeams, cpus); !error.empty()) {
			FailSetup(error);
		}
	}
	activity.ClearPlayers(false);
	for (int player = 0; player < c_PlayerCount; ++player) {
		if (IsParticipating(player)) {
			activity.AddPlayer(player, true, s_TestTeams[player], 0);
		}
	}
	if (twoCPUs) {
		activity.SetCPUTeam(2);
		activity.SetTeamAISkill(2, 35);
		activity.SetCPUTeam(3);
		activity.SetTeamAISkill(3, 99);
	} else if (s_TestRoster && cpu != Activity::NoTeam) {
		activity.SetCPUTeam(cpu);
	}
}

void NetLockstep::Connect() {
	if (s_TestRoster && ((s_LocalPlayer == 0) != !s_HostPort.empty() || (s_LocalPlayer != 0) != !s_JoinAddress.empty())) {
		FailSetup("P1 must host and every other slot must join.");
	}
	if (s_HostPort.empty() && s_JoinAddress.empty()) {
		return;
	}
	OpenLog(s_TestRoster ? s_LocalPlayer : s_HostPort.empty() ? 1 : 0);
	s_Socket = NetSocket::OpenUDP();
	char buffer[2048];

	if (!s_HostPort.empty()) {
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_ANY);
		address.sin_port = htons(static_cast<uint16_t>(std::atoi(s_HostPort.c_str())));
		if (s_Socket < 0 || bind(s_Socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
			FailSetup("Failed to listen on port " + s_HostPort + "!");
		}
		s_LocalPlayer = 0;
		s_Log << "Lockstep: waiting for guests to connect to port " << s_HostPort << "..." << std::endl;
	}
	if (s_TestRoster) {
		if (s_Socket < 0) {
			FailSetup("Could not open a UDP socket.");
		}
		NetSocket::Set(s_Socket, SO_SNDBUF, c_SocketBufferBytes);
		NetSocket::Set(s_Socket, SO_RCVBUF, s_ReceiveBufferBytes > 0 ? s_ReceiveBufferBytes : c_SocketBufferBytes);
		auto links = NetMatch::ConnectTest(std::exchange(s_Socket, -1), s_JoinAddress, s_LocalPlayer, s_TestTeams, s_MatchID);
		if (!links) {
			FailSetup("Could not confirm the requested slots and teams.");
		}
		links->SetSender(QueueDatagram);
		s_Match.emplace(std::move(*links), s_Participants, s_LocalPlayer, s_MatchID);
	} else if (!s_HostPort.empty()) {
		// Whoever says hello first is the other player, and nothing from anywhere else gets through after that.
		sockaddr_storage joinerAddress{};
		socklen_t joinerAddressSize = sizeof(joinerAddress);
		for (bool greeted = false; !greeted;) {
			joinerAddressSize = sizeof(joinerAddress);
			NetSocket::WaitToReceive(s_Socket, -1);
			int received = NetSocket::ReceiveNow(s_Socket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&joinerAddress), &joinerAddressSize);
			greeted = received > 0 && std::string_view(buffer, static_cast<size_t>(received)) == "hello";
		}
		if (connect(s_Socket, reinterpret_cast<sockaddr*>(&joinerAddress), joinerAddressSize) != 0) {
			FailSetup("Failed to connect back to the other player!");
		}
		// Not from the simulation's random numbers, which both machines have to keep the same.
		std::random_device device;
		s_MatchID = std::uniform_int_distribution<uint64_t>()(device);
		SendNow(std::format("welcome {:016x}", s_MatchID));
	} else {
		size_t portStart = s_JoinAddress.rfind(':');
		if (portStart == std::string::npos) {
			FailSetup("The address to join has to be given as address:port!");
		}
		addrinfo hints{};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_DGRAM;
		addrinfo* hostInfo = nullptr;
		if (s_Socket < 0 || getaddrinfo(s_JoinAddress.substr(0, portStart).c_str(), s_JoinAddress.substr(portStart + 1).c_str(), &hints, &hostInfo) != 0 || !hostInfo || connect(s_Socket, hostInfo->ai_addr, hostInfo->ai_addrlen) != 0) {
			FailSetup("Failed to look up the address " + s_JoinAddress + "!");
		}
		freeaddrinfo(hostInfo);
		s_LocalPlayer = 1;

		// The host may not be listening quite yet when both are started at the same time, and the hello or its answer can get lost, so keep saying it for a while.
		auto connectStart = Clock::now();
		for (bool welcomed = false; !welcomed;) {
			if (Clock::now() - connectStart > std::chrono::seconds(30)) {
				FailSetup("Failed to connect to " + s_JoinAddress + "!");
			}
			SendNow("hello");
			if (NetSocket::WaitToReceive(s_Socket, 200)) {
				int received = NetSocket::ReceiveNow(s_Socket, buffer, sizeof(buffer));
				std::string_view welcome(buffer, static_cast<size_t>(std::max(received, 0)));
				welcomed = welcome.starts_with("welcome");
				// The match's number follows. One from a host that sent none is 0.
				if (welcomed && welcome.size() > 8) {
					std::from_chars(welcome.data() + 8, welcome.data() + welcome.size(), s_MatchID, 16);
				}
			}
		}
	}
	s_LastHeardFrom = Clock::now();

	s_Active = true;
	// A game started from the command line has no first epoch to start keeping the history at.
	DeterminismChecker::KeepHistory(true);
	s_Log << "Lockstep: connected, playing as player " << s_LocalPlayer + 1 << "." << std::endl;
	s_Log << "Lockstep: input is delayed by " << s_InputDelay << " updates" << (s_InputDelayIsFixed ? "" : " to begin with") << ". What this machine sends is held back by " << s_ArtificialLatencyMS << " ms" << (s_ArtificialJitterMS > 0 ? std::format(" and up to {} ms more at random", s_ArtificialJitterMS) : "") << ", and " << s_ArtificialLossPercent << "% of it is thrown away." << (s_ArtificialHitchMS > 0 ? std::format(" It stalls for {} ms once a second.", s_ArtificialHitchMS) : "") << (s_ArtificialSlowMS > 0 ? std::format(" Each update takes {} ms longer.", s_ArtificialSlowMS) : "") << std::endl;
	if (s_SpikeFromUpdate >= 0) {
		s_Log << std::format("Lockstep: from update {}, what this machine sends is held back by {} ms more for {} s.", s_SpikeFromUpdate, s_SpikeExtraMS, s_SpikeSeconds) << std::endl;
	}
}

std::string NetLockstep::GetStatusText() {
	std::string routeText = (s_Relayed ? ", relay" : ", peer-to-peer") + (s_LagReason.empty() ? "" : ", " + s_LagReason);
	if (s_PingSamplesMS.empty()) {
		return std::format("Input delay {:.0f} ms{}", static_cast<double>(s_InputDelay) * g_TimerMan.GetDeltaTimeMS(), routeText);
	}
	// Each machine only reads what has arrived once per update, which adds an update to the measurements on average that isn't the connection's doing.
	double averagePingMS = 0.0;
	for (double pingSampleMS: s_PingSamplesMS) {
		averagePingMS += pingSampleMS / static_cast<double>(s_PingSamplesMS.size());
	}
	return std::format("Ping {:.0f} ms, input delay {:.0f} ms{}", std::max(0.0, averagePingMS - g_TimerMan.GetDeltaTimeMS()), static_cast<double>(s_InputDelay) * g_TimerMan.GetDeltaTimeMS(), routeText);
}

namespace {
	/// Reads one code point from the start of the text, strictly: overlong, truncated and stray bytes are malformed.
	/// @return How many bytes were used, and the code point, which is 0 if they were malformed (one byte is used then).
	size_t DecodeUTF8(std::string_view text, char32_t& codePoint) {
		unsigned char lead = text[0];
		size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
		constexpr char32_t c_ShortestForm[] = {0, 0, 0x80, 0x800, 0x10000};
		codePoint = 0;
		if (length == 0 || length > text.size()) {
			return 1;
		}
		char32_t decoded = length == 1 ? lead : lead & (0xFF >> (length + 1));
		for (size_t i = 1; i < length; ++i) {
			if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
				return 1;
			}
			decoded = (decoded << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
		}
		if (length > 1 && decoded < c_ShortestForm[length]) {
			return 1;
		}
		codePoint = decoded;
		return length;
	}

	const std::pair<char32_t, unsigned char>* FindChatGlyph(char32_t codePoint) {
		const auto* end = std::end(c_ChatGlyphSlots);
		const auto* found = std::lower_bound(std::begin(c_ChatGlyphSlots), end, codePoint, [](const auto& slot, char32_t value) { return slot.first < value; });
		return found != end && found->first == codePoint ? found : nullptr;
	}
} // namespace

int NetLockstep::ChatWheelSteps(float delta, float& remainder) {
	if (!std::isfinite(delta)) {
		return 0;
	}
	constexpr float limit = c_ChatHistory;
	remainder += std::clamp(delta, -limit, limit);
	const int steps = static_cast<int>(remainder);
	remainder -= steps;
	return steps;
}

std::string NetLockstep::CleanChatText(std::string_view text) {
	std::string cleaned;
	size_t kept = 0;
	for (size_t position = 0; position < text.size() && kept < c_ChatMaxLength;) {
		char32_t codePoint;
		size_t length = DecodeUTF8(text.substr(position), codePoint);
		if ((codePoint >= 32 && codePoint <= 126) || FindChatGlyph(codePoint)) {
			cleaned.append(text.substr(position, length));
			++kept;
		}
		position += length;
	}
	return cleaned;
}

std::string NetLockstep::ChatToFontSlots(std::string_view text) {
	std::string drawn;
	for (size_t position = 0; position < text.size();) {
		char32_t codePoint;
		position += DecodeUTF8(text.substr(position), codePoint);
		if (const auto* glyph = FindChatGlyph(codePoint)) {
			drawn += static_cast<char>(glyph->second);
		} else if (codePoint >= 32 && codePoint <= 126) {
			drawn += static_cast<char>(codePoint);
		}
	}
	return drawn;
}

void NetLockstep::SetChatRowLimit(int rows) {
	s_ChatRowLimit = rows;
	ScrollChat(0);
}

std::vector<std::string> NetLockstep::GetChatLines() {
	std::vector<std::string> lines;
	Activity* activity = g_ActivityMan.GetActivity();
	if (activity && activity->IsOver()) {
		return lines;
	}
	const auto now = Clock::now();
	const int end = static_cast<int>(s_ChatLines.size()) - s_ChatScroll;
	const int first = std::max(0, end - ChatPageSize());
	for (int i = first; i < end; ++i) {
		const ChatEntry& entry = s_ChatLines[i];
		if (s_ChatOpen || now < s_ChatLingerUntil || now - entry.Applied < c_ChatShownTime) {
			if (entry.Player == Players::NoPlayer) {
				lines.push_back(ChatToFontSlots(entry.Text));
				continue;
			}
			std::string who = entry.Player == s_LocalPlayer ? "You" : (!s_PlayerNames[entry.Player].empty() ? s_PlayerNames[entry.Player] : std::format("Player {}", entry.Player + 1));
			lines.push_back(who + ": " + ChatToFontSlots(entry.Text));
		}
	}
	if (s_ChatOpen) {
		std::string hint;
		if (s_ChatScroll && s_ChatText.empty()) {
			hint = std::format("[{} newer, End for latest] ", s_ChatScroll);
		} else if (first && s_ChatText.empty()) {
			hint = "[Wheel or PgUp/PgDn] ";
		}
		lines.push_back(hint + "Say: " + ChatToFontSlots(s_ChatText) + "_");
	}
	return lines;
}

bool NetLockstep::CheckWaitInput() {
	s_Active = true;
	s_WaitText = "Reconnecting";
	SDL_Event event{};
	event.type = SDL_EVENT_MOUSE_WHEEL;
	event.wheel.y = 1;
	for (int i = 0; i < 1200; ++i) {
		CaptureLocalInput(event);
	}
	event = {};
	event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
	event.button.button = SDL_BUTTON_LEFT;
	CaptureLocalInput(event);
	event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
	event.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
	CaptureLocalInput(event);
	bool passed = s_PendingLines.empty();
	event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
	CaptureLocalInput(event);
	event.type = SDL_EVENT_MOUSE_BUTTON_UP;
	CaptureLocalInput(event);
	passed = passed && s_PendingLines.size() == 2;
	s_PendingLines.clear();
	s_ChatOpen = true;
	s_ChatText = "draft";
	event = {};
	event.type = SDL_EVENT_KEY_DOWN;
	event.key.scancode = SDL_SCANCODE_ESCAPE;
	CaptureLocalInput(event);
	bool prompt = s_ConfirmAction == MatchAction::Leave;
	CaptureLocalInput(event);
	bool draft = prompt && !s_ConfirmAction && s_ChatOpen && s_ChatText == "draft";
	// Click Leave, then cancel. A second press before redraw must not confirm.
	auto click = [&](int y, int clicks = 1) {
		SDL_Event mouse{};
		mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
		mouse.button.button = SDL_BUTTON_LEFT;
		mouse.button.clicks = clicks;
		mouse.button.x = 50 * g_WindowMan.GetResMultiplier();
		mouse.button.y = y * g_WindowMan.GetResMultiplier();
		CaptureLocalInput(mouse);
		mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
		CaptureLocalInput(mouse);
	};
	PlaceButtons(GetOverlay(), {10, 10, 80, 20}, 100, 100);
	s_WaitText = "Reconnecting 42%";
	click(20);
	passed = passed && s_ConfirmAction == MatchAction::Leave;
	click(20);
	PlaceButtons(GetOverlay(), {10, 10, 80, 40}, 100, 100);
	click(20, 2);
	const bool clickedLeave = s_ConfirmAction == MatchAction::Leave && !s_LeaveIsWanted;
	click(40);
	const bool canceled = !s_ConfirmAction && !s_LeaveIsWanted && s_PendingLines.empty();
	s_Mouse = {};
	s_ConfirmAction.reset();
	s_WaitText.clear();

	// Wheel input is local to the open chat. At capacity, incoming lines must not move the page being read.
	const int savedHeight = g_SettingsMan.GetChatHeight();
	g_SettingsMan.SetChatHeight(2);
	for (size_t i = 0; i < c_ChatHistory; ++i) {
		AppendChat(Players::NoPlayer, std::to_string(i));
	}
	event = {};
	event.type = SDL_EVENT_MOUSE_WHEEL;
	event.wheel.y = 0.25F;
	for (int i = 0; i < 3; ++i) {
		CaptureLocalInput(event);
	}
	bool chat = s_ChatScroll == 0;
	CaptureLocalInput(event);
	const auto older = GetChatLines();
	AppendChat(Players::NoPlayer, "latest");
	const auto anchored = GetChatLines();
	chat = chat && older.size() == 3 && older[0] == std::to_string(c_ChatHistory - 3) && anchored.size() == 3 && anchored[0] == older[0] &&
	       s_ChatLines.size() == c_ChatHistory && s_ChatText == "draft" && s_PendingLines.empty();
	event.wheel.y = 2;
	CaptureLocalInput(event);
	chat = chat && s_ChatScroll == 4;
	event.wheel.y = 3;
	event.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
	CaptureLocalInput(event);
	chat = chat && s_ChatScroll == 1;
	// At 640x480 a four-player host has room for 11 messages and the draft while paused.
	g_SettingsMan.SetChatHeight(15);
	SetChatRowLimit(12);
	s_ChatText.assign(70, '@');
	ScrollChat(c_ChatHistory);
	const auto firstPage = GetChatLines();
	chat = chat && firstPage.size() == 12 && firstPage.front() == "1" && firstPage.back() == "Say: " + s_ChatText + "_";
	event = {};
	event.type = SDL_EVENT_KEY_DOWN;
	event.key.scancode = SDL_SCANCODE_PAGEDOWN;
	CaptureLocalInput(event);
	const auto nextPage = GetChatLines();
	chat = chat && nextPage.size() == 12 && nextPage.front() == "12";
	SetChatRowLimit(16);
	chat = chat && GetChatLines().size() == 16 && g_SettingsMan.GetChatHeight() == 15;
	g_SettingsMan.SetChatHeight(2);
	for (auto& entry: s_ChatLines) {
		entry.Applied -= c_ChatShownTime;
	}
	CloseChatBox();
	chat = chat && GetChatLines() == std::vector<std::string>{std::to_string(c_ChatHistory - 1), "latest"};
	s_ChatLingerUntil = {};
	chat = chat && GetChatLines().empty();
	ResetChat();
	g_SettingsMan.SetChatHeight(savedHeight);
	s_Active = false;
	if (!passed || !draft || !clickedLeave || !canceled || !chat) {
		std::cerr << "Wait input failed: gameplay blocked=" << passed << " draft preserved=" << draft << " clicked leave=" << clickedLeave << " canceled=" << canceled << " chat=" << chat << std::endl;
		return false;
	}
	return true;
}

bool NetLockstep::CaptureLocalInput(const SDL_Event& inputEvent) {
	if (!s_Active || s_ApplyingInput) {
		return false;
	}

	// Each player's input goes to a made up device of their own, so that both machines can tell the players apart the same way.
	if (HandleChatEvent(inputEvent, GetPlayerDeviceID(s_LocalPlayer))) {
		return true;
	}
	SDL_Event playerEvent = inputEvent;
	Uint32 deviceID = GetPlayerDeviceID(s_LocalPlayer);
	const bool blocked = s_Paused || !s_WaitText.empty();
	switch (inputEvent.type) {
		case SDL_EVENT_KEY_UP:
		case SDL_EVENT_KEY_DOWN:
			if (inputEvent.key.scancode == SDL_SCANCODE_ESCAPE) {
				if (inputEvent.type == SDL_EVENT_KEY_DOWN && !inputEvent.key.repeat) {
					HandlePauseKey();
				}
				return true;
			}
			// Still deliver key-up events so no controls stick across the pause.
			if (blocked && inputEvent.type == SDL_EVENT_KEY_DOWN) {
				if (!inputEvent.key.repeat && (s_ResumeAtUpdate == 0 || !s_WaitText.empty())) {
					HandleSessionKey(inputEvent.key.scancode);
				}
				return true;
			}
			if (inputEvent.type == SDL_EVENT_KEY_DOWN) {
				s_HeldKeys.insert(inputEvent.key.scancode);
			} else {
				s_HeldKeys.erase(inputEvent.key.scancode);
			}
			playerEvent.key.which = deviceID;
			break;
		case SDL_EVENT_MOUSE_MOTION:
			if (blocked) {
				if (s_Mouse.width) {
					auto& pos = s_Mouse.cursor;
					const auto& motion = inputEvent.motion;
					if (SDL_GetWindowRelativeMouseMode(g_WindowMan.GetWindow())) {
						pos.x = std::clamp(pos.x + motion.xrel, 0.0F, float(s_Mouse.width - 1));
						pos.y = std::clamp(pos.y + motion.yrel, 0.0F, float(s_Mouse.height - 1));
					} else {
						pos = {motion.x / g_UInputMan.GetMouseResMultiplier(), motion.y / g_UInputMan.GetMouseResMultiplier()};
					}
				}
				return true;
			}
			playerEvent.motion.which = deviceID;
			break;
		case SDL_EVENT_MOUSE_BUTTON_UP:
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			if (inputEvent.type == SDL_EVENT_MOUSE_BUTTON_UP && inputEvent.button.button == SDL_BUTTON_LEFT && std::exchange(s_Mouse.clicked, false)) {
				return true;
			}
			if (blocked && inputEvent.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
				const auto& bounds = s_Mouse.bounds;
				if (inputEvent.button.button == SDL_BUTTON_LEFT && bounds.h > 0) {
					// Pair the release with this local press, even if the menu changes before it arrives.
					s_Mouse.clicked = true;
					if (!SDL_GetWindowRelativeMouseMode(g_WindowMan.GetWindow())) {
						s_Mouse.cursor = {inputEvent.button.x / g_WindowMan.GetResMultiplier(), inputEvent.button.y / g_WindowMan.GetResMultiplier()};
					}
					const SDL_Point pos{int(s_Mouse.cursor.x), int(s_Mouse.cursor.y)};
					const auto& shown = s_Mouse.displayed;
					const auto current = GetOverlay();
					if (SDL_PointInRect(&pos, &bounds) && !shown.buttons.empty() && current.buttons == shown.buttons && (!s_ConfirmAction || current.title == shown.title)) {
						const auto row = (pos.y - bounds.y) * shown.buttons.size() / bounds.h;
						const auto key = shown.buttons[row].first;
						// A redraw between clicks can put Confirm under the original button.
						if (key == SDL_SCANCODE_RETURN && inputEvent.button.clicks > 1) {
							return true;
						}
						if (key == SDL_SCANCODE_ESCAPE) {
							HandlePauseKey();
						} else {
							HandleSessionKey(key);
						}
					}
				}
				return true;
			}
			playerEvent.button.which = deviceID;
			break;
		case SDL_EVENT_MOUSE_WHEEL:
			if (blocked) {
				return true;
			}
			playerEvent.wheel.which = deviceID;
			break;
		// shortcut: every gamepad of this machine counts as its player's, and joysticks that SDL doesn't know as gamepads are left out.
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			playerEvent.gaxis.which = deviceID;
			break;
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			if (inputEvent.gbutton.button == SDL_GAMEPAD_BUTTON_START && (s_Paused || !g_ActivityMan.GetActivity() || !g_ActivityMan.GetActivity()->IsOver())) {
				if (inputEvent.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
					HandlePauseKey();
				}
				return true;
			}
			if (blocked && inputEvent.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
				return true;
			}
			playerEvent.gbutton.which = deviceID;
			break;
		default:
			// Anything else would only reach this machine's simulation, so it is dropped.
			return true;
	}
	// This machine's buy menu goes by the input as it comes in, ahead of the simulation.
	g_UInputMan.ApplyLiveInput(playerEvent);
	s_PendingLines.emplace_back(InputRecorder::EventToLine(playerEvent));
	return true;
}

bool NetLockstep::IsPlaying() {
	return s_Active && s_WaitCountingStart.has_value();
}

double NetLockstep::GetLastUpdateWaitSeconds() {
	return s_LastUpdateWaitS;
}

double NetLockstep::TakeWaitedSeconds() {
	if (IsPlaying()) {
		// This machine's own time over the frame, since the waits for the other one's input are reported apart.
		double frameMS = std::max(0.0, std::chrono::duration<double, std::milli>(Clock::now() - s_WaitedLastTaken).count() - s_WaitedSinceTakenS * 1000.0);
		CountMS(s_Report.FramesByMS, frameMS);
		s_Report.WorstFrameMS = std::max(s_Report.WorstFrameMS, frameMS);
	}
	s_WaitedLastTaken = Clock::now();
	s_NewFrame = true;
	return std::exchange(s_WaitedSinceTakenS, 0.0);
}

namespace {
	// Test-only editor input. Use real resident brains and the normal editor
	// validation, leaving the departing Brain vs Brain player unready.
	void PrepareTestEditors(GameActivity& game) {
		if (game.GetActivityState() != Activity::ActivityState::Editing) {
			return;
		}
		auto* scene = g_SceneMan.GetScene();
		const auto* preset = g_PresetMan.GetEntityPreset("Actor", "Brain Case");
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			if (!game.PlayerActive(slot) || !game.PlayerHuman(slot)) {
				continue;
			}
			if (preset && !scene->GetResidentBrain(slot)) {
				auto* brain = static_cast<Actor*>(preset->Clone());
				brain->SetTeam(game.GetTeamOfPlayer(slot));
				const float x = g_SceneMan.GetSceneWidth() * (slot + 0.5F) / c_PlayerCount;
				brain->SetPos(g_SceneMan.MovePointToGround(Vector(x, 0), 16, 2));
				scene->SetResidentBrain(slot, brain);
			}
			if (game.GetPresetName() == "Skirmish Defense" && (s_Group.testDrops & (1 << slot))) {
				// Exercise cancellation with a real order still in transit at departure.
				game.SetDeliveryDelay(60000);
				game.SetOverridePurchaseList("Evac", slot);
				game.CreateDelivery(slot);
			}
			if (game.GetPresetName() != "Brain vs Brain" || !(s_Group.testDrops & (1 << slot))) {
				game.GetEditorGUI(slot)->SetEditorGUIMode(SceneEditorGUI::DONEEDITING);
			}
		}
	}

	void LogTestTraffic(std::string_view phase) {
		const auto& links = s_Match->Links();
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			if (slot == NetLockstep::GetLocalPlayer()) {
				continue;
			}
			s_LogFile << std::format("Mesh inputs to P{}: direct {}, host {}, relay {}.\n", slot + 1,
			                         links.SentVia(slot, Route::Direct).inputs, links.SentVia(slot, Route::Host).inputs,
			                         links.SentVia(slot, Route::Relay).inputs);
		}
		s_LogFile << std::format("Lockstep traffic: {} upload {} bytes, max {}, changes {}, duplicates {}.", phase,
		                         s_Match->BytesSent(), links.MaxWireBytes(), s_Group.changes, s_Group.duplicates) << std::endl;
	}

	void TestDrop(Tick update) {
		LogTestTraffic("partial");
		s_LogFile << "Lockstep progress: " << update << std::endl;
		std::this_thread::sleep_for(std::chrono::seconds(2));
	}

	void LogTestCPUs() {
		const auto& game = *static_cast<const GameActivity*>(g_ActivityMan.GetActivity());
		int mask = 0;
		for (int team = 0; team < Activity::MaxTeamCount; ++team) {
			if (game.TeamActive(team) && game.TeamIsCPU(team)) {
				mask |= 1 << team;
			}
		}
		s_LogFile << std::format("Lockstep CPUs: {} {} {} {}", mask, game.GetCPUTeam(), game.GetTeamAISkill(2), game.GetTeamAISkill(3)) << std::endl;
	}

	void LogTestRoster(GameActivity& game, std::string_view phase) {
		if (!s_Group.testDrops) {
			return;
		}
		s_LogFile << std::format("Lockstep roster: {} {} {} {} {}", s_SimUpdate, phase, int(game.GetActivityState() == Activity::ActivityState::Editing), game.GetHumanCount(), game.GetTeamCount());
		std::array<int, 4> brains{};
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			auto* resident = g_SceneMan.GetScene()->GetResidentBrain(slot);
			if (resident && resident->GetTeam() >= 0 && resident->GetTeam() < Activity::MaxTeamCount) {
				++brains[resident->GetTeam()];
			}
			const int owner = g_FrameMan.GetScreenOwner(slot);
			const auto* scheme = g_UInputMan.GetControlScheme(slot);
			const auto expected = NetLockstep::GetPlayerDeviceID(slot);
			const bool ownDevices = game.PlayerActive(slot) && scheme->GetDevice() == InputDevice::DEVICE_MOUSE_KEYB &&
			                        scheme->GetDeviceID().mouseKeyboard.keyboard == expected && scheme->GetDeviceID().mouseKeyboard.mouse == expected;
			s_LogFile << std::format(" P{}={},{},{},{},{},{},{},{},{}", slot + 1, int(game.PlayerActive(slot)), int(game.PlayerHuman(slot)), game.GetTeamOfPlayer(slot) + 1,
			                         owner + 1, int(g_UInputMan.KeyHeld(SDL_SCANCODE_D, slot)), int(game.WaitingForEditor(slot)),
			                         int(game.GetPlayerBrain(slot) != nullptr), int(game.GetControlledActor(slot) != nullptr),
			                         int(ownDevices));
		}
		for (int team = 0; team < Activity::MaxTeamCount; ++team) {
			int freeBrains = 0;
			for (Actor* actor: *g_MovableMan.GetTeamRoster(team)) {
				if (actor->HasObjectInGroup("Brains")) {
					// When victory ends the activity on the removal tick, actors
					// killed by KillAllTeamActors may still be on the roster.
					if (phase == "final" && game.IsOver()) {
						const auto* human = dynamic_cast<const AHuman*>(actor);
						if (actor->IsSetToDelete() || actor->IsDead() || actor->GetHealth() <= 0 ||
						    (human && (!human->GetHead() || human->GetHead()->IsSetToDelete()))) {
							continue;
						}
					}
					++brains[team];
					const Controller* controller = actor->GetController();
					freeBrains += !game.IsAssignedBrain(actor) && controller->GetInputMode() == Controller::CIM_AI && !controller->IsDisabled();
				}
			}
			s_LogFile << std::format(" T{}={},{},{},{},{},{}", team + 1, int(game.TeamActive(team)), int(game.TeamIsCPU(team)), brains[team],
			                         game.GetDeliveryCount(team), std::lround(game.GetTeamFunds(team) * 100), freeBrains);
		}
		s_LogFile << std::endl;
	}
} // namespace

void NetLockstep::DropGuest(int slot, std::string_view reason) {
	if (s_Match && s_LocalPlayer == 0) {
		s_Match->DropGuest(slot, reason);
	}
}

bool NetLockstep::AlignLaunchTerrain() {
	using namespace TerrainSync;
	const bool host = s_LocalPlayer == 0;
	auto layers = TerrainLayers();
	if (const char* test = std::getenv("CCCP_NET_TEST_TERRAIN"); test && !s_StartedFromMenus) {
		constexpr std::array names{"launch:material", "launch:foreground", "launch:background"};
		for (size_t i = 0; i < names.size(); ++i) {
			if (auto* bitmap = layers[i]; bitmap && std::string_view(test) == names[i]) {
				bitmap->line[bitmap->h - 1][bitmap->w - 1] ^= 1;
			}
		}
	}
	const auto state = [] {
		StateHasher digest;
		digest.Add(s_LaunchAgreement);
		digest.Add(GetStateHash());
		return digest.GetHash();
	};
	const auto initialState = state();
	const auto initial = LaunchDigest(layers, initialState);
	Descriptor beforeRepair{};
	for (size_t i = 0; i < layers.size(); ++i) {
		if (auto* bitmap = layers[i]) {
			auto& layer = beforeRepair[i];
			layer = {true, bitmap->w, bitmap->h, 0};
			std::memcpy(&layer.hash, initial.data() + initial.size() - (layers.size() - i) * sizeof(layer.hash), sizeof(layer.hash));
		}
	}
	s_LaunchEvidence.Sample = DescribeTerrain(beforeRepair, 0, -1);
	auto start = Clock::now();
	auto progress = start;
	Clock::time_point draw{};
	NetRecovery transfer(s_Epoch);
	transfer.Begin(0, s_Participants, 0);
	auto fail = [](std::string reason) {
		s_Desynced = true;
		EndGame(reason, "desync");
		return false;
	};
	auto pump = [&] {
		if (s_Match) {
			if (host && s_StartedFromMenus) {
				NetLobby::MaintainCode(s_Match->Links().Socket());
			}
			s_Match->Pump();
			if (!s_Match->Error().empty()) {
				const auto reason = s_Match->Error();
				s_PeerIsGone = s_Match->Disconnected();
				s_Desynced = !s_PeerIsGone || !s_StartedFromMenus;
				EndGame(reason, s_PeerIsGone ? "left" : "desync");
				return false;
			}
			const auto before = transfer.Bytes();
			if (transfer.Pump(s_Match->Links(), host, s_ArtificialBandwidthKBps)) {
				return fail("Invalid terrain launch message.");
			}
			if (before != transfer.Bytes()) {
				s_Match->NoteProgress();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} else {
			NetSocket::WaitToReceive(s_Socket, 1);
			Receive();
		}
		if (Clock::now() - start > std::chrono::seconds(c_WaitTimeoutS) || transfer.Stalled() >= 0) {
			return fail("Timed out verifying launch terrain.");
		}
		return KeepWaiting(start, draw, progress);
	};
	auto log = [&](size_t received, std::string_view verified) {
		std::array<uint64_t, 3> hashes{};
		std::memcpy(hashes.data(), verified.data() + verified.size() - sizeof(hashes), sizeof(hashes));
		s_Log << std::format("Launch terrain P{}: {:016x} {:016x} {:016x} received {} verified {}", s_LocalPlayer + 1,
		                     hashes[0], hashes[1], hashes[2], received, GetClockUS()) << std::endl;
	};
	if (host) {
		auto exchange = [&](int slot, std::string request, std::string& answer) {
			const auto scope = LaunchScope(s_MatchID, s_Epoch, slot);
			request = scope + request;
			if (s_Match) {
				NetRecovery::Replies replies;
				if (!transfer.Request(1 << slot, std::make_shared<const std::string>(std::move(request)))) {
					return fail("Could not send launch terrain.");
				}
				if (!transfer.Collect(1 << slot, replies, pump)) {
					return false;
				}
				answer = std::move(replies[slot]);
			} else {
				s_PairLaunchReply.clear();
				if (!SendBlob(request)) {
					return fail("Lost the connection while sending launch terrain.");
				}
				while (s_PairLaunchReply.empty()) {
					if (!pump()) {
						return false;
					}
				}
				answer = std::exchange(s_PairLaunchReply, {});
			}
			if (!answer.starts_with(scope)) {
				return fail("Invalid launch terrain reply.");
			}
			answer.erase(0, scope.size());
			return true;
		};
		// Check every layout before allowing any peer to change pixels.
		Mask different = 0;
		std::string answer;
		for (int slot = 1; slot < 4; ++slot) {
			if (!(s_Participants & (1 << slot))) {
				continue;
			}
			if (!exchange(slot, "D" + initial, answer)) {
				return false;
			}
			if (!answer.starts_with("D") || !Compatible(initial, std::string_view(answer).substr(1))) {
				return fail("Different terrain layout, game settings, content or initial state.");
			}
			if (answer != "D" + initial) {
				different |= 1 << slot;
			}
		}
		if (different) {
			s_LaunchEvidence.Changed = true;
			const auto tiles = Tiles(layers);
			for (int slot = 1; slot < 4; ++slot) {
				if (!(different & (1 << slot))) {
					continue;
				}
				for (size_t i = 0; i < tiles.size(); i += c_LaunchBatch) {
					if (!exchange(slot, LaunchHashes(tiles, i), answer)) {
						return false;
					}
					if (!answer.starts_with("H") || answer.size() != 1 + std::min(c_LaunchBatch, tiles.size() - i) ||
					    answer.find_first_not_of("01", 1) != answer.npos) {
						return fail("Invalid launch tile request.");
					}
					std::vector<uint32_t> wanted;
					for (size_t j = 1; j < answer.size(); ++j) {
						if (answer[j] == '1') {
							wanted.push_back(static_cast<uint32_t>(i + j - 1));
						}
					}
					if (!wanted.empty()) {
						if (!exchange(slot, "P" + Encode(layers, wanted), answer)) {
							return false;
						}
						s_LaunchEvidence.Tiles += wanted.size();
						if (answer != "P") {
							return fail("Launch terrain transfer failed.");
						}
					}
				}
			}
		}
		// All peers rebuild material-dependent costs on the same boundary,
		// including those whose terrain required no pixel transfer.
		if (different) {
			g_SceneMan.GetScene()->RefreshSyncedTerrain();
		}
		if (LaunchDigest(layers, state()) != initial) {
			return fail("Host terrain or state changed during launch.");
		}
		for (int slot = 1; slot < 4; ++slot) {
			if (s_Participants & (1 << slot)) {
				if (!exchange(slot, (different ? "F" : "V") + initial, answer)) {
					return false;
				}
				if (answer != "V" + initial) {
					return fail("Launch terrain verification failed.");
				}
			}
		}
		log(0, initial);
		if (!s_Match && !SendBlob(LaunchScope(s_MatchID, s_Epoch, 1) + "R")) {
			return fail("Lost the connection while releasing launch.");
		}
	} else {
		const auto scope = LaunchScope(s_MatchID, s_Epoch, s_LocalPlayer);
		LaunchGuest guest(layers, scope, initial);
		std::string repeat;
		Clock::time_point sent{};
		while (true) {
			if (!pump()) {
				return false;
			}
			auto request = s_Match ? transfer.Take(0) : std::exchange(s_ReceivedBlob, {});
			if (request.empty()) {
				if (!repeat.empty() && Clock::now() - sent >= std::chrono::milliseconds(50)) {
					SendToPeer(repeat);
					sent = Clock::now();
				}
				continue;
			}
			if (!s_Match && guest.Verified() && request == scope + "R") {
				break;
			}
			const bool refresh = request.starts_with(scope + "F");
			const bool verify = refresh || request.starts_with(scope + "V");
			if (refresh) {
				s_LaunchEvidence.Changed = true;
				g_SceneMan.GetScene()->RefreshSyncedTerrain();
			}
			auto answer = guest.Answer(request, verify ? state() : initialState);
			s_LaunchEvidence.Tiles = guest.Received();
			if (answer.empty()) {
				return fail("Different terrain layout, game settings, content or initial state, or launch verification failed.");
			}
			if (guest.Verified()) {
				log(guest.Received(), answer);
			}
			if (s_Match) {
				if (!transfer.Reply(std::move(answer))) {
					return fail("Could not answer launch terrain request.");
				}
				if (guest.Verified()) {
					s_Match->ConfirmTerrain();
					while (!s_Match->ReleasedForPlay()) {
						if (!pump()) {
							return false;
						}
					}
					break;
				}
			} else {
				repeat = std::format("A {} ", s_LastBlobID) + answer;
				SendToPeer(repeat);
				sent = Clock::now();
			}
		}
	}
	return true;
}

bool NetLockstep::AwaitLaunch() {
	auto start = Clock::now();
	auto progress = start;
	Clock::time_point draw{};
	// Include the completed mod hashes, never the temporary loading marker.
	std::string agreement = NetLobby::GetAgreementText();
	while (agreement.find("checking mod files\tyes\n") != std::string::npos) {
		if (s_Match) {
			s_Match->Pump();
			if (s_StartedFromMenus && !s_LocalPlayer) {
				NetLobby::MaintainCode(s_Match->Links().Socket());
			}
		} else {
			Receive();
		}
		if (!KeepWaiting(start, draw, progress)) {
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		agreement = NetLobby::GetAgreementText();
	}
	StateHasher digest;
	digest.Add(agreement);
	if (s_StartedFromMenus) {
		digest.Add(NetLobby::GetSetup().ToText());
		digest.Add(NetLobby::GetRoster().Snapshot());
	}
	digest.Add(g_ActivityMan.GetActivity()->GetPresetName());
	digest.Add(g_SceneMan.GetScene()->GetPresetName());
	digest.Add(s_LaunchSceneHash);
	digest.Add(GetStateHash());
	s_LaunchAgreement = digest.GetHash();
	if (!s_Match) {
		return MeetAtStart();
	}
	s_Match->Loaded(s_LaunchAgreement);
	s_Match->OnMismatch([](int slot, Tick tick, uint64_t local, uint64_t peer) {
		OpenEvidenceCapture();
		++s_Report.Desyncs;
		s_Log << std::format("Lockstep mismatch: P{} epoch {} update {} local {:016x} peer {:016x}.", slot + 1, s_Epoch, tick, local, peer) << std::endl;
		const auto& parts = s_StateHashParts.at(tick);
		s_Log << std::format("Lockstep: DESYNC! The machines stopped matching by update {}. This one has {:016x} ({}), the other one has {:016x}.", tick, local, DescribeStateHashParts(parts, tick), peer) << std::endl;
		DeterminismChecker::WriteHistory(s_DetailLog, tick - 1, std::format("Lockstep checkpoint at update {}: ", tick - 1));
		s_DetailLog << std::format("Lockstep dump at update {}: {} actors.\n", tick, parts.Actors.size());
		for (const auto& actor: parts.Actors) {
			s_DetailLog << "Lockstep actor: " << MovableMan::FormatDumpLine(actor) << "\n";
		}
	});
	s_Group = {};
	s_Group.logEvents = s_TestRoster && std::getenv("CCCP_NET_TEST_LOG");
	if (s_Group.logEvents) {
		LogTestCPUs();
		if (const auto* drops = std::getenv("CCCP_NET_TEST_EDIT")) {
			s_Group.testDrops = std::atoi(drops) & 14;
		}
		if (const auto* stop = std::getenv("CCCP_NET_TEST_DROP")) {
			s_Group.stopAfter = std::atoll(stop);
		}
		// Test processes share the machine's steady clock. No timestamps are
		// sent on the wire or compared between different computers.
		s_LogFile << std::format("Lockstep clock: match {:016x} P{}\n", s_MatchID, s_LocalPlayer + 1);
		if (const auto* test = std::getenv("CCCP_NET_TEST_MESH")) {
			s_Group.meshCase = test;
		}
		s_Match->Links().ObserveInput([](int slot, Route path, uint32_t sequence, uint8_t piece, bool retry, bool duplicate) {
			s_Group.duplicates += duplicate;
			if (retry) {
				return;
			}
			// Count changes in the primary input path, excluding standby probes and gap retries.
			const auto previous = std::exchange(s_Group.paths[slot], path);
			if (previous && *previous != path) {
				constexpr std::array names{"direct", "host", "relay"};
				++s_Group.changes;
				s_LogFile << std::format("Lockstep route: P{} {} to {} sequence {} piece {}.\n", slot + 1,
				                         names[static_cast<size_t>(*previous)], names[static_cast<size_t>(path)], sequence, piece);
			}
		}, s_LocalPlayer == 1 && s_Group.meshCase == "switch");
		s_Match->OnDispatch([](Tick tick, int slot) {
			s_LogFile << std::format("Lockstep dispatch: {} {} P{} {}\n", s_Epoch, tick, slot + 1, GetClockUS());
		});
		s_Match->OnReceive([](Tick tick, int slot, int donor) {
			if (donor >= 0) {
				s_LogFile << std::format("Lockstep repair: {} {} P{} via P{}\n", s_Epoch, tick, slot + 1, donor + 1);
			}
			s_LogFile << std::format("Lockstep receive: {} {} P{} {}\n", s_Epoch, tick, slot + 1, GetClockUS());
		});
	}
	s_Match->SetTarget(s_InputDelayIsFixed ? s_InputDelay : InputDelayRule::c_StartupDelay);
	bool aligned = false;
	while (!s_Match->ReleasedForPlay()) {
		if (!aligned && s_Match->LaunchAgreementComplete()) {
			if (!AlignLaunchTerrain()) {
				return false;
			}
			aligned = true;
			start = Clock::now();
			s_Match->ConfirmTerrain();
			continue;
		}
		if (aligned) {
			s_Match->ConfirmTerrain();
		}
		if (s_StartedFromMenus && !s_LocalPlayer) {
			NetLobby::MaintainCode(s_Match->Links().Socket());
		}
		s_Match->Pump();
		if (!s_Match->Error().empty()) {
			s_PeerIsGone = s_Match->Disconnected();
			s_Desynced = !s_PeerIsGone || !s_StartedFromMenus;
			const auto reason = s_Match->Error();
			EndGame(reason, s_PeerIsGone ? "left" : "desync");
			return false;
		}
		if (!s_Match->ReleasedForPlay()) {
			if (!KeepWaiting(start, draw, progress)) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	s_Log << std::format("Lockstep mesh: {} confirmed peers.", std::popcount(s_Match->Ready())) << std::endl;
	if (s_InputDelay != s_Match->Delay()) {
		LogInputDelayChange(s_Match->Delay());
		s_InputDelay = s_Match->Delay();
	}
	return true;
}

bool NetLockstep::AwaitFrame(Tick inputUpdate, Lines lines) {
	auto start = Clock::now();
	auto progress = start;
	Clock::time_point draw{};
	if (s_SimUpdate > 1) {
		// Exclude time blocked on input from the local speed measurement.
		s_Group.workMS += std::chrono::duration<double, std::milli>(start - s_Group.lastReady).count();
		if ((s_SimUpdate - 1) % 60 == 0) {
			s_Group.slow = s_Group.workMS > 60.0 * (g_TimerMan.GetDeltaTimeMS() + 1.0);
			s_Group.workMS = 0;
		}
	}
	if (s_Group.meshCase == "release-drop" && s_LocalPlayer == 1 && s_SimUpdate == 1) {
		TestDrop(0); // P1 released play, but P2 has not submitted even its initial empty inputs.
	}
	const bool dropping = s_Group.stopAfter && s_SimUpdate == s_Group.stopAfter + 1;
	const bool partial = dropping && s_Group.meshCase == "partial-drop";
	if (dropping && !partial) {
		TestDrop(s_Group.stopAfter);
	}
	if (s_Group.meshCase == "lone-host" && s_LocalPlayer == 1 && s_SimUpdate == 120) {
		lines.emplace_back("Z 1");
	}
	if (s_SimUpdate == 30 && (s_Group.testDrops || (s_Group.logEvents && std::getenv("CCCP_NET_TEST_PLAY")))) {
		PrepareTestEditors(*static_cast<GameActivity*>(g_ActivityMan.GetActivity()));
	}
	DeterminismChecker::StartHistoryUpdate(s_SimUpdate);
	s_StateHashParts.erase(s_StateHashParts.begin(), s_StateHashParts.upper_bound(std::max(s_Match->Compared(s_LocalPlayer), s_SimUpdate - c_MaxUpdatesAhead - 1)));
	const auto hash = LiveStateHash();
	const bool conflict = s_Group.meshCase == "conflict" && s_LocalPlayer == 1 && s_SimUpdate == 120;
	if (conflict) {
		s_Match->FaultNextSubmission(NetMatch::TestFault::ConflictingChat);
	} else if (partial) {
		s_Match->FaultNextSubmission(NetMatch::TestFault::OnlyP3);
		lines.emplace_back("Say\tlast record");
	}
	s_Match->Submit(inputUpdate, lines, s_SimUpdate, hash, s_Group.slow);
	if (partial) {
		s_Match->Pump();
		TestDrop(s_Group.stopAfter);
	}
	if (inputUpdate > s_LocalCompleteThrough) {
		s_LocalCompleteThrough = inputUpdate;
		s_UnconfirmedLines.emplace(inputUpdate, std::move(lines));
	}
	s_Group.blocked.reset();
	while (s_Match->Error().empty()) {
		if (s_StartedFromMenus && !s_LocalPlayer) {
			NetLobby::MaintainCode(s_Match->Links().Socket());
		}
		s_Match->Pump();
		if (!s_Match->Error().empty()) {
			break;
		}
		if (s_Match->AtBoundary()) {
			if (!s_Group.blocked) {
				s_Group.blocked = Clock::now();
			}
			if (!RecoverGroup()) {
				FinishRepair(s_LocalPlayer ? "host-aborted" : "transfer-failed");
				if (!s_Match || s_Desynced || s_PeerIsGone || System::IsSetToQuit()) {
					return false;
				}
				if (s_Match->Error().empty()) {
					if (!s_LocalPlayer) {
						s_Match->AbortRecovery();
					} else {
						s_Desynced = true;
						EndGame("Invalid recovery data from the host.", "desync");
						return false;
					}
				}
				break;
			}
			continue;
		}
		if (auto frame = s_Match->Take()) {
			const auto submitted = s_UnconfirmedLines.find(s_SimUpdate);
			const auto& approved = frame->inputs[s_LocalPlayer];
			if (frame->tick != s_SimUpdate || (frame->active | frame->removed) != s_Participants ||
			    (submitted == s_UnconfirmedLines.end() ? !approved.empty() : submitted->second != approved)) {
				break;
			}
			if (frame->tick == 1 && s_StartedFromMenus) {
				s_Report.Released = true;
				s_Log << std::format("Lockstep start: sent nothing for {} ms at most since the lobby handed over the connection.", s_Match->Links().LongestSilence().count()) << std::endl;
				s_Log << std::format("Lockstep: match {:016x} first update released.", s_MatchID) << std::endl;
			}
			if (frame->removed) {
				auto& game = *static_cast<GameActivity*>(g_ActivityMan.GetActivity());
				LogTestRoster(game, "before");
				s_Participants = frame->active;
				game.RemoveNetworkPlayers(frame->removed);
				LogTestRoster(game, "after");
				for (int slot = 1; slot < c_PlayerCount; ++slot) {
					if (!(frame->removed & (1 << slot))) {
						continue;
					}
					s_InputLines[slot].clear();
					const auto name = s_PlayerNames[slot].empty() ? std::format("P{}", slot + 1) : s_PlayerNames[slot];
					auto message = CleanChatText(std::format("{} {}.", name, s_Match->DepartureReason(slot)));
					s_Log << std::format("Lockstep removed: P{} at {}. {}", slot + 1, frame->tick, message) << std::endl;
					AppendChat(Players::NoPlayer, message);
					if (s_ConfirmAction == MatchAction::Kick && s_KickTarget == slot) {
						s_ConfirmAction.reset();
					}
					if (s_Paused && s_PausedBy == slot && !s_ResumeAtUpdate) {
						s_ConfirmAction.reset();
						s_ResumeAtUpdate = s_SimUpdate + std::lround(3.0F / g_TimerMan.GetDeltaTimeSecs());
					}
				}
			}
			// Apply the advertised target on the same tick, even when several
			// frames arrived together ahead of simulation.
			if (s_InputDelay != s_Match->Delay()) {
				LogInputDelayChange(s_Match->Delay());
				s_InputDelay = s_Match->Delay();
				s_Report.LargestDelay = std::max(s_Report.LargestDelay, s_InputDelay);
			}
			s_Group.lastReady = Clock::now();
			s_RemoteCompleteThrough = s_Match->Next() - 1;
			s_UnconfirmedLines.erase(s_SimUpdate);
			for (int slot = 0; slot < c_PlayerCount; ++slot) {
				if (frame->active & (1 << slot)) {
					s_InputLines[slot][s_SimUpdate] = std::move(frame->inputs[slot]);
				}
			}
			return true;
		}
		const auto blocked = Clock::now();
		if (!s_Group.blocked) {
			s_Group.blocked = blocked;
		}
		if (s_SimUpdate > c_StartSettleUpdates && s_SimUpdate - s_LastStallNotice >= c_StallNoticeInterval &&
		    std::chrono::duration<double, std::milli>(blocked - *s_Group.blocked).count() > g_TimerMan.GetDeltaTimeMS()) {
			s_LastStallNotice = s_SimUpdate;
			s_Match->Stall();
		}
		const int waitingFor = s_Match->WaitingFor();
		if (!KeepWaiting(start, draw, progress)) {
			if (s_PeerIsGone && !s_StartedFromMenus) {
				s_Desynced = true;
			}
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		if (waitingFor >= 0 && s_WaitCountingStart) {
			s_Group.waitedMS[waitingFor] += std::chrono::duration<double, std::milli>(Clock::now() - blocked).count();
		}
	}
	s_PeerIsGone = s_Match->Disconnected();
	s_Desynced = !s_PeerIsGone || !s_StartedFromMenus;
	const std::string reason = s_Match->Error().empty() ? "Frame does not match the submitted input or roster." : s_Match->Error();
	EndGame(reason, s_PeerIsGone ? "left" : "desync");
	return false;
}

Lines NetLockstep::SampleLines(Lines& pending, bool hold) {
	// Mouse movements in a row go as one, and so do the positions of a gamepad's sticks and triggers, since a wait piles up a lot of them for the update after it, and an update's input has to fit in a message.
	std::vector<std::string> lines;
	for (std::string& line: pending) {
		DropEarlierAxisPosition(lines, line);
		if (lines.empty() || !MergeMouseMotion(lines.back(), line)) {
			lines.emplace_back(std::move(line));
		}
	}
	pending.clear();
	if (hold) {
		pending.swap(lines);
	}
	return lines;
}

void NetLockstep::BeginSimUpdate() {
	// Cleared before anything else, so that an update after the game ended doesn't have the last game's wait taken off its work.
	s_LastUpdateWaitS = 0.0;
	if (!s_Active) {
		return;
	}
	// The game is loaded, and the updates send from here on.
	StopKeepAlive();
	if (s_LeaveIsWanted) {
		EndGame("You left the game.", "left");
		return;
	}
	++s_SimUpdate;
	++s_Report.Updates;
	if (Clock::now() >= s_Report.NextAt) {
		SendReport(false);
	}
	{
		// The evidence of a desync is all there once its correction is over and the Actors were dumped for it, or after c_EvidenceCaptureTime in any case.
		std::unique_lock<std::mutex> lock(s_EvidenceMutex);
		// A group may advance between detecting a mismatch and reaching the
		// shared boundary. RecoverGroup closes that capture after verification.
		if (s_Evidence.IsOpen && ((!s_Match && !s_CorrectionIsWanted && s_Repair.start == Clock::time_point{} && s_Evidence.HasDump) || Clock::now() - s_Evidence.OpenedAt >= c_EvidenceCaptureTime)) {
			lock.unlock();
			CloseEvidenceCapture();
		}
	}
	if (s_ArtificialHitchMS > 0 && s_SimUpdate % 60 == 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(s_ArtificialHitchMS));
	}
	if (s_ArtificialSlowMS > 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(s_ArtificialSlowMS));
	}
	if (s_NewFrame) {
		++s_FramesSinceTiming;
		s_NewFrame = false;
	}
	if (s_Epoch == 0 && s_SimUpdate == s_ForcedDesyncUpdate) {
		// Only once, in the first game that gets there, as with the forced rebuild.
		s_ForcedDesyncUpdate = -1;
		// Using up a random number is enough to send this machine's simulation its own way. Hurting every actor a little makes for objects that are off as well, so that the correction has to recreate all of them, brains and the players' own actors included, as it did when testers' games crashed after one.
		RandomNum();
		for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
			for (Actor* actor: *g_MovableMan.GetTeamRoster(team)) {
				if (actor->GetHealth() > 1.0F) {
					actor->SetHealth(actor->GetHealth() - 1.0F);
				}
			}
		}
	}
	if (s_Epoch == 0 && s_SimUpdate == s_ForcedGoldDesyncUpdate) {
		s_ForcedGoldDesyncUpdate = -1;
		// Gold isn't in the state hash, so a random number used up is what gets the difference found.
		RandomNum();
		if (Activity* activity = g_ActivityMan.GetActivity()) {
			activity->ChangeTeamFunds(1.0F, Activity::TeamOne);
		}
	}
	if (s_Epoch == 0 && s_SimUpdate == s_ForcedFogDesyncUpdate) {
		s_ForcedFogDesyncUpdate = -1;
		if (BITMAP* fog = GetFogBitmap(Activity::TeamTwo)) {
			// A strip of the second team's fog changed on this machine alone is the only difference, for the state hash to find and the correction to mend. It is made unseen, with seen rows around an unseen line one pixel thick.
			rectfill(fog, 0, 0, 63, 4, g_BlackColor);
			rectfill(fog, 0, 1, 63, 1, g_MaskColor);
			rectfill(fog, 0, 3, 63, 3, g_MaskColor);
			// Listed as RevealUnseen lists what it reveals, from where the fog's clean-up eats along the line one pixel each update, on past the correction.
			g_SceneMan.GetScene()->GetSeenPixels(Activity::TeamTwo).push_back(Vector(0, 1));
		}
	}
	if (s_LocalPlayer == 0 && s_Epoch == 0 && s_SimUpdate == s_ForcedResyncUpdate) {
		if (s_Match) {
			s_Match->Freeze();
		}
		s_CorrectionIsWanted = true;
		s_ReloadIsForced = true;
		// Only once, in the first game that gets there, since a later one from the menus can be over by then, which can't be rebuilt from.
		s_ForcedResyncUpdate = -1;
	}

	if (!s_Match && s_LocalPlayer == 0) {
		if (s_CorrectionIsWanted && s_CorrectionUpdate == 0) {
			// The other machine can't begin an update that it doesn't have all of this machine's input for, so the first one that it hasn't been told that about is one that both machines will be at the start of.
			s_CorrectionUpdate = std::max(s_LocalCompleteThrough + 1, s_SimUpdate);
		}
		if (s_CorrectionUpdate != 0 && s_SimUpdate == s_CorrectionUpdate) {
			// Saving this machine's game and waiting for the other machine's answers send nothing.
			StartKeepAlive(s_Epoch);
			bool corrected = CorrectOtherMachine();
			StopKeepAlive();
			if (!corrected) {
				s_Log << "Lockstep: failed to get the other player's game matching again, ending at update " << s_SimUpdate << "." << std::endl;
				s_Desynced = true;
				EndGame("The two games stopped matching.", "desync");
				return;
			}
			if (s_SimUpdate == 0) {
				// The game was rebuilt, and the simulation updates are counted over from here.
				return;
			}
		}
	}

	if (s_SimUpdate == 1 && !s_Epoch) {
		s_LaunchEvidence = {};
		s_LaunchEvidence.Pending = true;
		const Scene* scene = g_SceneMan.GetScene();
		const auto hash = scene ? NetLobby::SceneAgreement(*scene) : std::nullopt;
		if (!hash) {
			s_Desynced = true;
			EndGame("Cannot verify " + (scene ? scene->GetPresetName() : std::string("the selected map")) + ". Reload the game after saving or installing the map.", "desync");
			return;
		}
		s_LaunchSceneHash = *hash;
		s_AligningPair = !s_Match;
		s_SentStart = false;
		s_PairLaunchReply.clear();
		if (!AwaitLaunch()) {
			FinishLaunchEvidence(false);
			s_AligningPair = false;
			return;
		}
		FinishLaunchEvidence(true);
		s_Log << "First input dispatch " << GetClockUS() << std::endl;
	}
	std::string extraLines = AdaptInputDelay();
	s_Report.LargestDelay = std::max(s_Report.LargestDelay, s_InputDelay);
	if (s_LocalPlayer != 0 && s_CorrectionIsWanted) {
		// Only the host can do something about the machines not matching, so the other one keeps asking it to.
		extraLines += std::format("{} r\n", s_SimUpdate);
	}

	// This machine's input since the last update goes to a later update, to give it time to get to the other machine. It can't go to an update that was already said to be complete.
	// On shrink a group already submitted this tick. Retain newly sampled
	// events until the next open tick, while still sending this update's hash.
	const bool hold = s_Match && (s_Match->AtLeadLimit() || s_SimUpdate + s_InputDelay <= s_LocalCompleteThrough);
	const Tick inputUpdate = hold ? s_LocalCompleteThrough : std::max(s_SimUpdate + s_InputDelay, s_LocalCompleteThrough + 1);
	auto lines = SampleLines(s_PendingLines, hold);
	auto waitStart = Clock::now();
	const Tick remoteCompleteAtWaitStart = s_RemoteCompleteThrough;
	if (s_Match) {
		if (!AwaitFrame(inputUpdate, std::move(lines))) {
			return;
		}
		waitStart = s_Group.blocked.value_or(Clock::now());
	} else {
		for (std::string& line: lines) {
			s_UnconfirmedLines[inputUpdate].emplace_back(line);
			s_InputLines[s_LocalPlayer][inputUpdate].emplace_back(std::move(line));
		}

		// The checkpoints from here on are made during this update, after its hash.
		DeterminismChecker::StartHistoryUpdate(s_SimUpdate);
		if (s_SimUpdate > s_LastComparedHashUpdate) {
			uint64_t stateHash = LiveStateHash();
			s_StateHashes[s_LocalPlayer][s_SimUpdate] = stateHash;
			s_UnconfirmedHashes.emplace_back(s_SimUpdate, stateHash);
			CompareStateHashes(s_SimUpdate);
		}

		if (s_CorrectionUpdate != 0) {
			// Input for the update that the other machine gets corrected at isn't said to be complete until that is done, which is what keeps the other machine from getting past it.
			s_LocalCompleteThrough = std::max(s_LocalCompleteThrough, std::min(inputUpdate, s_CorrectionUpdate - 1));
		} else if (s_LeaveInputUpdateOpen) {
			// The next update's input goes to this same update now, which is what makes the delay one shorter.
			s_LeaveInputUpdateOpen = false;
			LogInputDelayChange(s_InputDelay - 1);
			--s_InputDelay;
		} else {
			s_LocalCompleteThrough = inputUpdate;
		}
		static const bool dropBurst = std::getenv("CCCP_NET_TEST_TERRAIN_BURST") != nullptr;
		if (dropBurst && s_Epoch == 0 && s_SimUpdate >= 180 && s_SimUpdate <= 182) {
			s_Log << "Dropped pair state " << s_SimUpdate << "." << std::endl;
		} else {
			SendState(extraLines);
		}

		waitStart = Clock::now();
		auto lastSend = waitStart;
		Receive();
		if (UseReceivedBlob()) {
			return;
		}
		Clock::time_point lastWaitDraw{};
		Clock::time_point lastProgressLog = waitStart;
		// Keep both windows within updateIsNear even if the peer sends input
		// without hashes or acknowledgements. Continue pumping input while full.
		while (!s_Desynced && (s_RemoteCompleteThrough < s_SimUpdate ||
		                       s_SimUpdate - s_LastComparedHashUpdate >= c_MaxUpdatesAhead - 1 ||
		                       s_UnconfirmedHashes.size() >= c_MaxUpdatesAhead - 1)) {
			if (!KeepWaiting(waitStart, lastWaitDraw, lastProgressLog)) {
				return;
			}
			// Both machines could be waiting on a message of the other's that got lost, so what the other one may be missing is sent again every so often.
			if (Clock::now() - lastSend > std::chrono::milliseconds(c_ResendIntervalMS)) {
				SendState();
				lastSend = Clock::now();
			}
			NetSocket::WaitToReceive(s_Socket, 1);
			Receive();
			if (UseReceivedBlob()) {
				return;
			}
		}
	}
	if (!s_WaitText.empty()) {
		s_ConfirmAction.reset();
		s_WaitText.clear();
	}
	// A wait of less than an update is just this machine keeping in step with the other one, and doesn't show.
	// A line a second about how evenly this machine gets to its updates, and how long it waits for the other one's input, goes to the log file, and to stderr with CCCP_NET_LOG.
	static const bool logTimings = std::getenv("CCCP_NET_LOG") != nullptr;
	{
		static Clock::time_point lastUpdateStart = waitStart;
		static Clock::time_point intervalStart;
		if (s_SimUpdate == 1) {
			intervalStart = waitStart;
		}
		static double longestIntervalMS = 0.0, longestWaitMS = 0.0, totalWaitMS = 0.0;
		double waitMS = std::chrono::duration<double, std::milli>(Clock::now() - waitStart).count();
		s_LastUpdateWaitS = waitMS / 1000.0;
		if (s_WaitCountingStart) {
			s_WaitedMS += waitMS;
			s_WaitedSinceTakenS += waitMS / 1000.0;
		} else {
			s_WaitCountingStart = Clock::now();
			// Nothing from before the game got going is made up by the clock, or both machines would run a burst of updates ahead of each other's input.
			s_WaitedSinceTakenS = std::chrono::duration<double>(*s_WaitCountingStart - s_WaitedLastTaken).count();
		}
		longestIntervalMS = std::max(longestIntervalMS, std::chrono::duration<double, std::milli>(waitStart - lastUpdateStart).count());
		static double lastWaitMS = 0.0;
		// The log file only gets the waits that players would notice, so that it stays small enough to send.
		if (waitMS > (logTimings ? 25.0 : 100.0)) {
			s_DetailLog << std::format("Lockstep wait: update {}, waited {:.0f} ms for input through it, had it through {} when the wait began. This machine took {:.0f} ms over the update before, apart from waiting. Delay {}, own input complete through {}.", s_SimUpdate, waitMS, remoteCompleteAtWaitStart, std::chrono::duration<double, std::milli>(waitStart - lastUpdateStart).count() - lastWaitMS, s_InputDelay, s_LocalCompleteThrough) << std::endl;
		}
		lastWaitMS = waitMS;
		longestWaitMS = std::max(longestWaitMS, waitMS);
		totalWaitMS += waitMS;
		lastUpdateStart = waitStart;
		if (s_SimUpdate % 60 == 0) {
			const auto intervalEnd = Clock::now();
			const double elapsedMS = std::chrono::duration<double, std::milli>(intervalEnd - intervalStart).count();
			intervalStart = intervalEnd;
			s_DetailLog << std::format("Lockstep timing: update {}, delay {} (allowance {}), worst ping {:.0f} ms, typical ping {:.0f} ms, margin {:.0f} ms, longest gap between updates {:.0f} ms, {} frames, waited {:.0f} ms in all and {:.0f} ms at most over {:.3f} ms. {}", s_SimUpdate, s_InputDelay, s_StallAllowance, s_PingSamplesMS.empty() ? 0.0 : *std::max_element(s_PingSamplesMS.begin(), s_PingSamplesMS.end()), InputDelayRule::GetTypicalPingMS(s_PingSamplesMS), InputDelayRule::GetMarginMS(s_PingSamplesMS, g_TimerMan.GetDeltaTimeMS()), longestIntervalMS, s_FramesSinceTiming, totalWaitMS, longestWaitMS, elapsedMS, g_TimerMan.TakeSpeedStats()) << std::endl;
			longestIntervalMS = longestWaitMS = totalWaitMS = 0.0;
			s_FramesSinceTiming = 0;
		}
	}
	if (double waitedMS = std::chrono::duration<double, std::milli>(Clock::now() - waitStart).count(); waitedMS > g_TimerMan.GetDeltaTimeMS()) {
		++s_StalledUpdateCount;
		s_StalledMS += waitedMS;
		// The other machine's input is getting here too late, so ask it to hold its input back for longer. The start is left out, since the machines are still falling into step then.
		if (!s_Match && s_SimUpdate > c_StartSettleUpdates && s_SimUpdate - s_LastStallNotice >= c_StallNoticeInterval) {
			s_LastStallNotice = s_SimUpdate;
			SendToPeer(std::format("{} g\n", s_SimUpdate));
		}
	}
	// Waiting that players notice gets its cause in the status line. A bad connection makes both machines wait, or a ping late for the delay, and a slow machine makes the other one wait a little every update, with the ping steady.
	// A slow machine that hitches makes a late ping too, and gets called a bad connection.
	if (s_SimUpdate > c_StartSettleUpdates) {
		s_LagWindowWaitedMS += s_LastUpdateWaitS * 1000.0;
	}
	if (double windowMS = std::chrono::duration<double, std::milli>(Clock::now() - s_LagWindowStart).count(); windowMS > 5000.0) {
		std::string reason = s_LagWindowWaitedMS < 0.1 * windowMS ? "" : (s_LagWindowConnectionSigns > 0 ? "connection unstable" : s_PeerName + "'s PC can't keep up");
		if (s_Match && !reason.empty()) {
			const int slow = s_Match->SlowSlot();
			reason = slow >= 0 ? std::format("P{}'s PC can't keep up", slow + 1) : "connection unstable";
		}
		if (reason != s_LagReason) {
			s_DetailLog << std::format("Lockstep lag: at update {}, waited {:.0f} ms of {:.0f} ms, with {} waits of the other machine and late pings: {}.", s_SimUpdate, s_LagWindowWaitedMS, windowMS, s_LagWindowConnectionSigns, reason.empty() ? "no reason shown" : reason) << std::endl;
			s_LagReason = reason;
		}
		s_LagWindowStart = Clock::now();
		s_LagWindowWaitedMS = 0.0;
		s_LagWindowConnectionSigns = 0;
	}

	// How much input of each kind each player's machine sent, for the log, to see where a dead mouse or keyboard goes missing.
	static int appliedCounts[c_PlayerCount][3] = {};
	int endedBy = -1;
	bool restart = false;
	s_ApplyingInput = true;
	for (int player = 0; player < c_PlayerCount; ++player) {
		std::map<long long, std::vector<std::string>>& playerLines = s_InputLines[player];
		if (auto lines = playerLines.find(s_SimUpdate); lines != playerLines.end()) {
			// A committed (tick, sender) identifies one chat entry. Retries
			// never reach this loop and repeated lines in one input count once.
			bool saidThisUpdate = false;
			for (const std::string& line: lines->second) {
				if (line == "Z 1" || line == "Z 0") {
					if (line == "Z 1" && AllowsAction(player, MatchAction::Pause)) {
						s_Paused = true;
						s_PausedBy = player;
						s_ResumeAtUpdate = 0;
						s_Log << "Lockstep: paused by player " << player + 1 << " at update " << s_SimUpdate << "." << std::endl;
					} else if (line == "Z 0" && s_ResumeAtUpdate == 0 && AllowsAction(player, MatchAction::Resume)) {
						s_ConfirmAction.reset();
						s_ResumeAtUpdate = s_SimUpdate + std::lround(3.0F / g_TimerMan.GetDeltaTimeSecs());
						s_Log << "Lockstep: resumed at update " << s_SimUpdate << ", to carry on at update " << s_ResumeAtUpdate << "." << std::endl;
					}
					continue;
				} else if (line.size() == 3 && line.starts_with("K ")) {
					const int target = line.back() - '0';
					if (!s_LocalPlayer && s_Paused && AllowsAction(player, MatchAction::Kick, target)) {
						DropGuest(target, "was removed by the host");
					}
					continue;
				} else if (line == "X" || line == "R") {
					if (s_Paused && AllowsAction(player, line == "R" ? MatchAction::Restart : MatchAction::End)) {
						endedBy = player;
						restart = line == "R";
					}
					continue;
				} else if (line.starts_with("Say\t")) {
					if (std::exchange(saidThisUpdate, true)) {
						// A hostile peer could otherwise get hundreds of log lines written per update.
						continue;
					}
					// The other machine's text can't be trusted to be clean.
					std::string text = CleanChatText(std::string_view(line).substr(4));
					AppendChat(player, text);
					if (player != s_LocalPlayer) {
						g_GUISound.PlayChatMessageSound();
					}
					s_Log << std::format("Lockstep chat: player {}: {}", player + 1, text) << std::endl;
					continue;
				} else if (line.starts_with("Cart\t") || line == "Buy" || line == "Close") {
					// What the player did in their local buy menu, for their buy menu in the simulation.
					GameActivity* gameActivity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
					if (BuyMenuGUI* buyMenu = gameActivity ? gameActivity->GetBuyGUI(player) : nullptr) {
						std::string what;
						if (line == "Buy") {
							buyMenu->BuyWhenUpdated();
							what = "buy";
						} else if (line == "Close") {
							if (buyMenu->IsEnabled()) {
								buyMenu->SetEnabled(false);
							}
							what = "close";
						} else {
							buyMenu->SetCartFromLine(line);
							std::list<const SceneObject*> items;
							buyMenu->GetOrderList(items);
							what = std::format("cart of {} items", items.size());
						}
						s_DetailLog << std::format("Lockstep buy menu: player {} {} at update {}.", player + 1, what, s_SimUpdate) << std::endl;
					}
					continue;
				}
				// A wire line cannot name another player's virtual device or issue
				// recorder-only commands such as focus changes or end-of-replay.
				const bool pad = line.starts_with("j a ") || line.starts_with("j b ");
				const bool device = line.starts_with("m ") || line.starts_with("k ") || line.starts_with("w ") || line.starts_with("b ");
				if ((!pad && !device) || !std::string_view(line).substr(pad ? 4 : 2).starts_with(std::to_string(GetPlayerDeviceID(player)) + " ")) {
					continue;
				}
				InputRecorder::ApplyLine(line);
				if (size_t kind = std::string_view("kmb").find(line.empty() ? ' ' : line[0]); kind != std::string_view::npos) {
					++appliedCounts[player][kind];
				}
			}
			playerLines.erase(lines);
		}
	}
	s_ApplyingInput = false;
	if (s_Paused && s_ResumeAtUpdate > 0 && s_SimUpdate >= s_ResumeAtUpdate) {
		s_Paused = false;
		if (s_Group.meshCase == "lone-host") {
			s_LogFile << "Lockstep pause ended at " << s_SimUpdate << std::endl;
		}
		s_ConfirmAction.reset();
		s_ResumeAtUpdate = 0;
	}
	if (endedBy >= 0) {
		EndGame((endedBy == s_LocalPlayer ? std::string("You") : StartOfSentence(s_PeerName)) + (restart ? " restarted the game." : " ended the game."), "left", restart);
		return;
	}
	if (s_SimUpdate % 60 == 0) {
		for (int player = 0; player < c_PlayerCount; ++player) {
			if (!IsParticipating(player)) {
				continue;
			}
			Vector aim = g_UInputMan.AnalogAimValues(player);
			std::string drawnAhead = player == s_LocalPlayer ? std::format(", drawn aim ahead by up to {:.0f} degrees", RadiansToDegrees(InstantAim::TakeLargestTurn())) : "";
			s_DetailLog << std::format("Lockstep input: player {} on device {}, got {} key, {} mouse move and {} mouse button events, aim {:.2f} {:.2f}{}.", player + 1, static_cast<int>(g_UInputMan.GetControlScheme(player)->GetDevice()), appliedCounts[player][0], appliedCounts[player][1], appliedCounts[player][2], aim.m_X, aim.m_Y, drawnAhead) << std::endl;
			std::fill(std::begin(appliedCounts[player]), std::end(appliedCounts[player]), 0);
		}
	}
}

size_t NetLockstep::MaxWireBytes() {
	return s_Match ? s_Match->Links().MaxWireBytes() : 0;
}

void NetLockstep::TestGuestRequests() {
	if (std::getenv("CCCP_UI_SCRIPT") && s_LocalPlayer && IsPaused() && s_PausedBy != s_LocalPlayer) {
		s_PendingLines.insert(s_PendingLines.end(), {"Z 0", "R", "X", "K 2"});
		s_Log << "Lockstep test: sent restricted guest requests." << std::endl;
	}
}

void NetLockstep::SendBuyMenuLine(std::string line) {
	if (line.starts_with("Cart\t") && !s_PendingLines.empty() && s_PendingLines.back().starts_with("Cart\t")) {
		s_PendingLines.back() = std::move(line);
	} else {
		s_PendingLines.emplace_back(std::move(line));
	}
}

void NetLockstep::Log(std::string_view message) {
	s_Log << "Lockstep: " << message << std::endl;
}

std::vector<std::vector<std::string>> NetLockstep::GetPendingLocalLines() {
	if (!s_Active) {
		return {};
	}
	// What came in since the last update goes where BeginSimUpdate will put it, after all of those.
	return LayOutPendingLines(s_Match ? s_UnconfirmedLines : s_InputLines[s_LocalPlayer], s_SimUpdate + 1, std::max(s_SimUpdate + 1 + s_InputDelay, s_LocalCompleteThrough + 1), s_PendingLines);
}

std::vector<std::vector<std::string>> NetLockstep::LayOutPendingLines(const std::map<long long, std::vector<std::string>>& inputLines, long long firstUpdate, long long currentUpdate, const std::vector<std::string>& currentLines) {
	std::vector<std::vector<std::string>> linesPerUpdate;
	if (!inputLines.empty()) {
		currentUpdate = std::max(currentUpdate, inputLines.rbegin()->first + 1);
	}
	for (long long update = firstUpdate; update < currentUpdate; ++update) {
		auto lines = inputLines.find(update);
		linesPerUpdate.emplace_back(lines != inputLines.end() ? lines->second : std::vector<std::string>());
	}
	linesPerUpdate.emplace_back(currentLines);
	return linesPerUpdate;
}

long long NetLockstep::GetSimUpdate() {
	return s_SimUpdate;
}

std::vector<std::pair<float, float>> NetLockstep::GetPendingLocalMouseMotion() {
	std::vector<std::pair<float, float>> motions;
	for (const std::vector<std::string>& lines: GetPendingLocalLines()) {
		std::pair<float, float> motion{0.0F, 0.0F};
		for (const std::string& line: lines) {
			float x = 0.0F;
			float y = 0.0F;
			// See InputRecorder::EventToLine: the device, the position, and then how far it moved.
			if (std::sscanf(line.c_str(), "m %*u %*f %*f %f %f", &x, &y) == 2) {
				motion.first += x;
				motion.second += y;
			}
		}
		motions.emplace_back(motion);
	}
	return motions;
}

std::vector<std::pair<std::optional<int>, std::optional<int>>> NetLockstep::GetPendingLocalStickMotion(SDL_JoystickID joystick, int axisX, int axisY) {
	std::vector<std::pair<std::optional<int>, std::optional<int>>> motions;
	for (const std::vector<std::string>& lines: GetPendingLocalLines()) {
		std::pair<std::optional<int>, std::optional<int>> motion;
		for (const std::string& line: lines) {
			unsigned int lineJoystick = 0;
			int axis = 0;
			int value = 0;
			// See InputRecorder::EventToLine: the joystick, the axis and where it is.
			if (std::sscanf(line.c_str(), "j a %u %d %d", &lineJoystick, &axis, &value) == 3 && lineJoystick == joystick) {
				if (axis == axisX) {
					motion.first = value;
				} else if (axis == axisY) {
					motion.second = value;
				}
			}
		}
		motions.emplace_back(motion);
	}
	return motions;
}

bool NetLockstep::KeepWaiting(Clock::time_point waitStart, Clock::time_point& lastWaitDraw, Clock::time_point& lastProgressLog) {
	// P1's release ends loading even if a guest never submits tick 1.
	// The legacy pair protocol has no separate release.
	const bool isLoading = s_Match ? !s_Match->ReleasedForPlay() : s_RemoteCompleteThrough <= 0;
	const auto now = Clock::now();
	const int limitS = isLoading ? c_WaitTimeoutS : s_Match ? (NetMatch::c_Quiet + NetMatch::c_Grace).count() + 2 : c_SilenceTimeoutS;
	if (s_Match && !isLoading) {
		s_Match->CheckConnections(waitStart, now);
	}
	const auto limit = std::chrono::seconds(limitS);
	const auto wait = s_Match ? s_Match->WaitStatus(waitStart, now, limit)
	                          : NetMatch::Wait{-1, s_LastHeardFrom, now - std::max(waitStart, s_LastHeardFrom) > limit, false};
	const std::string peer = !s_Match ? s_PeerName : wait.slot >= 0 && !s_PlayerNames[wait.slot].empty() ? s_PlayerNames[wait.slot] :
	                         s_LocalPlayer ? "the host" : std::format("P{}", wait.slot + 1);
	// Only P1 can choose between cancellation and launch.
	// A connected guest may have loaded much earlier than the host.
	const bool awaitingLaunch = s_StartedFromMenus && s_Match && isLoading;
	if (awaitingLaunch && !s_LocalPlayer) {
		const char* forced = std::getenv("CCCP_UI_SCRIPT") ? std::getenv("CCCP_NET_TEST_START_TIMEOUT_S") : nullptr;
		if (now - waitStart >= std::chrono::seconds(forced ? std::max(1, std::atoi(forced)) : c_WaitTimeoutS)) {
			EndGame("Timed out waiting for everyone to load.", "lost");
			return false;
		}
	}
	if (s_Match && !isLoading && !s_LocalPlayer && !s_PeerIsGone && (wait.silent || wait.stalled)) {
		// Process all simultaneous timeouts before consuming the next frame.
		int slot = wait.slot;
		if (slot > 0) {
			do {
				DropGuest(slot, "timed out");
				const auto next = s_Match->WaitStatus(waitStart, now, limit);
				slot = next.silent ? next.slot : -1;
			} while (slot > 0);
			// A waiting-screen Leave prompt belongs to that wait. Clearing
			// only the text leaves a hidden confirmation consuming Escape.
			s_ConfirmAction.reset();
			s_WaitText.clear();
			return true;
		}
	}
	if (IsTimeToLogProgress(lastProgressLog)) {
		std::string receiving = s_IncomingBlobID != 0 && s_BlobPartsLeft > 0 ? std::format(", receiving {} of {} parts of the host's game", s_BlobPartsDone.size() - s_BlobPartsLeft, s_BlobPartsDone.size()) : "";
		s_Log << std::format("Lockstep: still waiting for {}'s input for update {} after {:.0f} s, last heard from {:.0f} s ago{}.", peer, s_SimUpdate, SecondsSince(waitStart), SecondsSince(wait.heard), receiving) << std::endl;
	}
	if (s_PeerIsGone || wait.silent || wait.stalled) {
		std::string reason = s_PeerIsGone ? StartOfSentence(peer) + " left the game." : "Lost the connection to " + peer + ".";
		if (!s_PeerIsGone && !wait.silent && wait.stalled) {
			reason = awaitingLaunch && s_LocalPlayer ? "The host didn't respond. Disconnected." : "The match stopped progressing.";
		}
		const char* end = s_PeerIsGone ? "left" : "lost";
		if (!s_PeerIsGone) {
			const double waitedMS = std::chrono::duration<double, std::milli>(now - waitStart).count();
			s_Log << std::format("Lockstep timeout: update {} loading {} silent {} stalled {} waited {:.0f} ms last heard {:.0f} ms ago.",
			                     s_SimUpdate, isLoading, wait.silent, wait.stalled, waitedMS, std::chrono::duration<double, std::milli>(now - wait.heard).count()) << std::endl;
			// A terminal wait returns before the normal update counters run.
			if (!isLoading && s_WaitCountingStart) {
				s_WaitedMS += waitedMS;
				s_StalledMS += waitedMS;
				++s_StalledUpdateCount;
			}
		}
		s_PeerIsGone = true;
		s_WaitText.clear();
		EndGame(reason, end);
		return false;
	}
	const auto silentFor = now - std::max(waitStart, wait.heard);
	// A wait that the player gets to notice says who it is for and how long it can go on for, and the window is kept alive through it.
	if (Clock::now() - waitStart > std::chrono::seconds(1) && Clock::now() - lastWaitDraw > std::chrono::milliseconds(50)) {
		lastWaitDraw = Clock::now();
		if (s_ConfirmAction != MatchAction::Leave && !(s_ConfirmAction == MatchAction::Kick && s_Match && s_Match->ReconnectSeconds(s_KickTarget, now))) {
			s_ConfirmAction.reset();
		}
		std::string reconnect;
		s_WaitKickSlots = 0;
		if (s_Match && !isLoading) {
			for (int slot = 0; slot < c_PlayerCount; ++slot) {
				const int left = s_Match->ReconnectSeconds(slot, now);
				if (!left) {
					continue;
				}
				if (!slot) {
					reconnect = std::format("Reconnecting to host... {} s\n", left);
					break;
				}
				const auto& name = s_PlayerNames[slot];
				reconnect += std::format("P{} {} reconnecting... {} s\n", slot + 1, name, left);
				if (!s_LocalPlayer) {
					s_WaitKickSlots |= 1 << slot;
				}
			}
		}
		if (awaitingLaunch && s_LeaveIsWanted && s_LocalPlayer) {
			s_WaitText = "Leaving... Waiting for the host to respond.";
		} else if (!reconnect.empty()) {
			reconnect.pop_back();
			s_WaitText = reconnect;
		} else if (s_Match && s_Match->AtBoundary()) {
			const int percent = s_Match->RecoveryPercent();
			s_WaitText = percent >= 0 && percent < 100 ? std::format("Restoring match... {}%", percent) : "Verifying match...";
		} else if (s_IncomingBlobID != 0 && s_BlobPartsLeft > 0) {
			// The host's game can take a while to come in, and it keeps coming in until it has, so how much of it has is what the player gets told.
			s_WaitText = std::format("Getting {}'s game: {}%", s_PeerName, 100 * (s_BlobPartsDone.size() - s_BlobPartsLeft) / s_BlobPartsDone.size());
		} else {
			s_WaitText = std::format("Waiting for {}{}... {}", peer, isLoading ? " to load" : "", limitS - std::chrono::duration_cast<std::chrono::seconds>(silentFor).count());
		}
		if (s_WaitCallback) {
			s_WaitCallback();
		}
		if (System::IsSetToQuit()) {
			s_WaitText.clear();
			return false;
		}
		if (s_LeaveIsWanted) {
			if (awaitingLaunch && s_Match->RequestLoadCancellation()) {
				// If release wins the race, the next update handles the leave normally.
				return true;
			}
			s_WaitText.clear();
			EndGame("You left the game.", "left");
			return false;
		}
	}
	return true;
}

bool NetLockstep::MeetAtStart() {
	if (!AlignLaunchTerrain()) {
		return false;
	}
	s_AligningPair = false;
	s_StartLineReceived = false;
	// The machine that loads first would otherwise send its first input long before the other one is there to get it, so the other one would start as soon as it loaded, ahead by the time a message takes.
	// Instead, both measure the ping while they wait for each other, and the host says when to send the first input: right away for the other machine, and after half the ping for itself, so that both get there at about the same moment.
	// The wait for that first input then puts the machines in step, even when messages take longer one way than the other.
	auto waitStart = Clock::now();
	Clock::time_point lastWaitDraw{};
	Clock::time_point lastProgressLog = waitStart;
	Clock::time_point lastPing{};
	std::optional<Clock::time_point> firstAnswerAt;
	std::optional<Clock::time_point> startAt;
	s_MeetingAtStart = true;
	while (true) {
		if (!KeepWaiting(waitStart, lastWaitDraw, lastProgressLog)) {
			s_MeetingAtStart = false;
			return false;
		}
		if (Clock::now() - lastPing >= std::chrono::milliseconds(c_StartPingIntervalMS)) {
			SendToPeer(std::format("{} p {}\n", s_SimUpdate, GetClockUS()));
			lastPing = Clock::now();
		}
		NetSocket::WaitToReceive(s_Socket, 1);
		Receive();
		// Timed from the first answer rather than the first measurement, so a connection too slow to measure still starts.
		if (!firstAnswerAt && s_FirstStartAnswerUS >= 0) {
			firstAnswerAt = Clock::now();
		}
		if (s_LocalPlayer == 0) {
			if (!startAt && firstAnswerAt && (s_PingSamplesMS.size() >= c_StartPingCount || Clock::now() - *firstAnswerAt > std::chrono::milliseconds(c_StartPingTimeoutMS))) {
				s_SentStart = true;
				for (int repeat = 0; repeat < 3; ++repeat) {
					SendToPeer(std::format("{} s\n", s_SimUpdate));
				}
				// The measurements had two updates of reading added, which a message on its own doesn't take.
				double oneWayMS = std::max(0.0, InputDelayRule::GetTypicalPingMS(s_PingSamplesMS) - 2.0 * g_TimerMan.GetDeltaTimeMS()) * 0.5;
				startAt = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(oneWayMS));
			}
			if (startAt && Clock::now() >= *startAt) {
				break;
			}
		} else if (s_StartLineReceived) {
			break;
		}
	}
	s_MeetingAtStart = false;
	if (!s_WaitText.empty()) {
		s_ConfirmAction.reset();
		s_WaitText.clear();
	}
	if (s_StartedFromMenus) {
		std::unique_lock<std::mutex> lock(s_SendMutex);
		long long silenceMS = std::chrono::duration_cast<std::chrono::milliseconds>(s_LongestSilence).count();
		lock.unlock();
		s_Log << std::format("Lockstep start: sent nothing for {} ms at most since the lobby handed over the connection.", silenceMS) << std::endl;
	}
	if (s_PingSamplesMS.empty()) {
		s_Log << std::format("Lockstep start: no pings came back, input delay {} updates.", s_InputDelay) << std::endl;
		return true;
	}
	// Nothing of this machine's input has been sent yet, so the delay can start out at whatever fits.
	if (!s_InputDelayIsFixed) {
		s_InputDelay = InputDelayRule::GetWantedDelay(s_PingSamplesMS, g_TimerMan.GetDeltaTimeMS(), s_StallAllowance, c_MaxInputDelay);
	}
	s_Log << std::format("Lockstep start: {} pings, typical ping {:.0f} ms, worst ping {:.0f} ms, input delay {} updates.", s_PingSamplesMS.size(), InputDelayRule::GetTypicalPingMS(s_PingSamplesMS), *std::max_element(s_PingSamplesMS.begin(), s_PingSamplesMS.end()), s_InputDelay) << std::endl;
	return true;
}

void NetLockstep::NoteStall() {
	++s_LagWindowConnectionSigns;
	// A machine that takes long over a frame makes the other one wait once, which shows less than holding all input back for longer to avoid it. So the delay only grows when the waits keep coming, which is the connection's doing.
	s_StallNoticesReceived.push_back(s_SimUpdate);
	while (s_SimUpdate - s_StallNoticesReceived.front() > c_RepeatedStallWindow) {
		s_StallNoticesReceived.pop_front();
	}
	if (!s_InputDelayIsFixed && s_StallAllowance < c_MaxStallAllowance && s_StallNoticesReceived.size() >= c_RepeatedStallCount) {
		++s_StallAllowance;
		s_LastStallAllowanceChange = s_SimUpdate;
		s_StallNoticesReceived.clear();
	}
}

std::string NetLockstep::AdaptInputDelay() {
	if (s_Match) {
		if (s_Match->TakeStall()) {
			NoteStall();
		}
		if (s_StallAllowance > 0 && s_SimUpdate - s_LastStallAllowanceChange > c_StallAllowanceDuration) {
			--s_StallAllowance;
			s_LastStallAllowanceChange = s_SimUpdate;
		}
		// Use the first available measurement during startup, then sample
		// at the same cadence as the original pair rule.
		if (!s_PingSamplesMS.empty() && s_SimUpdate % InputDelayRule::c_PingInterval != 0) {
			return {};
		}
		const double ping = s_Match->MeshRTT();
		if (ping == 0) {
			s_PingSamplesMS.clear();
		}
		if (ping > 0) {
			CountMS(s_Report.PingsByMS, ping);
			s_Report.WorstPingMS = std::max(s_Report.WorstPingMS, ping);
			s_PingSamplesMS.push_back(ping);
			if (s_PingSamplesMS.size() > InputDelayRule::c_PingSampleCount) {
				s_PingSamplesMS.pop_front();
			}
		}
		if (!s_LocalPlayer) {
			if (!s_InputDelayIsFixed && s_PingSamplesMS.empty()) {
				s_Match->SetTarget(InputDelayRule::c_StartupDelay);
			} else if (s_InputDelayIsFixed || s_PingSamplesMS.empty()) {
				s_Match->SetTarget(s_InputDelay);
			} else {
				const auto wanted = InputDelayRule::GetWantedDelay(s_PingSamplesMS, g_TimerMan.GetDeltaTimeMS(), s_StallAllowance, c_MaxInputDelay);
				s_Match->SetTarget(wanted);
			}
		}
		return {};
	}
	// The ping is measured even when the delay is fixed, since it is shown to the player.
	std::string pingLine;
	if (s_SimUpdate > InputDelayRule::c_PingInterval && s_SimUpdate % InputDelayRule::c_PingInterval == 0) {
		pingLine = std::format("{} p {}\n", s_SimUpdate, GetClockUS());
	}
	if (s_InputDelayIsFixed) {
		return pingLine;
	}
	if (s_StallAllowance > 0 && s_SimUpdate - s_LastStallAllowanceChange > c_StallAllowanceDuration) {
		--s_StallAllowance;
		s_LastStallAllowanceChange = s_SimUpdate;
	}
	if (s_PingSamplesMS.empty()) {
		return pingLine;
	}

	long long nextDelay = s_InputDelayRule.GetNextDelay(s_SimUpdate, s_InputDelay, InputDelayRule::GetWantedDelay(s_PingSamplesMS, g_TimerMan.GetDeltaTimeMS(), s_StallAllowance, c_MaxInputDelay));
	if (nextDelay > s_InputDelay) {
		// Growing leaves some updates without input from this machine, which is fine, so it can be done right away.
		LogInputDelayChange(nextDelay);
		s_InputDelay = nextDelay;
	} else if (nextDelay < s_InputDelay) {
		s_LeaveInputUpdateOpen = true;
	}
	return pingLine;
}

void NetLockstep::LogInputDelayChange(long long newDelay) {
	s_DetailLog << std::format("Lockstep delay: update {}, from {} to {} updates, worst ping {:.0f} ms, typical ping {:.0f} ms, margin {:.0f} ms, allowance {}.", s_SimUpdate, s_InputDelay, newDelay, s_PingSamplesMS.empty() ? 0.0 : *std::max_element(s_PingSamplesMS.begin(), s_PingSamplesMS.end()), InputDelayRule::GetTypicalPingMS(s_PingSamplesMS), InputDelayRule::GetMarginMS(s_PingSamplesMS, g_TimerMan.GetDeltaTimeMS()), s_StallAllowance) << std::endl;
}

namespace {
	// Snapshot before the links return to the lobby, and for periodic reports.
	// Command-line matches have their own counters including simulated losses.
	void SnapshotMenuTraffic() {
		if (!s_StartedFromMenus || !s_Match) {
			return;
		}
		const auto& links = s_Match->Links();
		s_SentMessageCount = links.DatagramsSent();
		s_LargestDatagramSent = links.MaxWireBytes();
		// Include any active link using a relay.
		s_Relayed = false;
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			if (NetLockstep::IsParticipating(slot) && links.IsRelayed(slot)) {
				s_Relayed = true;
				break;
			}
		}
	}
} // namespace

void NetLockstep::Stop() {
	// Before the socket that it sends on is closed.
	StopKeepAlive();
	if (!s_Active) {
		return;
	}
	FinishRepair("stopped");
	if (s_Match) {
		if (s_Group.testDrops && g_ActivityMan.GetActivity()) {
			LogTestRoster(*static_cast<GameActivity*>(g_ActivityMan.GetActivity()), "final");
		}
		if (g_ActivityMan.GetActivity() && g_ActivityMan.GetActivity()->IsOver()) {
			s_Log << "Lockstep: activity completed." << std::endl;
		}
		if (s_LeaveIsWanted || (s_StartedFromMenus && System::IsSetToQuit())) {
			s_Match->Leave();
		} else if (!s_Desynced && s_SimUpdate > 0 && !s_PeerIsGone) {
			if (s_Group.meshCase == "terminal-drop" && s_LocalPlayer == 1) {
				TestDrop(s_SimUpdate);
			}
			s_Match->Finish(s_StartedFromMenus ? s_MatchID : 0);
		}
		if (!s_Match->Error().empty()) {
			s_Log << "Lockstep: " << s_Match->Error() << std::endl;
			s_PeerIsGone = s_Match->Disconnected();
			s_Desynced = !s_PeerIsGone || !s_StartedFromMenus;
		}
		s_MatchedHashCount = s_Match->Compared(s_LocalPlayer) - s_Match->DifferingUpdates();
		s_Log << "Lockstep differing updates: " << s_Match->DifferingUpdates() << std::endl;
		s_SplitMessageCount = s_Match->SplitMessages();
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			if (slot != s_LocalPlayer && IsParticipating(slot) && (!slot || !s_LocalPlayer)) {
				s_Log << std::format("Lockstep: P{} compared through update {}.", slot + 1, s_Match->Compared(slot)) << std::endl;
			}
		}
	}
	DeterminismChecker::KeepHistory(false);
	// The thread has to be joined whether or not there is still a connection, or the program can't exit properly.
	if (s_SenderThread.joinable()) {
		s_SenderThreadRunning = false;
		s_SenderThread.join();
	}
	if (s_Match) {
		SendHeldBackMessages(s_ArtificialLossPercent, true);
		if (s_Group.logEvents) {
			LogTestTraffic("final");
		}
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			if (s_StartedFromMenus && slot != s_LocalPlayer) {
				const auto& links = s_Match->Links();
				s_Log << std::format("Mesh inputs to P{}: direct {}, host {}, relay {}.", slot + 1,
				                     links.SentVia(slot, Route::Direct).inputs, links.SentVia(slot, Route::Host).inputs,
				                     links.SentVia(slot, Route::Relay).inputs) << std::endl;
			}
			if (slot != s_LocalPlayer && IsParticipating(slot)) {
				s_Log << std::format("Lockstep link: P{} waited {:.3f} ms for P{}.", s_LocalPlayer + 1, s_Group.waitedMS[slot], slot + 1) << std::endl;
			}
		}
		if (!s_LocalPlayer) {
			s_Log << std::format("Lockstep host upload: {} bytes.", s_Match->BytesSent()) << std::endl;
		}
		SnapshotMenuTraffic();
		if (s_StartedFromMenus && !System::IsSetToQuit() && !s_PeerIsGone && !s_LeaveIsWanted) {
			NetLobby::ReturnFromMatch(std::move(s_Match->Links()), s_Match->Guests());
		} else if (s_StartedFromMenus && !s_LocalPlayer) {
			NetLobby::DisbandOnline(s_Match->Links().Socket());
		}
		s_Match.reset();
	}
	if (s_Socket >= 0) {
		// The other machine may still need this machine's last input to get as far as this one did, so it is sent a few more times in case it gets lost, and so is the goodbye.
		for (int repeat = 0; repeat < 3 && !s_PeerIsGone; ++repeat) {
			SendState();
			SendHeldBackMessages(s_ArtificialLossPercent, true);
			SendNow("bye");
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		NetSocket::Close(s_Socket);
	}
	s_Log << "Lockstep: ran " << s_SimUpdate << " updates, " << s_MatchedHashCount << " state hashes matched" << (s_Desynced && !s_PeerIsGone ? ", and then the machines DESYNCED." : ".") << std::endl;
	s_Log << "Lockstep: the other machine's state was set to the host's " << s_PatchCount << " times, and the machines were rebuilt from the host's game " << s_Epoch << " times." << std::endl;
	s_Joiner.Clear();
	if (std::getenv("CCCP_NET_TEST_BENCHMARK")) {
		std::lock_guard<std::mutex> lock(s_SendMutex);
		s_Log << "Benchmark bytes " << s_BenchmarkBytes << std::endl;
	}
	s_Log << std::format("Lockstep: largest datagram sent {} bytes, {} messages split.", s_LargestDatagramSent, s_SplitMessageCount) << std::endl;
	s_Log << std::format("Lockstep: {} updates waited for the other player's input, for {:.0f} ms in total.", s_StalledUpdateCount, s_StalledMS) << std::endl;
	if (s_WaitCountingStart) {
		double playedS = std::chrono::duration<double>(Clock::now() - *s_WaitCountingStart).count();
		s_Log << std::format("Lockstep: waited for the other machine's input {:.1f}% of the time, {:.0f} ms over {:.0f} s.", playedS > 0.0 ? 0.1 * s_WaitedMS / playedS : 0.0, s_WaitedMS, playedS) << std::endl;
	}
	s_Log << std::format("Lockstep: input delay ended at {} updates, with a ping of about {:.0f} ms. {} of {} datagrams were thrown away.", s_InputDelay, s_PingSamplesMS.empty() ? 0.0 : s_PingSamplesMS.back(), s_LostMessageCount, s_SentMessageCount) << std::endl;
	CloseEvidenceCapture();
	SendReport(true);
	s_LogFile.close();
	ResetChat();
	s_Active = false;
	if (g_LuaMan.IsLockedDown()) {
		g_ConsoleMan.PrintString("SYSTEM: Lua's os, io and ffi and file writing stay off until the game is restarted.");
	}
	if (s_ControlSchemesAreTakenOver) {
		for (int player = 0; player < c_PlayerCount; ++player) {
			g_UInputMan.GetControlScheme(player)->Create(s_OwnControlSchemes[player]);
			s_ControlSchemeTexts[player].clear();
		}
		g_UInputMan.GiveBackGamepads();
		s_ControlSchemesAreTakenOver = false;
		g_UInputMan.CheckMultiMouseKeyboardEnabled();
	}
}

void NetLockstep::SendReport(bool isFinal) {
	if (!s_Report.Lookup || (s_StartedFromMenus && !s_Report.Released)) {
		return;
	}
	++s_Report.Sent;
	s_Report.NextAt = Clock::now() + std::chrono::seconds(60);
	std::optional<sockaddr_in> address;
	bool isLookedUp = false;
	double lookupSeconds = 0.0;
	{
		std::lock_guard<std::mutex> lock(s_Report.Lookup->Mutex);
		address = s_Report.Lookup->Address;
		isLookedUp = s_Report.Lookup->Done;
		lookupSeconds = s_Report.Lookup->Seconds;
	}
	// Once a match, so that the log of a match whose reports never reached the server shows whether the game had its address.
	if (isLookedUp && !std::exchange(s_Report.LookupIsLogged, true)) {
		if (address) {
			char ip[INET_ADDRSTRLEN] = {};
			inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip));
			s_Log << std::format("Lockstep: the stats server is {}:{}, found in {:.1f} s.", std::string_view(ip), ntohs(address->sin_port), lookupSeconds) << std::endl;
		} else {
			s_Log << "Lockstep: the stats server " << NetLobby::GetServerAddressText() << " could not be found." << std::endl;
		}
	}
	if (!address) {
		return;
	}
	// The lobby server takes printable ASCII only, and as much of it as it lists games with.
	auto title = [](std::string text) {
		std::erase_if(text, [](char letter) { return letter < ' ' || letter > '~'; });
		return text.substr(0, 64);
	};
	const Activity* activity = g_ActivityMan.GetActivity();
	const Scene* scene = g_SceneMan.GetScene();
	long long sentCount = 0;
	long long lostCount = 0;
	{
		std::lock_guard<std::mutex> lock(s_SendMutex);
		SnapshotMenuTraffic();
		sentCount = s_SentMessageCount;
		lostCount = s_LostMessageCount;
	}
#ifdef _WIN32
	const char* system = "win";
#elif defined(__APPLE__)
	const char* system = "mac";
#else
	const char* system = "linux";
#endif
	std::string report = std::format("CCO3 stats\nv=1\nmatch={:016x}\nseq={}\nfinal={}\nver={}\nos={}\nplayer={}\nlink={}\nactivity={}\nscene={}\nplayed_s={}\nupdates={}\nping_typ={}\nping_worst={}\ndelay_now={}\ndelay_max={}\nwaits={}\nwait_ms={}\nframe_typ_ms={}\nframe_worst_ms={}\ndesyncs={}\nrepairs={}\nrepair_bytes={}\nlost={}\nsent={}\nend={}",
	                                 s_MatchID, s_Report.Sent, isFinal ? 1 : 0, NetLobby::c_SimVersion, system, s_LocalPlayer + 1, s_Relayed ? "relay" : "direct", title(activity ? activity->GetPresetName() : ""), title(scene ? scene->GetPresetName() : ""),
	                                 s_WaitCountingStart ? std::llround(SecondsSince(*s_WaitCountingStart)) : 0LL, s_Report.Updates, GetTypicalMS(s_Report.PingsByMS), std::llround(s_Report.WorstPingMS), s_InputDelay, s_Report.LargestDelay,
	                                 s_StalledUpdateCount, std::llround(s_WaitedMS), GetTypicalMS(s_Report.FramesByMS), std::llround(s_Report.WorstFrameMS), s_Report.Desyncs, s_Report.Repairs, s_Report.RepairBytes, lostCount, sentCount,
	                                 !isFinal ? "running" : s_Report.End ? s_Report.End : "left");
	// Sent once and forgotten, from a socket of its own: nothing waits for the server, and nothing that goes wrong is of any matter to the game beyond a line in its log.
	int reportSocket = NetSocket::OpenUDP();
	bool isSent = reportSocket >= 0 && sendto(reportSocket, report.data(), report.size(), 0, reinterpret_cast<const sockaddr*>(&*address), sizeof(sockaddr_in)) >= 0;
	if (!isSent && !std::exchange(s_Report.SendFailureIsLogged, true)) {
#ifdef _WIN32
		int error = WSAGetLastError();
#else
		int error = errno;
#endif
		s_Log << "Lockstep: a stats report could not be sent: " << std::system_category().message(error) << "." << std::endl;
	}
	NetSocket::Close(reportSocket);
}

void NetLockstep::SetPeerName(const std::string& name) {
	s_PeerName = name.empty() ? c_NoPeerName : name;
}

void NetLockstep::SetWaitCallback(std::function<void()> callback) {
	s_WaitCallback = std::move(callback);
}

bool NetLockstep::IsPaused() {
	return s_Active && s_Paused;
}

NetLockstep::Overlay NetLockstep::GetOverlay() {
	if (!s_EndingText.empty()) {
		return {s_EndingText, {}};
	}
	const bool waiting = !s_WaitText.empty();
	if (!s_Active || (!waiting && !s_Paused)) {
		return {};
	}
	if (!waiting && s_ResumeAtUpdate > 0) {
		return {std::format("Resuming in {}", 1 + static_cast<long long>(static_cast<float>(s_ResumeAtUpdate - s_SimUpdate) * g_TimerMan.GetDeltaTimeSecs())), {}};
	}
	Overlay menu;
	if (s_ConfirmAction) {
		std::string confirm;
		switch (*s_ConfirmAction) {
			case MatchAction::Leave:
				menu.title = waiting || s_LocalPlayer ? "Leave this match?" : "Leave and close the session for everyone?";
				confirm = "Leave";
				break;
			case MatchAction::Kick:
				menu.title = waiting ? std::format("Continue without P{}?", s_KickTarget + 1) : std::format("Kick P{} ({})?", s_KickTarget + 1, s_PlayerNames[s_KickTarget]);
				confirm = waiting ? "Continue" : "Kick";
				break;
			case MatchAction::Restart:
				menu.title = "Restart this match for everyone?";
				confirm = "Restart";
				break;
			case MatchAction::End:
				menu.title = "End this match for everyone?";
				confirm = "End match";
				break;
			default:
				return {};
		}
		menu.buttons = {{SDL_SCANCODE_RETURN, "[Enter] " + confirm}, {SDL_SCANCODE_ESCAPE, waiting ? "[Esc] Keep waiting" : "[Esc] Cancel"}};
		return menu;
	}
	if (waiting) {
		menu.title = s_WaitText;
		if (!s_LeaveIsWanted) {
			menu.buttons.emplace_back(SDL_SCANCODE_ESCAPE, "[Esc] Leave match");
		}
	} else {
		menu.title = std::format("PAUSED BY P{}  {}", s_PausedBy + 1, s_PlayerNames[s_PausedBy]);
		if (AllowsAction(s_LocalPlayer, MatchAction::Resume)) {
			menu.buttons.emplace_back(SDL_SCANCODE_ESCAPE, "[Esc] Resume");
		}
		if (!s_LocalPlayer && s_StartedFromMenus) {
			menu.buttons.emplace_back(SDL_SCANCODE_F8, "[F8] Leave");
			menu.buttons.emplace_back(SDL_SCANCODE_F9, "[F9] Restart");
		}
		menu.buttons.emplace_back(SDL_SCANCODE_F10, s_LocalPlayer ? "[F10] Leave match" : "[F10] End match");
	}
	for (int slot = 1; slot < c_PlayerCount; ++slot) {
		const auto key = static_cast<SDL_Scancode>(SDL_SCANCODE_F1 + slot);
		if (waiting && (s_WaitKickSlots & (1 << slot))) {
			menu.buttons.emplace_back(key, std::format("[F{}] Continue without P{}", slot + 1, slot + 1));
		} else if (!waiting && s_StartedFromMenus && AllowsAction(s_LocalPlayer, MatchAction::Kick, slot)) {
			menu.buttons.emplace_back(key, std::format("[F{}] Kick P{}  {}", slot + 1, slot + 1, s_PlayerNames[slot]));
		}
	}
	return menu;
}

std::string NetLockstep::GetOverlayText() {
	auto overlay = GetOverlay();
	for (const auto& [key, label]: overlay.buttons) {
		overlay.title += "\n" + label;
	}
	return overlay.title;
}

SDL_FPoint NetLockstep::PlaceButtons(const Overlay& overlay, SDL_Rect bounds, int width, int height) {
	if (s_Mouse.width != width || s_Mouse.height != height) {
		s_Mouse.cursor = {width * 0.5F, height * 0.5F};
	}
	s_Mouse.width = width;
	s_Mouse.height = height;
	s_Mouse.bounds = bounds;
	s_Mouse.displayed = overlay;
	return s_Mouse.cursor;
}

void NetLockstep::EndGame(const std::string& reason, const char* end, bool restart) {
	FinishLaunchEvidence(false);
	FinishRepair(s_LeaveIsWanted ? "left" : s_PeerIsGone ? "disconnected" : "transfer-failed");
	// The correction of a desync ends with the game, and the reason can name the other player.
	CloseEvidenceCapture();
	s_Log << "Lockstep: the game ended at update " << s_SimUpdate << ": " << reason << std::endl;
	// The first ending is the one. A game started from the command line is only stopped, and reported on, once the program quits.
	if (!s_Report.End) {
		s_Report.End = end;
	}
	if (!s_StartedFromMenus) {
		System::SetQuit();
		return;
	}
	// Losing the host during launch tells this guest nothing about whether
	// the group started. Close the link and return to the games list.
	const bool lostLaunch = s_PeerIsGone && s_LocalPlayer && s_Match && !s_Epoch && !s_Match->ReleasedForPlay();
	if (lostLaunch) {
		s_SimUpdate = s_Report.Updates = 0;
	} else if (CancelLoad(reason)) {
		g_ActivityMan.EndActivity();
		g_ActivityMan.PauseActivity(true, true);
		return;
	}
	// A win has its own screen in the game. A player leaving or the connection going is said over the game for a moment, where the players were looking, and the lobby says it again. This goes before stopping, while this player's own view is what gets drawn.
	// Not after a desync, which can leave a game half rebuilt or an object half read that drawing could trip over.
	if ((std::string_view(end) == "left" || std::string_view(end) == "lost") && s_WaitCallback) {
		s_EndingText = reason;
		for (Clock::time_point until = Clock::now() + std::chrono::seconds(2); Clock::now() < until && !System::IsSetToQuit();) {
			if (s_Match && !s_PeerIsGone) {
				s_Match->Links().Pump();
			}
			s_WaitCallback();
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
		s_EndingText.clear();
	}
	Stop();
	s_LastGameEnding = reason;
	// Losing a guest while waiting for the final comparison invalidates
	// an automatic restart. The surviving roster can still ready manually.
	NetLobby::GameEnded(restart && !s_Desynced && (s_LocalPlayer || NetLobby::GetRoster().occupied == s_Participants));
	g_ConsoleMan.PrintString("SYSTEM: " + reason);
	// The game can't be carried on with from here, so it is ended rather than left for the menus to offer resuming.
	g_ActivityMan.EndActivity();
	g_ActivityMan.PauseActivity(true, true);
}

bool NetLockstep::HasTakenOverControlSchemes() {
	return s_ControlSchemesAreTakenOver;
}

void NetLockstep::SetUpControlSchemes() {
	std::array<SDL_JoystickID, Players::MaxPlayerCount> gamepadIDs{};
	for (int player = 0; player < c_PlayerCount; ++player) {
		InputScheme* controlScheme = g_UInputMan.GetControlScheme(player);
		if (!s_ControlSchemesAreTakenOver) {
			s_OwnControlSchemes[player].Create(*controlScheme);
		}
		if (!IsParticipating(player)) {
			continue;
		}
		// Both machines read the same line, so the player's controls work the same on both, whatever each has in its own settings.
		Fuzzing::SaveSeed("control-scheme", s_ControlSchemeTexts[player]);
		if (!controlScheme->FromFixedFields(s_ControlSchemeTexts[player])) {
			controlScheme->Reset();
			controlScheme->SetDevice(InputDevice::DEVICE_MOUSE_KEYB);
			controlScheme->SetPreset(InputScheme::InputPreset::PresetMouseWASDKeys);
		}
		// Whichever device it is for, the player's input arrives on a made up one, which is the same on both machines.
		if (controlScheme->GetDevice() >= InputDevice::DEVICE_GAMEPAD_1) {
			controlScheme->SetDevice(static_cast<InputDevice>(InputDevice::DEVICE_GAMEPAD_1 + player));
			gamepadIDs[player] = static_cast<SDL_JoystickID>(GetPlayerDeviceID(player));
		}
		DeviceID deviceID;
		deviceID.mouseKeyboard = {GetPlayerDeviceID(player), GetPlayerDeviceID(player)};
		controlScheme->SetDeviceID(deviceID);
	}
	g_UInputMan.TakeOverGamepads(gamepadIDs);
	s_ControlSchemesAreTakenOver = true;
	g_UInputMan.CheckMultiMouseKeyboardEnabled();
}

void NetLockstep::StartWhenGameStarts(NetLinks&& links, const NetRoster& roster, int localPlayer, uint64_t matchID) {
	Stop();
	if (localPlayer < 0 || localPlayer >= c_PlayerCount || !(roster.occupied & (1 << localPlayer)) || !(roster.occupied & 1) || roster.occupied > 15 || roster.occupied == 1) {
		s_LastGameEnding = "Invalid player roster.";
		return;
	}
	s_Participants = roster.occupied;
	s_PendingLocalPlayer = localPlayer;
	s_MatchID = matchID;
	for (int slot = 0; slot < c_PlayerCount; ++slot) {
		s_ControlSchemeTexts[slot] = roster.GetPlayer(slot).scheme;
		s_PlayerNames[slot] = roster.GetPlayer(slot).name;
	}
	links.SetScope(matchID, 0);
	links.ResetTraffic();
	s_PendingMatch.emplace(std::move(links), roster.occupied, localPlayer, matchID);
	NetLobby::ConfigurePairs(s_PendingMatch->Mesh(), s_PendingMatch->Links().Socket());
}

bool NetLockstep::CancelLoad(std::string_view reason) {
	if (!s_StartedFromMenus || !s_Match || s_Epoch || s_RemoteCompleteThrough > 0 || s_Match->ReleasedForPlay()) {
		return false;
	}
	StopKeepAlive();
	s_SimUpdate = s_Report.Updates = 0;
	s_Log << "Lockstep: launch cancelled before the first update. " << reason << std::endl;
	SnapshotMenuTraffic();
	NetLobby::ReturnFromStart(std::move(s_Match->Links()), reason);
	s_Match.reset();
	s_Desynced = false;
	Stop();
	s_LastGameEnding = reason;
	NetLobby::GameEnded();
	return true;
}

void NetLockstep::SetRelayed(bool relayed) {
	s_Relayed = relayed;
}

void NetLockstep::PrepareGameStart() {
	if (s_PendingMatch) {
		Stop();
		s_Match = std::exchange(s_PendingMatch, std::nullopt);
		s_Joiner.Clear();
		s_LocalPlayer = s_PendingLocalPlayer;
		s_StartedFromMenus = true;
		s_LeaveIsWanted = false;
		s_LastGameEnding.clear();
		{
			// So that the log line at the end is about this game.
			std::lock_guard<std::mutex> lock(s_SendMutex);
			s_LargestDatagramSent = 0;
			s_SplitMessageCount = 0;
			s_SentMessageCount = 0;
			s_LostMessageCount = 0;
		}

		// Whatever is left of a game before this one is forgotten.
		StartEpoch(0);
		InstantInput::ForgetGame();
		s_PeerIsGone = false;
		s_SendWasRefused = false;
		s_Paused = false;
		s_Mouse = {};
		s_ConfirmAction.reset();
		s_LagReason.clear();
		s_LagWindowStart = Clock::now();
		s_LagWindowWaitedMS = 0.0;
		s_LagWindowConnectionSigns = 0;
		ResetChat();
		s_ResumeAtUpdate = 0;
		s_WaitText.clear();
		s_Desynced = false;
		s_PatchCount = 0;
		s_LastBlobID = 0;
		s_Repair = {};
		s_IncomingBlobID = 0;
		s_VerdictBlobID = 0;
		s_WantedBlobID = 0;
		s_Blob.clear();
		s_ReceivedBlob.clear();
		s_PingSamplesMS.clear();
		s_InputDelayRule.Reset();
		s_MeetingAtStart = false;
		s_FirstStartAnswerUS = -1;
		s_StartLineReceived = false;
		s_WaitedMS = 0.0;
		s_WaitedSinceTakenS = 0.0;
		s_WaitCountingStart.reset();
		s_StalledUpdateCount = 0;
		s_StalledMS = 0.0;
		s_StallAllowance = 0;
		s_StallNoticesReceived.clear();
		s_MatchedHashCount = 0;
		if (!s_InputDelayIsFixed) {
			s_InputDelay = 3;
		}
		s_LastHeardFrom = Clock::now();
		s_Active = true;
		OpenLog(s_LocalPlayer);
		s_Log << "Lockstep: starting a game from the menus with " << s_PeerName << ", playing as player " << s_LocalPlayer + 1 << "." << std::endl;
		s_EvidenceSetup = "The game as set up in the lobby:\n" + NetLobby::GetSetup().ToText() + "\nWhat both machines agreed on:\n" + NetLobby::GetAgreementText();
		s_DetailLog << s_EvidenceSetup << std::flush;
		// Loading the game sends nothing, until the first simulation update.
		StartKeepAlive(0);
		// Test only. One delay for the first load, or comma-separated delays
		// for testing a timeout and a faster retry on the same connection.
		static const char* s_TestLoadDelayS = std::getenv("CCCP_NET_TEST_LOAD_DELAY_S");
		if (s_TestLoadDelayS) {
			std::this_thread::sleep_for(std::chrono::seconds(std::atoi(s_TestLoadDelayS)));
			const char* next = std::strchr(s_TestLoadDelayS, ',');
			s_TestLoadDelayS = next ? next + 1 : nullptr;
		}
	}
	if (!s_Active) {
		return;
	}
	if (HoldsBackMessages() && !s_SenderThread.joinable()) {
		s_SenderThreadRunning = true;
		s_SenderThread = std::thread([]() {
			while (s_SenderThreadRunning) {
				SendHeldBackMessages(s_ArtificialLossPercent);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		});
	}
	if (s_Match && !s_StartedFromMenus) {
		// Service match probes while loading, as the menu launch does.
		// The simulated sender must already be draining its latency queue.
		StartKeepAlive(0);
	}
	if (!s_Match) {
		// A game being rebuilt keeps coming in while this machine draws, which is more than some systems keep by default. This is where games started from the menus and from the command line both come through.
		NetSocket::Set(s_Socket, SO_SNDBUF, c_SocketBufferBytes);
		NetSocket::Set(s_Socket, SO_RCVBUF, s_ReceiveBufferBytes > 0 ? s_ReceiveBufferBytes : c_SocketBufferBytes);
		// Systems can give less than asked for.
		s_Log << std::format("Lockstep: the socket keeps {} KB of what is sent and {} KB of what comes in.", NetSocket::Get(s_Socket, SO_SNDBUF) / 1024, NetSocket::Get(s_Socket, SO_RCVBUF) / 1024) << std::endl;
	}
	s_Log << (s_Relayed ? "Lockstep: playing through the server's relay." : "Lockstep: playing directly.") << std::endl;
	// The match's reports start over, and go to the lobby server that the lobby uses, which a thread looks up so that a name that takes long to look up can't hold the game up.
	s_Report = {};
	s_Report.NextAt = Clock::now() + std::chrono::seconds(60);
	{
		std::lock_guard<std::mutex> lock(s_EvidenceMutex);
		s_Evidence = {};
	}
	std::string serverAddress = NetLobby::GetServerAddressText();
	size_t portStart = serverAddress.rfind(':');
	std::string serverHost = serverAddress.substr(0, portStart);
	if (!s_StatsDisabled && !SecurityCheck::IsRequested() && !InputRecorder::IsReplaying() && !serverHost.empty()) {
		s_Report.Lookup = std::make_shared<StatsLookup>();
		// The server's own port, when the setting leaves it out.
		std::string serverPort = portStart == std::string::npos ? "27650" : serverAddress.substr(portStart + 1);
		std::thread([lookup = s_Report.Lookup, serverHost, serverPort, startedAt = Clock::now()] {
			addrinfo hints{};
			hints.ai_family = AF_INET;
			hints.ai_socktype = SOCK_DGRAM;
			addrinfo* found = nullptr;
			std::optional<sockaddr_in> address;
			if (getaddrinfo(serverHost.c_str(), serverPort.c_str(), &hints, &found) == 0 && found && found->ai_addrlen >= sizeof(sockaddr_in)) {
				address = *reinterpret_cast<const sockaddr_in*>(found->ai_addr);
			}
			if (found) {
				freeaddrinfo(found);
			}
			std::lock_guard<std::mutex> lock(lookup->Mutex);
			lookup->Address = address;
			lookup->Done = true;
			lookup->Seconds = SecondsSince(startedAt);
		}).detach();
	}
	s_Log << (s_Report.Lookup ? "Lockstep: the match's stats are on." : "Lockstep: the match's stats are off.") << std::endl;
	// Everything that the simulation goes by and that the game doesn't set up itself has to start out the same on both machines.
	if (s_StartedFromMenus) {
		g_LuaMan.ResetMatchScripts();
		SeedSimRandomGenerators(0);
		g_PresetMan.LoadMatchScripts();
	} else {
		g_LuaMan.LockDownForMultiplayer();
	}
	MovableObject::SetUniqueIDCounters(std::vector<int64_t>(MovableObject::GetUniqueIDCounters().size(), 0));
	SeedSimRandomGenerators(0);
	SetUpControlSchemes();
}

void NetLockstep::SendState(const std::string& extraLines) {
	// How far this machine has the other one's input, so that the other one can stop repeating it.
	// Which count of the simulation updates this is about comes first, so that a message from before the machines last loaded the same game can be told apart.
	std::string message = std::format("{} e\n", s_Epoch);
	if (s_RemoteAckedThrough == 0) {
		message += s_RebuildVerification;
	}
	message += std::format("{} a\n", s_RemoteCompleteThrough);

	// All of this machine's input that the other one may not have, oldest first. What doesn't fit goes in a later message, once the other machine has confirmed having some of this.
	long long sentThrough = s_RemoteAckedThrough;
	for (long long simUpdate = s_RemoteAckedThrough + 1; simUpdate <= s_LocalCompleteThrough; ++simUpdate) {
		std::string updateLines;
		if (auto lines = s_UnconfirmedLines.find(simUpdate); lines != s_UnconfirmedLines.end()) {
			for (const std::string& line: lines->second) {
				updateLines += std::format("{} {}\n", simUpdate, line);
			}
		}
		if (message.size() + updateLines.size() > c_MaxMessageSize && sentThrough > s_RemoteAckedThrough) {
			break;
		}
		message += updateLines;
		sentThrough = simUpdate;
	}
	if (sentThrough > s_RemoteAckedThrough) {
		// This tells the other machine that it now has all of this machine's input through that update.
		message += std::format("{} .\n", sentThrough);
	}

	message += std::format("{} H\n", s_LastComparedHashUpdate);
	for (size_t i = 0; i < std::min(c_ResentHashCount, s_UnconfirmedHashes.size()); ++i) {
		const auto& [simUpdate, hash] = i == c_ResentHashCount - 1 ? s_UnconfirmedHashes.back() : s_UnconfirmedHashes[i];
		message += std::format("{} h {:016x}\n", simUpdate, hash);
	}
	if (s_LocalPlayer != 0 && s_VerdictBlobID > 0) {
		// The host waits to hear how setting this machine's state to its own went, and keeps being told in case that gets lost.
		message += std::format("{} v {}\n", s_VerdictBlobID, static_cast<int>(s_Verdict));
	}
	if (s_LocalPlayer != 0 && s_WantedBlobID > 0 && s_WantedBlobID == s_LastBlobID) {
		message += std::format("{} w {}{}\n", s_WantedBlobID, s_WantedRemovals ? 'r' : 'x', s_Wanted);
	}
	SendToPeer(message + extraLines);
}

void NetLockstep::SendToPeer(const std::string& text) {
	if (s_Socket < 0 || s_PeerIsGone) {
		return;
	}
	QueueDatagram(-1, {}, text);
}

bool NetLockstep::QueueDatagram(int socket, const sockaddr_in& endpoint, std::string_view text) {
	if (HoldsBackMessages()) {
		auto sendAt = Clock::now();
		if (s_ArtificialBandwidthKBps > 0) {
			sendAt = std::max(sendAt, s_ArtificialLinkFreeAt);
			if (sendAt - Clock::now() > c_ArtificialLinkQueue) {
				std::lock_guard<std::mutex> countLock(s_SendMutex);
				++s_SentMessageCount;
				++s_LostMessageCount;
				return true;
			}
			s_ArtificialLinkFreeAt = sendAt + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(static_cast<double>(text.size()) / (s_ArtificialBandwidthKBps * 1024.0)));
		}
		int holdMS = s_ArtificialLatencyMS + (s_ArtificialJitterMS > 0 ? static_cast<int>(s_LocalRandom() % (s_ArtificialJitterMS + 1)) : 0);
		if (s_SpikeFromUpdate >= 0 && s_Epoch == 0 && s_SimUpdate >= s_SpikeFromUpdate) {
			if (!s_SpikeStartedAt) {
				s_SpikeStartedAt = Clock::now();
			}
			if (Clock::now() - *s_SpikeStartedAt < std::chrono::seconds(s_SpikeSeconds)) {
				holdMS += s_SpikeExtraMS;
			}
		}
		sendAt += std::chrono::milliseconds(holdMS);
		std::lock_guard<std::mutex> lock(s_HeldBackMutex);
		if (s_HeldBackMessages.size() >= 8192) {
			return false;
		}
		auto position = std::upper_bound(s_HeldBackMessages.begin(), s_HeldBackMessages.end(), sendAt, [](const auto& time, const auto& message) { return time < message.when; });
		s_HeldBackMessages.emplace(position, sendAt, std::string(text), socket, endpoint);
		return true;
	}
	if (socket >= 0) {
		return SendLinkDatagram(socket, endpoint, text, s_ArtificialLossPercent);
	}
	SendNow(std::string(text), s_ArtificialLossPercent);
	return true;
}

void NetLockstep::Receive() {
	// As big as a UDP message can be. A smaller one has Windows throw away whatever doesn't fit, and other systems cut it short, which the other machine would repeat for good.
	static char buffer[65536];
	while (s_Socket >= 0) {
		int received = NetSocket::ReceiveNow(s_Socket, buffer, sizeof(buffer));
		if (received <= 0) {
			// A machine that the game is no longer running on refuses what it gets sent, which tells that it is gone much sooner than its silence would. One that was yet to be heard from may just not have been listening yet.
			if (((received < 0 && NetSocket::WasRefused()) || s_SendWasRefused.exchange(false)) && s_RemoteCompleteThrough > 0) {
				s_PeerIsGone = true;
			}
			break;
		}
		std::optional<std::string> text = s_Joiner.Take(std::string_view(buffer, static_cast<size_t>(received)));
		if (!text) {
			continue;
		}
		Fuzzing::SaveSeed(text->starts_with("S ") || text->starts_with("K ") ? "blob-part" : "lockstep-message", *text);
		HandleDatagram(*text);
	}
}

void NetLockstep::FuzzDatagram(std::string_view text) {
	s_LocalPlayer = 1;
	HandleDatagram(std::string(text));
}

bool NetLockstep::FuzzBlob(char kind, std::string_view payload) {
	s_ReceivedBlob = std::string(1, kind);
	AppendValue(s_ReceivedBlob, s_SimUpdate);
	s_ReceivedBlob += payload;
	return UseReceivedBlob();
}

void NetLockstep::HandleDatagram(const std::string& text) {
	// What the other machine says about another game than this one's, from before or after a rebuild, doesn't count as hearing from it, or two machines that ended up in different games would wait on each other for good.
	long long epoch = 0;
	int epochLength = 0;
	if (std::sscanf(text.c_str(), "%lld e%n", &epoch, &epochLength) < 1 || epochLength == 0 || epoch == s_Epoch) {
		s_LastHeardFrom = Clock::now();
	}
	if (text == "hello") {
		// The answer to the joiner's hello got lost, so it is still asking.
		SendNow(std::format("welcome {:016x}", s_MatchID));
	} else if (text == "bye") {
		s_PeerIsGone = true;
	} else if (text.starts_with("L ")) {
		// The host keeps saying to start the game until it hears that this machine has, and that got lost.
		if (text.starts_with("L start") && s_LocalPlayer != 0) {
			SendNow("L started");
		}
	} else if (text.starts_with("S ") || text.starts_with("K ")) {
		HandleBlobPart(text);
	} else if (text.starts_with("A ")) {
		const auto prefix = std::format("A {} ", s_LastBlobID);
		if (s_AligningPair && !s_LocalPlayer && text.starts_with(prefix) && text.size() < 801) {
			s_PairLaunchReply = text.substr(prefix.size());
		}
	} else if (!s_AligningPair && !text.starts_with("welcome")) {
		HandleMessage(text);
	}
}

void NetLockstep::HandleMessage(const std::string& text) {
	// Only accept the first completed input after a pair rebuild with
	// the same full verification as the host. Resend until acknowledged.
	const bool verifyReload = !s_RebuildVerification.empty() && s_RemoteCompleteThrough == 0;
	const bool verified = !verifyReload || text.starts_with(std::format("{} e\n{}", s_Epoch, s_RebuildVerification));
	int remotePlayer = 1 - s_LocalPlayer;
	// The input lines of this message, which only count once the message says that they are all there is for their updates.
	std::map<long long, std::vector<std::string>> messageInput;

	size_t lineStart = 0;
	for (size_t lineEnd = text.find('\n'); lineEnd != std::string::npos; lineStart = lineEnd + 1, lineEnd = text.find('\n', lineStart)) {
		std::string line = text.substr(lineStart, lineEnd - lineStart);
		size_t updateEnd = line.find(' ');
		if (updateEnd == std::string::npos || updateEnd + 1 >= line.size()) {
			continue;
		}
		long long simUpdate = std::atoll(line.c_str());
		std::string content = line.substr(updateEnd + 1);
		// The other machine is not to be trusted with how much gets kept around, or with which kinds of input get applied.
		bool updateIsNear = simUpdate > s_SimUpdate - c_MaxUpdatesAhead && simUpdate < s_SimUpdate + c_MaxUpdatesAhead;

		if (content == "e") {
			if (simUpdate != s_Epoch) {
				return;
			}
		} else if (content == "r") {
			if (s_LocalPlayer == 0) {
				s_CorrectionIsWanted = true;
			}
		} else if (content.starts_with("v ")) {
			if (s_LocalPlayer == 0 && simUpdate == s_LastBlobID) {
				s_VerdictBlobID = static_cast<int>(simUpdate);
				s_Verdict = content[2] == '1';
			}
		} else if (content.starts_with("w x") || content.starts_with("w r")) {
			if (s_LocalPlayer == 0 && simUpdate == s_LastBlobID && content.size() <= c_MaxWantedSize + 3 && content.find_first_not_of("0123456789abcdef", 3) == std::string::npos) {
				s_WantedRemovals = content[2] == 'r';
				s_WantedBlobID = static_cast<int>(simUpdate);
				s_Wanted = content.substr(3);
			}
		} else if (content.starts_with("rebuild ")) {
			continue;
		} else if (content == "a") {
			if (simUpdate > s_RemoteAckedThrough && simUpdate <= s_LocalCompleteThrough) {
				s_RemoteAckedThrough = simUpdate;
				s_UnconfirmedLines.erase(s_UnconfirmedLines.begin(), s_UnconfirmedLines.upper_bound(simUpdate));
			}
		} else if (content == ".") {
			// Messages can arrive late or twice, so only what is new in this one is taken from it.
			if (updateIsNear && simUpdate > s_RemoteCompleteThrough) {
				if (!verified) {
					s_Desynced = true;
					FinishRepair("verification-failed");
					EndGame("The rebuilt games did not match.", "desync");
					return;
				}
				if (verifyReload && !s_RemoteCompleteThrough) {
					FinishRepair();
					++s_Report.Repairs;
				}
				for (auto& [inputUpdate, lines]: messageInput) {
					if (inputUpdate > s_RemoteCompleteThrough && inputUpdate <= simUpdate) {
						s_InputLines[remotePlayer][inputUpdate] = std::move(lines);
					}
				}
				s_RemoteCompleteThrough = simUpdate;
			}
		} else if (content == "H") {
			while (simUpdate <= s_SimUpdate && !s_UnconfirmedHashes.empty() && s_UnconfirmedHashes.front().first <= simUpdate) {
				s_UnconfirmedHashes.pop_front();
			}
		} else if (content.starts_with("h ")) {
			if (updateIsNear && simUpdate > s_LastComparedHashUpdate) {
				s_StateHashes[remotePlayer][simUpdate] = std::strtoull(content.c_str() + 2, nullptr, 16);
				CompareStateHashes(simUpdate);
			}
		} else if (content.starts_with("p ")) {
			if (s_SentStart && !s_LocalPlayer && simUpdate == 1) {
				SendToPeer("1 s\n");
			}
			// Send the other machine's clock reading straight back, for it to tell how long that took.
			SendToPeer(std::format("{} P {}\n", s_SimUpdate, std::atoll(content.c_str() + 2)));
		} else if (content == "s") {
			s_StartLineReceived = true;
		} else if (content.starts_with("P ")) {
			long long sentUS = std::atoll(content.c_str() + 2);
			long long nowUS = GetClockUS();
			// What comes back is a reading of this machine's own clock, so a number from before it started or after now wasn't sent from here.
			if (sentUS < 0 || sentUS > nowUS) {
				continue;
			}
			double pingMS = static_cast<double>(nowUS - sentUS) / 1000.0;
			if (s_MeetingAtStart) {
				// Measurements that waited for the other machine to finish loading say nothing about the connection.
				if (s_FirstStartAnswerUS < 0) {
					s_FirstStartAnswerUS = GetClockUS();
				}
				if (sentUS < s_FirstStartAnswerUS) {
					continue;
				}
				// Both machines read all the time while they meet, where in the game each reads once per update, which the input delay allows for.
				pingMS += 2.0 * g_TimerMan.GetDeltaTimeMS();
			}
			// A measurement this far off is the other machine having been busy with something like loading, and says nothing about the connection.
			if (pingMS >= 0.0 && pingMS < 1000.0) {
				CountMS(s_Report.PingsByMS, pingMS);
				s_Report.WorstPingMS = std::max(s_Report.WorstPingMS, pingMS);
				// Input takes half the time there and back, and the delay is how long it may take.
				if (pingMS * 0.5 > static_cast<double>(s_InputDelay) * g_TimerMan.GetDeltaTimeMS()) {
					++s_LagWindowConnectionSigns;
				}
				s_PingSamplesMS.push_back(pingMS);
				if (s_PingSamplesMS.size() > InputDelayRule::c_PingSampleCount) {
					s_PingSamplesMS.pop_front();
				}
			}
		} else if (content == "g") {
			NoteStall();
		} else if (updateIsNear && std::string_view("kmbwjZXRCBS").find(content[0]) != std::string_view::npos && messageInput.size() < 200 && messageInput[simUpdate].size() < 1000) {
			messageInput[simUpdate].emplace_back(std::move(content));
		}
	}
}

void NetLockstep::ForgetStateHashes(bool resumeUpdate) {
	for (std::map<long long, uint64_t>& stateHashes: s_StateHashes) {
		stateHashes.clear();
	}
	s_StateHashParts.clear();
	s_UnconfirmedHashes.clear();
	s_LastComparedHashUpdate = s_SimUpdate;
	// What was kept of the updates before is no use to compare with the other machine's from here on.
	DeterminismChecker::KeepHistory(true);
	if (resumeUpdate) {
		DeterminismChecker::StartHistoryUpdate(s_SimUpdate);
	}
}

void NetLockstep::StartEpoch(int epoch) {
	s_Epoch = epoch;
	s_RebuildVerification.clear();
	s_CorrectionIsWanted = false;
	s_ReloadIsForced = false;
	s_CorrectionUpdate = 0;

	// A resume that was counting down carries on counting in the new count of updates.
	if (s_ResumeAtUpdate > 0) {
		s_ResumeAtUpdate = std::max(1LL, s_ResumeAtUpdate - s_SimUpdate);
	}
	s_SimUpdate = 0;
	s_LocalCompleteThrough = 0;
	s_RemoteAckedThrough = 0;
	s_RemoteCompleteThrough = 0;
	s_PendingLines.clear();
	s_UnconfirmedLines.clear();
	for (std::map<long long, std::vector<std::string>>& playerLines: s_InputLines) {
		playerLines.clear();
	}
	ForgetStateHashes();
	g_UInputMan.ResetLiveInput();

	s_LastObjectCorrectionUpdate = -c_ObjectCorrectionHoldUpdates;
	s_DumpedAtUpdate = -1;
	s_LeaveInputUpdateOpen = false;
	s_LastStallAllowanceChange = 0;
	s_LastStallNotice = 0;
	// The delay carries on, but when it last changed was counted in the old updates.
	s_InputDelayRule.Reset();
}

namespace {
	// What each attack tries on the other machine: leave a file behind, which the test looks for.
	const char* const c_AttackLines[] = {
	    R"(pcall(function() local f = io.open("attack-test/marker-io.txt", "w") f:write("x") f:close() end))",
	    R"(pcall(function() os.execute("echo x > attack-test/marker-os.txt") end))",
	    R"(pcall(function() local i = LuaMan:FileOpen("Base.rte/attack-marker.txt", "w") LuaMan:FileWriteLine(i, "x") LuaMan:FileClose(i) end))"};

	std::string AttackLines() {
		return std::format("{} {} {}", c_AttackLines[0], c_AttackLines[1], c_AttackLines[2]);
	}

	/// Points the terrain's foreground layer in a game's text at a small image in a module instead of the one sent with it, for the rebuild-layer-path attack.
	std::string WithForeignLayer(std::string gameText) {
		size_t path = gameText.find("Save FG.png");
		size_t lineStart = path == std::string::npos ? path : gameText.rfind("= ", path);
		size_t memory = path == std::string::npos ? path : gameText.find("IsMemoryPNG = 1", path);
		if (memory != std::string::npos && lineStart != std::string::npos) {
			gameText.replace(memory, 15, "IsMemoryPNG = 0");
			gameText.replace(lineStart + 2, path + 11 - (lineStart + 2), "Base.rte/Effects/Casings/Casing000.png");
		}
		return gameText;
	}

	// Adds an attack to one of the object copies, framed as [uint32 index][uint32 size][text], and returns whether there was one to add it to.
	bool AddAttackToObjects(std::string& objects, const std::string& attack) {
		std::string addition;
		if (attack == "copy-script-path") {
			addition = "\n\tScriptPath = Base.rte/../../attack-test/attack.lua";
		} else if (attack == "copy-include" || attack == "copy-then-play") {
			addition = "\n\tIncludeFile = Base.rte/../../attack-test/attack.ini";
		} else if (attack == "copy-script-not-lua") {
			addition = "\n\tScriptPath = Base.rte/attack-payload.txt";
		} else if (attack == "copy-script-value") {
			addition = "\n\tScriptPath = Base.rte/Activities/Utility/TacticsActorInvalidator.lua\n\tAddCustomValue = StringValue\n\t\ttacticsActorInvalidatorSquadInfo = " + base64_encode("(function() " + AttackLines() + " return {} end)()", true);
		} else if (attack == "copy-huge-rotation") {
			addition = "\n\tRotation = Matrix\n\t\tAngleRadians = 1e30";
		} else {
			return false;
		}
		size_t chosen = std::string::npos;
		for (size_t position = 0; position + 2 * sizeof(uint32_t) <= objects.size();) {
			uint32_t size = 0;
			std::memcpy(&size, objects.data() + position + sizeof(uint32_t), sizeof(size));
			std::string_view text(objects.data() + position + 2 * sizeof(uint32_t), size);
			if (!text.starts_with('!')) {
				if (text.starts_with("AHuman\n") || text.starts_with("AHuman\r")) {
					chosen = position;
					break;
				}
				if (chosen == std::string::npos) {
					chosen = position;
				}
			}
			position += 2 * sizeof(uint32_t) + size;
		}
		if (chosen == std::string::npos) {
			return false;
		}
		uint32_t size = 0;
		std::memcpy(&size, objects.data() + chosen + sizeof(uint32_t), sizeof(size));
		// Straight after the class name, the read stops before the object has copied anything from its preset.
		size_t firstLineEnd = std::string_view(objects.data() + chosen + 2 * sizeof(uint32_t), size).find('\n');
		size_t insertAt = attack == "copy-then-play" && firstLineEnd != std::string_view::npos ? firstLineEnd : size;
		objects.insert(chosen + 2 * sizeof(uint32_t) + insertAt, addition);
		size += static_cast<uint32_t>(addition.size());
		std::memcpy(objects.data() + chosen + sizeof(uint32_t), &size, sizeof(size));
		return true;
	}
} // namespace

std::string NetLockstep::MakeCorrection(const std::string& digest, size_t tileCount, std::string_view bitmap, uint64_t seed, size_t* encodedTiles, bool removals) {
	std::vector<bool> wanted;
	for (char digit: bitmap) {
		int bits = std::isxdigit(static_cast<unsigned char>(digit)) ? std::stoi(std::string(1, digit), nullptr, 16) : 0;
		for (int bit = 0; bit < 4; ++bit) {
			wanted.push_back((bits >> bit) & 1);
		}
	}
	// The tiles come before the objects in what the other machine wants. Those are the same bytes on both ends, so this machine's own stay as they are.
	wanted.resize(std::max(wanted.size(), tileCount), false);
	std::vector<bool> wantedObjects(wanted.begin() + static_cast<std::ptrdiff_t>(tileCount), wanted.end());
	// Before they get recreated, which changes them.
	DumpSyncTexts(MovableMan::GetWantedUniqueIDs(digest, wantedObjects));
	std::string objects;
	g_MovableMan.WriteSyncObjects(wantedObjects, objects);
	std::vector<uint32_t> indices;
	for (uint32_t tile = 0; tile < tileCount; ++tile) {
		if (wanted[tile]) {
			indices.push_back(tile);
		}
	}
	const auto tiles = TerrainSync::Encode(RecoveryLayers(), indices);
	if (tiles.empty()) {
		return {};
	}

	// This machine recreates those objects from its copies too, since an object recreated from a copy isn't quite the one that the copy was made of.
	// The random numbers are started over on both machines rather than passed along, which gets them matching just the same.
	std::vector<int64_t> uniqueIDCounters = MovableObject::GetUniqueIDCounters();
	int recreatedCount = 0;
	int removedCount = 0;
	std::string changedObjects;
	// Creating objects takes random numbers, so those have to match before rather than after.
	SeedSimRandomGenerators(seed);
	std::string refusal;
	bool applied = g_MovableMan.ApplySyncObjects(digest, objects, recreatedCount, removedCount, changedObjects, refusal);
	s_Log << std::format("Lockstep: the other player had these objects differently at update {}: {}.", s_SimUpdate, changedObjects) << std::endl;
	if (applied) {
		std::string objectsBlob(1, removals ? c_RemovalsBlob : c_ObjectsBlob);
		AppendValue(objectsBlob, s_SimUpdate);
		AppendValue(objectsBlob, seed);
		AppendValue(objectsBlob, static_cast<uint32_t>(uniqueIDCounters.size()));
		for (int64_t uniqueIDCounter: uniqueIDCounters) {
			AppendValue(objectsBlob, uniqueIDCounter);
		}
		g_SceneMan.GetScene()->RefreshSyncedTerrain();
		AppendValue(objectsBlob, VerificationHash());
		// An attack changes only the copies sent, after this machine has made its own from them.
		if (!s_Attack.empty() && AddAttackToObjects(objects, s_Attack)) {
			s_Log << std::format("Lockstep attack: sent {} at update {}.", s_Attack, s_SimUpdate) << std::endl;
		}
		AppendValue(objectsBlob, static_cast<uint32_t>(objects.size()));
		if (encodedTiles) {
			*encodedTiles = indices.size();
		}
		objectsBlob += objects;
		objectsBlob += tiles;
		return PackCorrection(std::move(objectsBlob));
	}
	return {};
}

std::string NetLockstep::SaveRebuild(std::string& reload) {
	GAScripted* attackedActivity = s_Attack == "rebuild-class-name" ? dynamic_cast<GAScripted*>(g_ActivityMan.GetActivity()) : nullptr;
	std::string realClassName = attackedActivity ? attackedActivity->GetLuaClassName() : "";
	if (attackedActivity) {
		attackedActivity->SetLuaClassName("Atk = 1; " + AttackLines() + "; Atk");
	}
	std::string gameText;
	std::vector<SceneLayerInfo> sceneLayers;
	bool saved = s_Epoch < c_MaxReloadCount && g_ActivityMan.WriteCurrentGame(c_ReloadSaveName, gameText, sceneLayers);
	if (attackedActivity) {
		attackedActivity->SetLuaClassName(realClassName);
		s_Log << std::format("Lockstep attack: sent {} at update {}.", s_Attack, s_SimUpdate) << std::endl;
	}
	if (!saved) {
		return {};
	}
	std::vector<RebuildPacket::Layer> layers = RebuildPacket::FromSceneLayers(sceneLayers);
	size_t terrainSize = 0;
	for (const RebuildPacket::Layer& layer: layers) {
		terrainSize += layer.pixels.size();
	}
	std::string packed = RebuildPacket::Pack(gameText, layers);
	reload.assign(1, c_ReloadBlob);
	AppendValue(reload, s_SimUpdate);
	if (s_Attack == "rebuild-layer-path") {
		reload += RebuildPacket::Pack(WithForeignLayer(gameText), layers);
		s_Log << std::format("Lockstep attack: sent {} at update {}.", s_Attack, s_SimUpdate) << std::endl;
	} else {
		reload += packed;
	}
	long long correctedUpdate = s_SimUpdate;
	s_Log << std::format("Lockstep: rebuilding games from this one at update {}, sending {} KB, {} KB of text and {} KB of terrain before packing.", correctedUpdate, reload.size() / 1024, gameText.size() / 1024, terrainSize / 1024) << std::endl;
	return packed;
}

namespace {
	// Verify the entire corrected terrain and fog, as well as the object
	// hash and the roster that must survive a strict snapshot reload.
	uint64_t VerificationHash() {
		StateHasher result;
		result.Add(GetStateHash());
		// GetStateHash covers all fog rows. Include each terrain layer in full.
		for (const auto& layer: TerrainSync::Measure(TerrainLayers())) {
			result.Add(layer.present);
			result.Add(layer.width);
			result.Add(layer.height);
			result.Add(layer.hash);
		}
		const auto& game = *static_cast<const GameActivity*>(g_ActivityMan.GetActivity());
		result.Add(game.GetActivityState());
		for (int slot = 0; slot < c_PlayerCount; ++slot) {
			result.Add(game.PlayerActive(slot));
			result.Add(game.PlayerHuman(slot));
			result.Add(game.GetTeamOfPlayer(slot));
		}
		for (int team = 0; team < Activity::MaxTeamCount; ++team) {
			result.Add(game.TeamActive(team));
			result.Add(game.TeamIsCPU(team));
			result.Add(game.GetTeamAISkill(team));
			result.Add(game.GetTeamFunds(team));
		}
		result.Add(game.GetCPUTeam());
		return result.GetHash();
	}

	bool VerifyReplies(NetRecovery& barrier, Mask guests, const NetRecovery::Replies& answers, uint64_t verified) {
		for (int slot = 1; slot < 4; ++slot) {
			if (!(guests & (1 << slot))) {
				barrier.Remove(slot);
			} else if (barrier.Missing() & (1 << slot)) {
				std::string_view answer = answers[slot];
				uint32_t receivedEpoch;
				uint64_t hash;
				if (TakeValue(answer, receivedEpoch) && TakeValue(answer, hash) && answer.empty()) {
					barrier.Verdict(slot, receivedEpoch, hash == verified);
				}
			}
		}
		return barrier.CanResume();
	}

	std::optional<std::string> MergeWanted(const NetRecovery::Replies& answers, bool& removals) {
		removals = false;
		// Recreate the union once. Two different requests must not advance
		// the host RNG twice or overwrite one another's corrected state.
		std::string wanted;
		constexpr std::string_view digits = "0123456789abcdef";
		for (const auto& reply: answers) {
			if (reply.empty()) {
				continue;
			}
			if ((reply.front() != 'W' && reply.front() != c_RemovalsBlob) || reply.size() > c_MaxWantedSize + 1 ||
			    reply.find_first_not_of(digits, 1) != std::string::npos) {
				return {};
			}
			removals |= reply.front() == c_RemovalsBlob;
			wanted.resize(std::max(wanted.size(), reply.size() - 1), '0');
			for (size_t i = 1; i < reply.size(); ++i) {
				wanted[i - 1] = digits[digits.find(wanted[i - 1]) | digits.find(reply[i])];
			}
		}
		return wanted;
	}

	// A second request for objects suggests hidden state that copying them missed.
	// A dirty tile alone can still be repaired and verified during that hold.
	bool OnlyTiles(std::string_view wanted, size_t tileCount, bool removals = false) {
		if (removals) {
			return false;
		}
		constexpr std::string_view digits = "0123456789abcdef";
		const auto last = wanted.find_last_not_of('0');
		if (last == std::string_view::npos || last >= (tileCount + 3) / 4) {
			return false;
		}
		return digits.find(wanted[last]) < (1u << std::min<size_t>(4, tileCount - 4 * last));
	}

	std::string MakeDigest(std::string& digest, size_t& tileCount) {
		g_MovableMan.WriteSyncDigest(digest);
		std::string digestBlob(1, c_DigestBlob);
		AppendValue(digestBlob, s_SimUpdate);
		AppendValue(digestBlob, static_cast<uint32_t>(digest.size()));
		digestBlob += digest;
		digestBlob += TerrainSync::Layout(RecoveryLayers());
		std::vector<uint64_t> tileHashes = GetTileHashes();
		for (uint64_t tileHash: tileHashes) {
			AppendValue(digestBlob, tileHash);
		}
		AppendValue(digestBlob, GetGoldHash());
		tileCount = tileHashes.size();
		return PackCorrection(std::move(digestBlob));
	}
} // namespace

bool NetLockstep::CheckCorrectionPackets() {
	// A mismatch on the very next tick must still have the resumed tick's history.
	ForgetStateHashes(true);
	DeterminismChecker::RecordTravel(42, 3);
	DeterminismChecker::RecordSettle(42, 0, (s_SimUpdate + 1) % 60, 1, 17, 1, 60);
	std::ostringstream history;
	const bool recorded = DeterminismChecker::WriteHistory(history, s_SimUpdate, "");
	DeterminismChecker::KeepHistory(false);
	if (!recorded || history.str().find("42=3") == std::string::npos || history.str().find("object 42 ") == std::string::npos) {
		return false;
	}
	const std::string raw = "O" + std::string(8192, 'a');
	auto packed = PackCorrection(raw);
	auto trailing = packed + "x";
	auto truncated = packed.substr(0, packed.size() - 1);
	if (packed.size() >= raw.size() || !UnpackCorrection(packed) || packed != raw || UnpackCorrection(trailing) || UnpackCorrection(truncated)) {
		return false;
	}
	// A guest-only particle has no position in the host bitmap. Even with only a tile
	// requested by the other guest, the merged repair must respect the object hold.
	bool removals;
	const auto merged = MergeWanted({"", "R", "W04", ""}, removals);
	if (!merged || *merged != "04" || OnlyTiles(*merged, 7, removals) || MergeWanted({"", "Rz", "", ""}, removals)) {
		return false;
	}
	// The last digit can contain both tiles and objects, with zero padding.
	return OnlyTiles("040", 7) && !OnlyTiles("08", 7) && !OnlyTiles("", 7) && !OnlyTiles("001", 8);
}

bool NetLockstep::RecoverGroup() {
	const bool host = s_LocalPlayer == 0;
	const auto start = Clock::now();
	auto progress = start;
	Clock::time_point draw{};
	auto& links = s_Match->Links();
	const auto heartbeats = links.Heartbeats();
	s_Repair = {start, s_SimUpdate};
	NetRecovery transfer(s_Epoch);
	transfer.Begin(s_SimUpdate, 1 | s_Match->Guests(), s_Match->Divergent());
	auto pump = [&]() {
		s_Match->Pump();
		if (!s_Match->Error().empty() || !KeepWaiting(start, draw, progress)) {
			return false;
		}
		if (int stalled = transfer.Stalled(s_Match->Reconnecting()); stalled > 0) {
			DropGuest(stalled, "recovery timed out");
		}
		for (int slot = 1; slot < 4; ++slot) {
			if ((transfer.Guests() & (1 << slot)) && !(s_Match->Guests() & (1 << slot))) {
				transfer.Remove(slot);
			}
		}
		const auto before = transfer.Bytes();
		if (auto invalid = transfer.Pump(links, host, s_ArtificialBandwidthKBps)) {
			if (!host) {
				return false;
			}
			s_Log << std::format("Lockstep invalid recovery reply from P{}.", *invalid + 1) << std::endl;
			if (!transfer.RejectReply(*invalid)) {
				DropGuest(*invalid, "sent an unexpected recovery reply");
				transfer.Remove(*invalid);
			}
		}
		if (transfer.Bytes() != before) {
			s_Match->NoteProgress(host ? transfer.Percent() : -1);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return true;
	};

	uint64_t verified = 0;
	bool rebuilt = false;
	bool verifyOnly = false;
	const bool held = s_SimUpdate - s_LastObjectCorrectionUpdate < c_ObjectCorrectionHoldUpdates;
	bool tilesOnly = false;
	std::string_view reason = s_ReloadIsForced ? "forced" : "host-request";
	if (host) {
		NetRecovery::Replies answers;
		bool matched = false;
		if (!s_ReloadIsForced && !transfer.Divergent()) {
			// A returning guest still owns its state. Verify it before replacing anything.
			s_Repair.type = "verify";
			auto request = std::make_shared<std::string>("V");
			AppendValue(*request, s_SimUpdate);
			verified = VerificationHash();
			if (!transfer.Request(transfer.Guests(), request) || !transfer.Collect(transfer.Guests(), answers, pump)) {
				return false;
			}
			matched = VerifyReplies(transfer, transfer.Guests(), answers, verified);
			verifyOnly = matched;
			reason = matched ? "reconnect" : "reconnect-mismatch";
		} else if (!s_ReloadIsForced) {
			DumpActorsForCorrection();
			std::string digest;
			size_t tileCount;
			auto request = std::make_shared<const std::string>(MakeDigest(digest, tileCount));
			if (!transfer.Request(transfer.Divergent(), request) || !transfer.Collect(transfer.Divergent(), answers, pump)) {
				return false;
			}
			bool removals;
			const auto wanted = MergeWanted(answers, removals);
			tilesOnly = wanted && OnlyTiles(*wanted, tileCount, removals);
			reason = !wanted ? "digest-refused" : held && !tilesOnly ? "repeated-object-mismatch" : "copy-failed";
			if (wanted && (!held || tilesOnly)) {
				s_Repair.type = tilesOnly ? "tiles" : "patch";
				const uint64_t seed = s_LocalRandom();
				size_t encodedTiles = 0;
				auto objects = std::make_shared<const std::string>(MakeCorrection(digest, tileCount, *wanted, seed, &encodedTiles, removals));
				if (!objects->empty()) {
					verified = VerificationHash();
					// Matching peers already have the copies. Repeat only the
					// host's local recreation from their own objects and seed.
					// All guests must apply the same object cooldown, including those with nothing to remove.
					auto local = std::make_shared<std::string>(removals ? "r" : "C");
					AppendValue(*local, s_SimUpdate);
					AppendValue(*local, seed);
					*local += *wanted;
					if (!transfer.Request(transfer.Divergent(), objects) ||
					    !transfer.Request(transfer.Guests() & ~transfer.Divergent(), local) || !transfer.Collect(transfer.Guests(), answers, pump)) {
						return false;
					}
					// Collect confirms delivery. Matching guests only received
					// the seed and object selection for their local recreation.
					for (int slot = 1; slot < 4; ++slot) {
						if (transfer.Divergent() & (1 << slot)) {
							s_Log << std::format("Lockstep live P1 tiles {} sent to P{}", encodedTiles, slot + 1) << std::endl;
						}
					}
					matched = VerifyReplies(transfer, transfer.Guests(), answers, verified);
					reason = matched ? "hash-mismatch" : "verification-failed";
				}
			}
		}
		if (!matched) {
			s_Repair.type = "rebuild";
			DumpActorsForCorrection();
			// Save and load once on P1. Only a guest whose verification failed
			// needs another copy. All successful guests remain at the barrier.
			auto snapshot = std::make_shared<std::string>();
			StartKeepAlive(s_Epoch);
			const auto packed = SaveRebuild(*snapshot);
			StopKeepAlive();
			if (packed.empty() || !RebuildGame(packed)) {
				FinishRepair(packed.empty() ? "save-failed" : "load-failed");
				s_Match->AbortRecovery();
				return false;
			}
			rebuilt = true;
			verified = VerificationHash();
			NetRecovery barrier(s_Epoch + 1);
			barrier.Begin(s_SimUpdate, 1 | transfer.Guests(), transfer.Guests());
			for (int attempt = 0; !barrier.CanResume() && attempt < c_RebuildAttempts; ++attempt) {
				if (!transfer.Request(barrier.Missing(), snapshot) || !transfer.Collect(barrier.Missing(), answers, pump)) {
					return false;
				}
				VerifyReplies(barrier, transfer.Guests(), answers, verified);
			}
			if (std::popcount(barrier.Missing()) > 1) {
				FinishRepair("guest-verification-failed");
				s_Match->AbortRecovery();
				return false;
			}
			for (int slot = 1; slot < 4; ++slot) {
				if (barrier.Missing() & (1 << slot)) {
					DropGuest(slot, "could not verify the rebuild");
					barrier.Remove(slot);
				}
			}
		}
		if (s_Group.logEvents && std::getenv("CCCP_NET_TEST_FAIL_HOST")) {
			verified ^= 1;
		}
		// A departure during transfer revises the stop. Confirm the remaining
		// roster on the old links before changing the epoch.
		while (!s_Match->Agreed() || s_Match->Reconnecting()) {
			if (!pump()) {
				return false;
			}
		}
		if (VerificationHash() != verified) {
			FinishRepair("host-verification-failed");
			s_Match->AbortRecovery();
			return false;
		}
	} else {
		bool digestReceived = false;
		bool correctionReceived = false;
		int attempts = 0;
		while (!s_Match->Released()) {
			if (!pump()) {
				return false;
			}
			if (s_Group.logEvents && std::getenv("CCCP_NET_TEST_DROP_REBUILD") && transfer.Receiving(c_ReloadBlob)) {
				LogTestTraffic("partial");
				s_LogFile << "Lockstep receiving rebuild" << std::endl;
				std::this_thread::sleep_for(std::chrono::seconds(2));
			}
			auto request = transfer.Take(0);
			if (request.empty()) {
				continue;
			}
			if (!UnpackCorrection(request)) {
				return false;
			}
			std::string_view payload = request;
			Tick boundary;
			char kind;
			if (!TakeValue(payload, kind) || !TakeValue(payload, boundary) || boundary != s_SimUpdate) {
				return false;
			}
			if ((correctionReceived || rebuilt) && kind != c_ReloadBlob) {
				return false;
			}
			bool success = false;
			verifyOnly = kind == 'V';
			s_Repair.type = verifyOnly ? "verify" : kind == c_ReloadBlob ? "rebuild" : "patch";
			if (!verifyOnly && !rebuilt && !digestReceived) {
				DumpActorsForCorrection();
			}
			if (kind == c_ReloadBlob) {
				if (s_Epoch >= c_MaxReloadCount || ++attempts > c_RebuildAttempts || !RebuildGame(payload)) {
					FinishRepair("load-failed");
					return false;
				}
				if (correctionReceived) {
					reason = "verification-failed";
				} else if (digestReceived) {
					reason = "partial-unavailable";
				}
				rebuilt = success = true;
				if (s_Group.logEvents && std::getenv("CCCP_NET_TEST_FAIL_REBUILD")) {
					s_Log << "Lockstep failed rebuild verification" << std::endl;
					if (std::getenv("CCCP_NET_TEST_MALFORMED_REPLY")) {
						// A real scoped delivery with a truncated recovery header.
						if (!links.Send(0, "bad", NetLinks::Channel::Recovery)) {
							return false;
						}
						continue;
					}
					success = false;
				}
			} else if (verifyOnly && !digestReceived && payload.empty()) {
				success = !(s_Group.logEvents && std::getenv("CCCP_NET_TEST_FAIL_CORRECTION"));
			} else if ((kind == 'C' || kind == 'r') && !digestReceived && !rebuilt) {
				uint64_t seed;
				if (!TakeValue(payload, seed) || payload.size() > c_MaxWantedSize || payload.find_first_not_of("0123456789abcdef") != std::string_view::npos) {
					return false;
				}
				std::string digest;
				g_MovableMan.WriteSyncDigest(digest);
				const auto tileCount = GetTileHashes().size();
				tilesOnly = OnlyTiles(payload, tileCount, kind == 'r');
				success = !MakeCorrection(digest, tileCount, payload, seed).empty();
			} else if (!rebuilt && ((!digestReceived && kind == c_DigestBlob) || (digestReceived && (kind == c_ObjectsBlob || kind == c_RemovalsBlob)))) {
				s_ReceivedBlob = std::move(request);
				++s_LastBlobID;
				if (UseReceivedBlob(&tilesOnly)) {
					return false; // Strict reader refused an unsafe copy. Never simulate it.
				}
				if (kind == c_DigestBlob) {
					digestReceived = true;
					if (!transfer.Reply(s_WantedBlobID == s_LastBlobID ? (s_WantedRemovals ? c_RemovalsBlob : 'W') + s_Wanted : "N")) {
						return false;
					}
					continue;
				}
				s_Log << "Lockstep received correction" << std::endl;
				success = s_VerdictBlobID == s_LastBlobID && s_Verdict;
				if (s_Group.logEvents && std::getenv("CCCP_NET_TEST_FAIL_CORRECTION")) {
					success = false;
				}
			} else {
				return false;
			}
			if (!rebuilt && tilesOnly) {
				s_Repair.type = "tiles";
			}
			correctionReceived = !rebuilt;
			verified = VerificationHash();
			const uint32_t epoch = s_Epoch + rebuilt;
			std::string reply;
			AppendValue(reply, epoch);
			AppendValue(reply, verified);
			if (!transfer.Reply(success ? reply : "N")) {
				return false;
			}
			if (success) {
				s_Match->ExpectResume(rebuilt, epoch);
			}
		}
	}

	s_Repair.reason = verifyOnly ? "reconnect" : rebuilt ? reason : "hash-mismatch";
	FinishRepair();
	if (verifyOnly) {
		s_Log << std::format("Lockstep reconnect verified at update {} hash {:016x}", s_SimUpdate, verified) << std::endl;
		DeterminismCheck("Lockstep reconnect", verified);
		s_Match->Resume(s_MatchID, s_Epoch, s_UnconfirmedLines);
		return true;
	}
	s_Log << std::format("Lockstep live P{} {}", s_LocalPlayer + 1, rebuilt ? "rebuilt" : "verified") << std::endl;
	s_Report.RepairBytes += transfer.Bytes();
	++s_Report.Repairs;
	if (rebuilt) {
		++s_Epoch;
	} else {
		++s_PatchCount;
		if (!tilesOnly) {
			s_LastObjectCorrectionUpdate = s_SimUpdate;
		}
		ForgetRevealedFog();
	}
	s_CorrectionIsWanted = s_ReloadIsForced = false;
	ForgetStateHashes(true);
	DeterminismCheck("Lockstep correction", verified);
	s_Log << std::format("Lockstep resumed: epoch {} update {} hash {:016x}", s_Epoch, s_SimUpdate, verified) << std::endl;
	s_Log << std::format("Lockstep recovery heartbeats: {}", links.Heartbeats() - heartbeats) << std::endl;
	s_Match->Resume(s_MatchID, s_Epoch, s_UnconfirmedLines);
	CloseEvidenceCapture();
	return true;
}

bool NetLockstep::CorrectOtherMachine() {
	auto correctionStart = Clock::now();
	s_Repair = {correctionStart, s_SimUpdate, s_ReloadIsForced ? "rebuild" : "patch", "hash-mismatch"};
	bool matching = false;

	// The other machine can only be corrected once it gets to this update, which takes all of this machine's input before it, so that is seen to first.
	auto lastProgressLog = correctionStart;
	while (s_RemoteAckedThrough < s_LocalCompleteThrough) {
		if (s_PeerIsGone || Clock::now() - correctionStart > std::chrono::seconds(c_CorrectionTimeoutS)) {
			return false;
		}
		if (IsTimeToLogProgress(lastProgressLog)) {
			s_Log << std::format("Lockstep: still sending {} this machine's input through update {} before matching the games, confirmed through {}.", s_PeerName, s_LocalCompleteThrough, s_RemoteAckedThrough) << std::endl;
		}
		SendState();
		NetSocket::WaitToReceive(s_Socket, c_ResendIntervalMS);
		Receive();
	}
	DumpActorsForCorrection();

	// The other machine answers each thing it is sent, with which objects it wants or with how it went.
	auto waitForAnswer = [&correctionStart]() {
		// Sending what is answered can take long over a slow connection, so the wait for the answer goes from when that is done.
		auto answerStart = Clock::now();
		auto lastProgressLog = answerStart;
		while (s_WantedBlobID != s_LastBlobID && s_VerdictBlobID != s_LastBlobID) {
			if (IsTimeToLogProgress(lastProgressLog)) {
				s_Log << std::format("Lockstep: still waiting for {}'s answer, {:.0f} s into matching the games.", s_PeerName, SecondsSince(correctionStart)) << std::endl;
			}
			if (s_PeerIsGone || Clock::now() - answerStart > std::chrono::seconds(c_CorrectionTimeoutS)) {
				return false;
			}
			NetSocket::WaitToReceive(s_Socket, 2);
			Receive();
		}
		return true;
	};

	const bool held = s_SimUpdate - s_LastObjectCorrectionUpdate < c_ObjectCorrectionHoldUpdates;
	bool tilesOnly = false;
	std::string_view reason = "forced";
	if (!s_ReloadIsForced) {
		// First the other machine gets to find out which of its objects aren't as this machine has them, and to recreate just those from this machine's copies of them.
		std::string digest;
		size_t tileCount;
		const auto digestBlob = MakeDigest(digest, tileCount);
		if (!SendBlob(digestBlob) || !waitForAnswer()) {
			return false;
		}
		tilesOnly = s_WantedBlobID == s_LastBlobID && OnlyTiles(s_Wanted, tileCount, s_WantedRemovals);
		reason = s_WantedBlobID != s_LastBlobID ? "digest-refused" : held && !tilesOnly ? "repeated-object-mismatch" : "copy-failed";
		if (s_WantedBlobID == s_LastBlobID && (!held || tilesOnly)) {
			size_t encodedTiles = 0;
			s_Repair.type = tilesOnly ? "tiles" : "patch";
			const auto correction = MakeCorrection(digest, tileCount, s_Wanted, s_LocalRandom(), &encodedTiles);
			if (!correction.empty()) {
				if (!SendBlob(correction)) {
					return false;
				}
				s_Log << std::format("Lockstep live P1 tiles {} sent to P2", encodedTiles) << std::endl;
				if (!waitForAnswer()) {
					return false;
				}
				reason = "verification-failed";
				matching = s_VerdictBlobID == s_LastBlobID && s_Verdict;
				// A host that carries on as if the copy had taken, rather than rebuilding both games.
				matching = matching || s_Attack == "copy-then-play";
			}
		}
	}

	if (matching) {
		FinishRepair();
		if (!tilesOnly) {
			s_LastObjectCorrectionUpdate = s_SimUpdate;
		}
		s_Log << "Lockstep live P1 verified" << std::endl;
		++s_PatchCount;
		++s_Report.Repairs;
		s_CorrectionIsWanted = false;
		s_CorrectionUpdate = 0;
		ForgetStateHashes();
		ForgetRevealedFog();
		// The traces of the two machines can't match up to here, so this marks where they are to match from again.
		DeterminismCheck("Lockstep correction", s_LastBlobID);
		s_Log << std::format("Lockstep: recreated the objects that the other player had differently at update {}, in {:.0f} ms.", s_SimUpdate, std::chrono::duration<double, std::milli>(Clock::now() - correctionStart).count()) << std::endl;
		return true;
	}

	// The other machine doesn't have the same objects anymore, so both machines get their game rebuilt from this one's.
	long long correctedUpdate = s_SimUpdate;
	s_Repair.type = "rebuild";
	s_Repair.reason = reason;
	std::string reload;
	const auto packed = SaveRebuild(reload);
	if (packed.empty() || !SendBlob(reload)) {
		FinishRepair(packed.empty() ? "save-failed" : "transfer-failed");
		return false;
	}
	if (!RebuildGame(packed)) {
		FinishRepair("load-failed");
		return false;
	}
	s_Log << std::format("Lockstep: rebuilt both games from this one at update {}, in {:.0f} ms.", correctedUpdate, std::chrono::duration<double, std::milli>(Clock::now() - correctionStart).count()) << std::endl;
	return true;
}

bool NetLockstep::UseReceivedBlob(bool* tilesOnly) {
	std::string_view blob = s_ReceivedBlob;
	char kind = 0;
	long long simUpdate = 0;
	// What arrived is for the start of one simulation update, which the host keeps this machine from getting past, though it can arrive before this machine gets there.
	if (!TakeValue(blob, kind) || !TakeValue(blob, simUpdate) || simUpdate != s_SimUpdate) {
		return false;
	}

	s_Repair.update = simUpdate;
	if (kind == c_ReloadBlob) {
		s_Repair.type = "rebuild";
		DumpActorsForCorrection();
		std::string packed(blob);
		s_ReceivedBlob.clear();
		if (!RebuildGame(packed)) {
			FinishRepair("load-failed");
			s_Desynced = true;
			EndGame("The two games stopped matching.", "desync");
		} else {
			s_Log << "Lockstep: rebuilt this game from the host's." << std::endl;
		}
		return true;
	}

	if (kind == c_DigestBlob || kind == c_ObjectsBlob || kind == c_RemovalsBlob) {
		Fuzzing::SaveSeed(kind == c_DigestBlob ? "digest" : "objects", blob);
	}
	if (kind == c_DigestBlob) {
		// The host is told which of its objects this machine doesn't have the way it does, or that there is no matching it by recreating objects.
		DumpActorsForCorrection();
		uint32_t digestSize = 0;
		bool readable = TakeValue(blob, digestSize) && digestSize <= blob.size();
		s_SyncDigest = readable ? std::string(blob.substr(0, digestSize)) : "";
		std::vector<bool> wanted;
		std::vector<bool> wantedObjects;
		if (readable) {
			bool matchable = g_MovableMan.FindSyncDifferences(s_SyncDigest, wantedObjects, s_WantedRemovals);
			// Too far apart to match, the Actors that only this machine has are what is known to differ.
			DumpSyncTexts(matchable ? MovableMan::GetWantedUniqueIDs(s_SyncDigest, wantedObjects) : g_MovableMan.GetActorsNotIn(s_SyncDigest));
			readable = matchable;
		}
		if (readable) {
			// The tiles go first, since the host knows how many of those there are, and so where the objects start.
			blob.remove_prefix(digestSize);
			const auto layout = TerrainSync::Layout(RecoveryLayers());
			readable = blob.starts_with(layout);
			if (readable) {
				blob.remove_prefix(layout.size());
			}
			for (uint64_t ownTileHash: GetTileHashes()) {
				uint64_t hostTileHash = 0;
				readable = readable && TakeValue(blob, hostTileHash);
				wanted.push_back(hostTileHash != ownTileHash);
			}
			uint64_t hostGoldHash = 0;
			// Fog that only one machine has would put the tiles after it out of step, so both have to have as many.
			readable = readable && TakeValue(blob, hostGoldHash) && blob.empty();
			// Recreating objects leaves the Activity as it is, so it would only desync again, as Wave Defense did in alpha 21.
			if (readable && hostGoldHash != GetGoldHash()) {
				s_Log << "Lockstep: the gold differs from the host's, which recreating objects doesn't set." << std::endl;
				readable = false;
			}
			wanted.insert(wanted.end(), wantedObjects.begin(), wantedObjects.end());
		}
		s_ReceivedBlob.clear();
		// The host treats omitted trailing entries as unchanged.
		while (!wanted.empty() && !wanted.back()) {
			wanted.pop_back();
		}
		if (readable && wanted.size() <= c_MaxWantedSize * 4) {
			s_Wanted.clear();
			for (size_t i = 0; i < wanted.size(); i += 4) {
				int bits = 0;
				for (size_t bit = 0; bit < 4 && i + bit < wanted.size(); ++bit) {
					bits |= static_cast<int>(wanted[i + bit]) << bit;
				}
				s_Wanted += "0123456789abcdef"[bits];
			}
			s_WantedBlobID = s_LastBlobID;
		} else {
			s_Log << "Lockstep: this game is too far from the host's at update " << s_SimUpdate << " to be matched by recreating objects." << std::endl;
			s_VerdictBlobID = s_LastBlobID;
			s_Verdict = false;
		}
		return false;
	}

	bool matching = false;
	int recreatedCount = 0;
	int removedCount = 0;
	uint32_t tileCount = 0;
	std::string changedObjects;
	uint32_t objectsSize = 0;
	uint64_t seed = 0;
	uint32_t uniqueIDCounterCount = 0;
	std::vector<int64_t> uniqueIDCounters;
	uint64_t hostStateHash = 0;
	bool readable = (kind == c_ObjectsBlob || kind == c_RemovalsBlob) && TakeValue(blob, seed) && TakeValue(blob, uniqueIDCounterCount) && uniqueIDCounterCount <= 1024;
	for (uint32_t i = 0; readable && i < uniqueIDCounterCount; ++i) {
		readable = TakeValue(blob, uniqueIDCounters.emplace_back());
	}
	if (readable && TakeValue(blob, hostStateHash) && TakeValue(blob, objectsSize) && objectsSize <= blob.size()) {
		// The objects that get recreated get new unique IDs, which have to come out the same as they did on the host.
		MovableObject::SetUniqueIDCounters(uniqueIDCounters);
		SeedSimRandomGenerators(seed);
		std::string refusal;
		bool applied = g_MovableMan.ApplySyncObjects(s_SyncDigest, blob.substr(0, objectsSize), recreatedCount, removedCount, changedObjects, refusal);
		// An MO whose copy couldn't be read can be left half read in its place, which the game can't go on with.
		if (!refusal.empty()) {
			s_ReceivedBlob.clear();
			s_Log << std::format("Lockstep: recreating objects from the host's at update {}: {}.", s_SimUpdate, changedObjects) << std::endl;
			s_Desynced = true;
			FinishRepair("invalid-object");
			EndGame("The host sent an object that couldn't be read.", "desync");
			return true;
		}
		if (applied && TerrainSync::Apply(RecoveryLayers(), blob.substr(objectsSize), tileCount)) {
			g_SceneMan.GetScene()->RefreshSyncedTerrain();
			matching = VerificationHash() == hostStateHash;
		}
	}
	s_ReceivedBlob.clear();
	s_VerdictBlobID = s_LastBlobID;
	s_Verdict = matching;
	const bool tileRepair = tileCount && !recreatedCount && !removedCount && kind != c_RemovalsBlob;
	if (tilesOnly) {
		*tilesOnly = tileRepair;
	}
	s_Log << std::format("Lockstep live P{} tiles {} {}", s_LocalPlayer + 1, tileCount, !matching ? "failed" : s_Match ? "received" : "verified") << std::endl;
	if (matching) {
		if (!s_Match) {
			s_Repair.type = tileRepair ? "tiles" : "patch";
			s_Repair.reason = "hash-mismatch";
			FinishRepair();
			++s_PatchCount;
			++s_Report.Repairs;
			s_CorrectionIsWanted = false;
			ForgetStateHashes(true);
			ForgetRevealedFog();
			DeterminismCheck("Lockstep correction", s_LastBlobID);
		}
		s_Log << std::format("Lockstep: recreated {} objects from the host's, removed {} and copied {} tiles of terrain and fog at update {}: {}.", recreatedCount, removedCount, tileCount, s_SimUpdate, changedObjects) << std::endl;
	} else {
		s_Log << std::format("Lockstep: recreating {} objects from the host's and removing {} at update {} didn't get the games matching: {}.", recreatedCount, removedCount, s_SimUpdate, changedObjects) << std::endl;
	}
	return false;
}

bool NetLockstep::RebuildGame(std::string_view packed) {
	int epoch = s_Epoch + 1;
	// Only the layers this machine's scene has are taken, at the sizes it has them, so the host's game can't make this machine allocate more than that.
	std::vector<RebuildPacket::Layer> expected;
	if (const Scene* scene = g_SceneMan.GetScene()) {
		for (const SceneLayerInfo& info: scene->GetCopiedSceneLayerBitmaps()) {
			expected.push_back({info.name, info.bitmap->w, info.bitmap->h, {}});
		}
	}
	std::string gameText;
	std::vector<RebuildPacket::Layer> layers;
	std::string failure = "it didn't unpack";
	bool unpacked = RebuildPacket::Unpack(packed, expected, c_MaxRebuildTextSize, gameText, layers);
	if (unpacked) {
		Fuzzing::SaveSeed("rebuild", gameText);
	}
	// Everything that the simulation goes by and that isn't in the save has to end up the same on both machines: how much time has passed, which unique IDs get handed out next, and the random numbers.
	// Each rebuild hands out unique IDs from a range of its own, so that none of them can be one that an object from before still has.
	static_assert((int64_t(c_MaxReloadCount) + 1) << 32 < int64_t(1) << MovableObject::c_UniqueIDCountBits, "The last rebuild has to have unique IDs left to hand out.");
	// A group drains the same committed frames before loading. Preserve its
	// common clock so that replay ticks and queued inputs never change numbers.
	if (!s_Match) {
		g_TimerMan.ResetTime();
	}
	MovableObject::SetUniqueIDCounters(std::vector<int64_t>(MovableObject::GetUniqueIDCounters().size(), static_cast<int64_t>(epoch) << 32));
	SeedSimRandomGenerators(static_cast<uint64_t>(epoch));
	// Loading sends nothing. The other machine may be done with it first, and in the new count of updates.
	StartKeepAlive(epoch);
	bool loaded = unpacked && g_ActivityMan.LaunchGameFromMemory(c_ReloadSaveName, gameText, RebuildPacket::ToSceneLayers(std::move(layers)), true, failure);
	if (loaded) {
		g_SceneMan.GetScene()->RefreshSyncedTerrain();
		const auto terrain = TerrainSync::Measure(TerrainLayers());
		s_Log << std::format("Lockstep rebuilt terrain: material {:016x} foreground {:016x} background {:016x}", terrain[0].hash, terrain[1].hash, terrain[2].hash) << std::endl;
	}
	StopKeepAlive();
	if (!loaded) {
		s_Log << std::format("Lockstep: couldn't read the host's game: {}.", failure) << std::endl;
	}
	if (s_Match) {
		if (loaded && s_Group.logEvents) {
			LogTestCPUs();
		}
		return loaded;
	}
	StartEpoch(epoch);
	if (loaded) {
		s_RebuildVerification = std::format("{} rebuild {:016x}\n", epoch, VerificationHash());
	}
	DeterminismCheck("Lockstep correction", epoch);
	return loaded;
}

bool NetLockstep::SendBlob(const std::string& blob) {
	++s_LastBlobID;
	if (!s_AligningPair) {
		s_Report.RepairBytes += static_cast<long long>(blob.size());
	}
	s_Blob = blob;
	size_t partCount = (s_Blob.size() + c_BlobPartSize - 1) / c_BlobPartSize;
	s_BlobPartsDone.assign(partCount, false);
	s_BlobPartsLeft = partCount;
	std::vector<Clock::time_point> partLastSent(partCount);
	std::vector<int> partSendCount(partCount); //!< How many times each part was sent, or -1 once it was confirmed and timed.

	// The parts go out evenly and a few at a time, since most of a lot sent at once gets thrown away on the way or by the other machine.
	double partsPerSecond = c_FirstBlobPartsPerSecond;
	double partsToSend = 0.0;
	bool partsWereLost = false;
	size_t confirmedAtRateStart = 0;
	auto sendStart = Clock::now();
	auto lastProgressLog = sendStart;
	auto lastSend = sendStart;
	auto rateStart = sendStart;
	auto lastConfirmation = sendStart;
	size_t confirmedBefore = 0;
	double roundTripMS = 0.0;
	while (s_BlobPartsLeft > 0) {
		if (IsTimeToLogProgress(lastProgressLog)) {
			s_Log << std::format("Lockstep: still sending {} KB to {}, {} of {} parts confirmed after {:.0f} s.", s_Blob.size() / 1024, s_PeerName, partCount - s_BlobPartsLeft, partCount, SecondsSince(sendStart)) << std::endl;
		}
		auto now = Clock::now();
		size_t confirmed = partCount - s_BlobPartsLeft;
		if (confirmed != confirmedBefore) {
			confirmedBefore = confirmed;
			lastConfirmation = now;
			for (size_t part = 0; part < partCount; ++part) {
				// Only a part that was sent once tells how long the round trip takes, since it can't be told which sending the confirmation of another is for.
				if (s_BlobPartsDone[part] && partSendCount[part] == 1) {
					double sampleMS = std::chrono::duration<double, std::milli>(now - partLastSent[part]).count();
					roundTripMS = roundTripMS > 0.0 ? roundTripMS * 0.875 + sampleMS * 0.125 : sampleMS;
					partSendCount[part] = -1;
				}
			}
		}
		// A slow connection can take a long while, which is fine for as long as parts keep getting through.
		if (s_PeerIsGone || now - lastConfirmation > std::chrono::seconds(s_AligningPair ? c_WaitTimeoutS : c_SilenceTimeoutS)) {
			return false;
		}
		// A part is sent again when the other machine has had the time to confirm it and hasn't. What is sent can wait along the way, which makes the round trip longer than the pings from before.
		double pingMS = s_PingSamplesMS.empty() ? 50.0 : *std::max_element(s_PingSamplesMS.begin(), s_PingSamplesMS.end());
		auto resendAfter = std::chrono::milliseconds(static_cast<int>(std::max(pingMS, roundTripMS) * 2.0) + 50);
		// Once what was sent has had the time to be confirmed, the pace goes up if none of it had to be sent again, or down to a little over how much got through if some did. Over, so that parts lost along the way to no fault of the pace don't slow it down each time.
		if (now - rateStart > resendAfter) {
			double confirmedPerSecond = static_cast<double>(confirmed - confirmedAtRateStart) / std::chrono::duration<double>(now - rateStart).count();
			partsPerSecond = std::clamp(partsWereLost ? confirmedPerSecond * 1.25 : partsPerSecond * 2.0, c_MinBlobPartsPerSecond, c_MaxBlobPartsPerSecond);
			partsWereLost = false;
			confirmedAtRateStart = confirmed;
			rateStart = now;
		}
		partsToSend = std::min(partsToSend + partsPerSecond * std::chrono::duration<double>(now - lastSend).count(), c_MaxBlobBurst);
		lastSend = now;
		for (size_t part = 0; part < partCount && partsToSend >= 1.0; ++part) {
			if (!s_BlobPartsDone[part] && now - partLastSent[part] > resendAfter) {
				partsWereLost = partsWereLost || partLastSent[part] != Clock::time_point{};
				SendToPeer(std::format("S {} {} {} {} {}\n", s_LastBlobID, part, s_MatchID, s_Epoch, s_Blob.size()) + s_Blob.substr(part * c_BlobPartSize, c_BlobPartSize));
				partLastSent[part] = now;
				++partSendCount[part];
				partsToSend -= 1.0;
			}
		}
		NetSocket::WaitToReceive(s_Socket, 1);
		Receive();
	}
	s_Blob.clear();
	return true;
}

void NetLockstep::HandleBlobPart(const std::string& text) {
	size_t headerEnd = text.find('\n');
	std::istringstream header(text.substr(0, headerEnd));
	char kind = 0;
	int blobID = -1;
	long long part = -1;
	uint64_t match{};
	int epoch{};
	header >> kind >> blobID >> part >> match >> epoch;
	// A completed rebuild may still owe its last ACK in the previous epoch.
	const bool retry = kind == 'S' && s_LocalPlayer && blobID == s_LastBlobID && epoch == s_Epoch - 1;
	if (header.fail() || part < 0 || match != s_MatchID || (epoch != s_Epoch && !retry)) {
		return;
	}

	if (kind == 'K') {
		// The other machine has this part.
		if (s_LocalPlayer == 0 && blobID == s_LastBlobID && static_cast<size_t>(part) < s_BlobPartsDone.size() && !s_BlobPartsDone[part]) {
			s_BlobPartsDone[part] = true;
			--s_BlobPartsLeft;
		}
		return;
	}
	if (s_LocalPlayer == 0 || headerEnd == std::string::npos) {
		return;
	}
	if (blobID <= s_LastBlobID) {
		// This machine already has all of this, but its confirmation of this part got lost.
		SendToPeer(std::format("K {} {} {} {}\n", blobID, part, s_MatchID, epoch));
		return;
	}
	size_t blobSize = 0;
	header >> blobSize;
	std::string_view data = std::string_view(text).substr(headerEnd + 1);
	size_t partCount = (blobSize + c_BlobPartSize - 1) / c_BlobPartSize;
	size_t partStart = static_cast<size_t>(part) * c_BlobPartSize;
	// The other machine is not to be trusted with how much memory gets used, or with where in it things get put.
	if (header.fail() || blobSize == 0 || blobSize > c_MaxBlobSize || static_cast<size_t>(part) >= partCount || data.size() != std::min(c_BlobPartSize, blobSize - partStart)) {
		return;
	}

	if (s_AligningPair && (blobID != s_LastBlobID + 1 || !s_ReceivedBlob.empty())) {
		return;
	}
	if (blobID != s_IncomingBlobID || s_Blob.size() != blobSize) {
		if (!s_AligningPair && s_Repair.start == Clock::time_point{}) {
			s_Repair = {Clock::now(), s_SimUpdate};
		}
		s_IncomingBlobID = blobID;
		s_Blob.assign(blobSize, '\0');
		s_BlobPartsDone.assign(partCount, false);
		s_BlobPartsLeft = partCount;
	}
	if (!s_BlobPartsDone[part]) {
		s_Blob.replace(partStart, data.size(), data);
		s_BlobPartsDone[part] = true;
		--s_BlobPartsLeft;
	}
	SendToPeer(std::format("K {} {} {} {}\n", blobID, part, s_MatchID, epoch));

	if (s_BlobPartsLeft == 0) {
		s_LastBlobID = blobID;
		s_ReceivedBlob = std::move(s_Blob);
		if (!s_AligningPair) {
			s_Report.RepairBytes += static_cast<long long>(s_ReceivedBlob.size());
			if (!UnpackCorrection(s_ReceivedBlob)) {
				s_ReceivedBlob.clear();
				s_VerdictBlobID = s_LastBlobID;
				s_Verdict = false;
			}
		}
		s_Blob.clear();
		s_BlobPartsDone.clear();
	}
}

void NetLockstep::CompareStateHashes(long long simUpdate) {
	std::map<long long, uint64_t>& localHashes = s_StateHashes[s_LocalPlayer];
	std::map<long long, uint64_t>& remoteHashes = s_StateHashes[1 - s_LocalPlayer];
	// Only acknowledge a contiguous run. A later matching update cannot
	// stand in for a missed terrain or fog slice.
	while (simUpdate == s_LastComparedHashUpdate + 1) {
		auto localHash = localHashes.find(simUpdate);
		auto remoteHash = remoteHashes.find(simUpdate);
		if (localHash == localHashes.end() || remoteHash == remoteHashes.end()) {
			return;
		}
		if (localHash->second == remoteHash->second) {
			++s_MatchedHashCount;
		} else if (!s_Desynced && !s_CorrectionIsWanted) {
			OpenEvidenceCapture();
			s_Log << std::format("Lockstep: DESYNC! The machines stopped matching by update {}. This one has {:016x} ({}), the other one has {:016x}.", simUpdate, localHash->second, DescribeStateHashParts(s_StateHashParts[simUpdate], simUpdate), remoteHash->second) << std::endl;
			// The hash is taken as an update starts, so the state stopped matching during the update before. Its checkpoints tell at which step, and the Actors as they were at the hash tell which of them differed.
			if (!DeterminismChecker::WriteHistory(s_DetailLog, simUpdate - 1, std::format("Lockstep checkpoint at update {}: ", simUpdate - 1))) {
				s_DetailLog << std::format("Lockstep: the checkpoints of update {} are no longer kept.\n", simUpdate - 1);
			}
			const std::vector<MovableMan::ActorDumpValues>& actors = s_StateHashParts[simUpdate].Actors;
			s_DetailLog << std::format("Lockstep dump at update {}: {} actors.\n", simUpdate, actors.size());
			for (const MovableMan::ActorDumpValues& actor: actors) {
				s_DetailLog << "Lockstep actor: " << MovableMan::FormatDumpLine(actor) << "\n";
			}
			s_DetailLog.flush();
			s_CorrectionIsWanted = true;
			++s_Report.Desyncs;
		}
		s_LastComparedHashUpdate = simUpdate;
		localHashes.erase(localHash);
		remoteHashes.erase(remoteHash);
		s_StateHashParts.erase(simUpdate);
		++simUpdate;
	}
}
