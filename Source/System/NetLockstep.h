#pragma once

#include "NetRules.h"
#include "SDL3/SDL_events.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct sockaddr_in;

namespace RTE {

	class NetLinks;
	class NetRoster;
	class GameActivity;

	/// Runs a local simulation using only committed player input. The original two-seat
	/// protocol remains available for pair corrections and the existing menu.
	class NetLockstep {

	public:
		/// Sets this machine to wait for the other one to connect, and play as player one.
		/// @param port The port to listen on.
		static void SetHostPort(const std::string& port) { s_HostPort = port; }

		/// Sets this machine to connect to a hosting machine, and play as player two.
		/// @param address The address and port of the host, as "address:port".
		static void SetJoinAddress(const std::string& address) { s_JoinAddress = address; }

		/// Test-only command line. Teams and slots are zero based, unused slots have team -1.
		static void SetTestRoster(const Teams& teams, int slot);
		static void SetUpTestPlayers(GameActivity& activity);
		/// UI automation only. Exercise receipt checks with requests the menu refuses to send.
		static void TestGuestRequests();
		static size_t MaxWireBytes();
		static bool IsParticipating(int slot);
		/// The name to show above this player's actor, or null if no label should be drawn.
		static const std::string* GetRemotePlayerName(int slot);
		static bool CheckRemotePlayerNames();
		static bool CheckWaitInput();
		static bool CheckCorrectionPackets();

		/// Sets how many simulation updates this machine's input is held back for, instead of having it adapt to the connection as it goes.
		/// @param inputDelay The number of simulation updates.
		static void SetInputDelay(long long inputDelay) {
			s_InputDelay = std::clamp(inputDelay, 1LL, c_MaxInputDelay);
			s_InputDelayIsFixed = true;
		}

		/// Sets how long everything this machine sends is held back for, to try out how a slower connection plays.
		/// @param latencyMS The time to hold it back for, in milliseconds. A ping is twice this, when both machines are set to it.
		static void SetArtificialLatency(int latencyMS) { s_ArtificialLatencyMS = std::max(0, latencyMS); }

		/// Sets how much of what this machine sends is thrown away, to try out how a worse connection plays.
		/// @param lossPercent How many of each hundred messages to throw away.
		static void SetArtificialLoss(int lossPercent) { s_ArtificialLossPercent = std::clamp(lossPercent, 0, 90); }

		/// Sets how much this machine can have come in before it takes it, to try out how a machine that keeps less of it plays.
		/// @param bytes How many bytes it can keep.
		static void SetReceiveBuffer(int bytes) { s_ReceiveBufferBytes = std::max(0, bytes); }

		/// Sets how much this machine can send each second, to try out how a slower connection plays. What it can't send yet waits, as at a router, and what doesn't fit there is thrown away.
		/// @param kilobytesPerSecond How many kilobytes it can send each second, or 0 for as many as it likes.
		static void SetArtificialBandwidth(int kilobytesPerSecond) { s_ArtificialBandwidthKBps = std::max(0, kilobytesPerSecond); }

		/// Sets how much longer than the artificial latency each message this machine sends can be held back for, at random, to try out how a connection that wobbles plays. Messages can then overtake each other.
		/// @param jitterMS The most extra time to hold a message back for, in milliseconds.
		static void SetArtificialJitter(int jitterMS) { s_ArtificialJitterMS = std::max(0, jitterMS); }

		/// Sets a hitch: once a second, this machine stalls for a while, as a machine does that has more to do now and then than the other.
		/// @param hitchMS How long each stall lasts, in milliseconds.
		static void SetArtificialHitch(int hitchMS) { s_ArtificialHitchMS = std::max(0, hitchMS); }

		/// Makes this machine slow: every update takes this much longer, as on a machine that can't keep up.
		/// @param slowMS How much longer each update takes, in milliseconds.
		static void SetArtificialSlowness(int slowMS) { s_ArtificialSlowMS = std::max(0, slowMS); }

		/// Sets a lag spike: for a while, everything this machine sends is held back for longer, to try out how the input delay copes with one.
		/// @param fromUpdate The simulation update the spike starts at.
		/// @param extraMS How much longer everything is held back for during the spike, in milliseconds.
		/// @param seconds How long the spike lasts, in seconds.
		static void SetArtificialSpike(long long fromUpdate, int extraMS, int seconds) {
			s_SpikeFromUpdate = fromUpdate;
			s_SpikeExtraMS = std::max(0, extraMS);
			s_SpikeSeconds = std::max(0, seconds);
		}

		/// Sets the host to rebuild both machines from its own game at a simulation update, once, as it does when the other machine can't be corrected with less. This is for testing that.
		/// @param simUpdate The simulation update to do it at.
		static void SetForcedResyncUpdate(long long simUpdate) { s_ForcedResyncUpdate = simUpdate; }

		/// Sets this machine to throw its simulation off at a simulation update, once, so that the machines stop matching. This is for testing what happens then.
		/// @param simUpdate The simulation update to do it at.
		static void SetForcedDesyncUpdate(long long simUpdate) { s_ForcedDesyncUpdate = simUpdate; }

		/// Sets this machine to change some of the second team's fog at a simulation update, once, as the only difference between the machines. This is for testing that the state hash and the correction cover fog.
		/// @param simUpdate The simulation update to do it at.
		static void SetForcedFogDesyncUpdate(long long simUpdate) { s_ForcedFogDesyncUpdate = simUpdate; }

		/// Sets this machine to change the first team's gold at a simulation update, once, along with throwing its simulation off, so that the machines stop matching in a way that recreating objects can't mend. This is for testing that the correction rebuilds then.
		/// @param simUpdate The simulation update to do it at.
		static void SetForcedGoldDesyncUpdate(long long simUpdate) { s_ForcedGoldDesyncUpdate = simUpdate; }

		/// Sets the host to put an attack into what it sends the other machine when it corrects it, as a modified game could. This is for testing that the other machine stops it.
		/// @param kind Which attack: rebuild-class-name, copy-script-path, copy-include, copy-script-not-lua, copy-script-value or copy-huge-rotation.
		static void SetAttack(const std::string& kind) { s_Attack = kind; }

		/// Keeps this machine from reporting its matches' numbers to the lobby server, which test runs do so as not to report to the public one.
		static void SetStatsDisabled() { s_StatsDisabled = true; }
		static bool StatsDisabled() { return s_StatsDisabled; }
		static bool CheckEvidenceOptOut();

		/// Makes the connection that was asked for with SetHostPort or SetJoinAddress, if any. This doesn't return until the other machine is there.
		static void Connect();

		/// Gets whether the simulation is running in lockstep with another machine.
		/// @return Whether lockstep is on.
		static bool IsActive() { return s_Active; }

		/// Gets whether a lockstep game is under way, past the wait for the other machine to load.
		/// @return Whether the game is being played.
		static bool IsPlaying();

		/// Takes how long this machine waited for the other one's input since this was last called, and, once, the time before the game got going. The clock doesn't make that time up, since the waits are what keep the two machines in step. Supposed to be called every frame.
		/// @return The time waited, in seconds.
		static double TakeWaitedSeconds();

		/// Gets how long this machine waited for the other one's input in the latest update.
		/// @return The time waited, in seconds.
		static double GetLastUpdateWaitSeconds();

		/// Gets whether the two machines were found to have diverged.
		/// @return Whether the simulation states stopped matching.
		static bool HasDesynced() { return s_Desynced; }

		/// Gets which player this machine is.
		/// @return The player.
		static int GetLocalPlayer() { return s_LocalPlayer; }

		/// Gets how many simulation updates have begun. The local input of the next one is the first that is still pending.
		/// @return The number of simulation updates begun.
		static long long GetSimUpdate();

		/// Gets this machine's player's input lines that the simulation hasn't got to yet, because of the input delay. For showing the player what their input does without that delay.
		/// @return The lines of each simulation update that is yet to apply some, in the order they will. What came in since the last update is the last entry. Empty when lockstep isn't active.
		static std::vector<std::vector<std::string>> GetPendingLocalLines();

		/// Coalesce queued device events. Keep them pending if the target tick is already complete.
		static std::vector<std::string> SampleLines(std::vector<std::string>& pending, bool hold);

		/// Lays out pending input one entry per simulation update, with an empty one for each update that got no input.
		/// @param inputLines The lines still to be applied, by the update they go to.
		/// @param firstUpdate The first update still to be applied.
		/// @param currentUpdate The earliest update what came in since the last update can go to.
		/// @param currentLines What came in since the last update, which goes after all of the others.
		/// @return The lines of each update from firstUpdate on, with currentLines last.
		static std::vector<std::vector<std::string>> LayOutPendingLines(const std::map<long long, std::vector<std::string>>& inputLines, long long firstUpdate, long long currentUpdate, const std::vector<std::string>& currentLines);

		/// Gets the mouse movement of this machine's player that the simulation hasn't got to yet, because of the input delay. For showing the player where they are aiming without that delay.
		/// @return How far the mouse moved, summed up for each simulation update that is yet to apply some, in the order they will.
		static std::vector<std::pair<float, float>> GetPendingLocalMouseMotion();

		/// Gets where two of this machine's player's gamepad axes moved to that the simulation hasn't got to yet, because of the input delay. For showing the player where they are aiming without that delay.
		/// @param joystick The gamepad's joystick ID.
		/// @param axisX The gamepad axis for x, or -1 for none.
		/// @param axisY The gamepad axis for y, or -1 for none.
		/// @return For each simulation update that is yet to apply some, in the order they will, where each axis ends up in it from -32768 to 32767, or nothing for one it doesn't move.
		static std::vector<std::pair<std::optional<int>, std::optional<int>>> GetPendingLocalStickMotion(SDL_JoystickID joystick, int axisX, int axisY);

		/// Gets whether the players' control schemes are the ones set up for a game in lockstep, in which each player's input arrives on a made up device of their own.
		/// @return Whether they are.
		static bool HasTakenOverControlSchemes();

		/// Gets the ID of the made up mouse, keyboard and gamepad that a player's input arrives on. It is the same on both machines.
		/// @param player The player.
		/// @return The device ID.
		static Uint32 GetPlayerDeviceID(int player) { return c_VirtualDeviceBase + player; }

		/// Gets a line about how the connection is doing, to show to the player.
		/// @return The ping and the input delay, as text.
		static std::string GetStatusText();

		static constexpr size_t c_ChatMaxLength = 80; //!< Maximum number of characters per lobby or match message.
		static constexpr size_t c_ChatHistory = 64; //!< Messages retained locally in each lobby or match.

		/// Keep fractional wheel movement until it adds up to a complete step.
		static int ChatWheelSteps(float delta, float& remainder);

		/// Gets what is left of a chat line when everything but printable ASCII and the 76 Russian, Ukrainian and Belarusian letters (as UTF-8) is dropped and the rest is cut to 80 characters.
		static std::string CleanChatText(std::string_view text);

		/// Replaces each chat letter with the one font slot it is drawn from.
		static std::string ChatToFontSlots(std::string_view text);

		/// How many rows fit between the session overlay and status bar, including the draft.
		static void SetChatRowLimit(int rows);

		/// Gets the chat lines to draw, top to bottom.
		static std::vector<std::string> GetChatLines();

		/// Takes an input event from this machine's devices away from UInputMan, to hand it back at the simulation update that both machines apply it in.
		/// @param inputEvent The input event.
		/// @return Whether the event was taken, and so shouldn't be handled now.
		static bool CaptureLocalInput(const SDL_Event& inputEvent);

		/// Sends a line from this machine's local buy menu, for its player's buy menu in the simulation: the cart, Buy or Close. A cart replaces one that hasn't been sent yet.
		static void SendBuyMenuLine(std::string line);

		/// Writes a line about the game to the log.
		static void Log(std::string_view message);

		/// Has to be called at the start of each simulation update, before UInputMan updates.
		/// Sends this machine's input, waits for the other machine's input for this update, and applies the input of both.
		static void BeginSimUpdate();

		/// Host only. Excludes a guest from the next uncommitted frame.
		static void DropGuest(int slot, std::string_view reason);

		/// Closes the connection.
		static void Stop();

		/// Takes ownership of every link and the frozen lobby configuration.
		static void StartWhenGameStarts(NetLinks&& links, const NetRoster& roster, int localPlayer, uint64_t matchID);
		static bool CancelLoad(std::string_view reason);

		/// Sets whether the connection handed over for the game that is about to start goes through the game server's relay, which the log tells.
		/// @param relayed Whether it does.
		static void SetRelayed(bool relayed);

		/// Has to be called when a game is started, after the time has been reset and before anything of the game has been made.
		/// Starts playing in lockstep if a connection for it was handed over, and gets what the simulation goes by to start out the same on both machines.
		static void PrepareGameStart();

		/// Gives the players of the machines the same controls, on the made up devices that their input arrives on. The players' own get put back when the connection is closed.
		static void SetUpControlSchemes();

		/// Gets why the last game that was set up in the menus ended, to show to the player.
		/// @return The reason, or nothing if there wasn't one.
		static const std::string& GetLastGameEnding() { return s_LastGameEnding; }

		/// Forgets why the last game ended, once the player has been shown.
		static void ClearLastGameEnding() { s_LastGameEnding.clear(); }

		/// Ends the game for a reason that the player is told: by going back to the menus if it was set up there, and by quitting otherwise.
		/// @param reason The reason.
		/// @param end How the match ended, for the report to the lobby server: finished (played out), left (a player ended it or left), lost (the connection) or desync (the machines couldn't be got matching again).
		/// @param restart Whether the lobby starts the same game again by itself once both players are back in it.
		static void EndGame(const std::string& reason, const char* end = "finished", bool restart = false);

		/// Sets what the other machine's player is called, for telling this machine's player about them.
		static void SetPeerName(const std::string& name);

		/// Sets what keeps the window alive and drawn while this machine waits for the other one, which it does in the middle of a simulation update.
		static void SetWaitCallback(std::function<void()> callback);

		/// Gets whether a player has paused the game. The machines keep taking their turns then, which is how they hear of it being resumed, but the world is to stand still.
		static bool IsPaused();

		/// Gets what to show the player in the middle of the screen: who is being waited for, or that the game is paused. Empty when there is nothing to say.
		static std::string GetOverlayText();

		struct Overlay {
			std::string title;
			std::vector<std::pair<SDL_Scancode, std::string>> buttons;
		};
		static Overlay GetOverlay();
		/// Register the stack of buttons actually drawn and return the local cursor position.
		static SDL_FPoint PlaceButtons(const Overlay& overlay, SDL_Rect bounds, int width, int height);

		/// Takes in one message as if it had arrived from the host, as the joiner, for fuzzing.
		/// @param text The message.
		static void FuzzDatagram(std::string_view text);

		/// Uses one blob as if it had arrived in full from the host for the current simulation update, for fuzzing.
		/// @param kind What kind of blob it is, as its first byte says.
		/// @param payload The rest of it, after the simulation update.
		/// @return Whether the game was rebuilt.
		static bool FuzzBlob(char kind, std::string_view payload);

	private:
		static constexpr long long c_MaxInputDelay = 30; //!< The most simulation updates that input can be held back for.
		static constexpr Uint32 c_VirtualDeviceBase = 1000; //!< The mouse and keyboard ID of the first player. Each player gets a made up device, which is the same on both machines.

		static std::string s_HostPort; //!< The port to host on, if this machine is to host.
		static std::string s_JoinAddress; //!< The address to join, if this machine is to join.
		static long long s_InputDelay; //!< How many simulation updates this machine's input is held back for.
		static bool s_InputDelayIsFixed; //!< Whether the input delay was set, and so isn't adapted to the connection.
		static int s_ArtificialLatencyMS; //!< How long everything this machine sends is held back for, in milliseconds.
		static int s_ArtificialLossPercent; //!< How many of each hundred messages this machine sends are thrown away.
		static int s_ArtificialBandwidthKBps; //!< How many kilobytes this machine can send each second, or 0 for as many as it likes.
		static int s_ArtificialJitterMS; //!< The most extra time each message this machine sends is held back for at random, in milliseconds.
		static int s_ArtificialHitchMS; //!< How long this machine stalls for once a second, in milliseconds.
		static int s_ArtificialSlowMS; //!< How much longer each update takes on this machine, in milliseconds.
		static long long s_SpikeFromUpdate; //!< The simulation update the artificial lag spike starts at, or -1 for none.
		static int s_SpikeExtraMS; //!< How much longer everything this machine sends is held back for during the lag spike, in milliseconds.
		static int s_SpikeSeconds; //!< How long the lag spike lasts, in seconds.
		static int s_ReceiveBufferBytes; //!< How many bytes of what comes in this machine can keep before taking it, or 0 for as many as it keeps by default.
		static bool s_Active; //!< Whether lockstep is on.
		static bool s_Desynced; //!< Whether the simulation states stopped matching.
		static int s_LocalPlayer; //!< Which player this machine is.
		static long long s_ForcedResyncUpdate; //!< The simulation update at which the host rebuilds the machines from its own game for testing, or -1.
		static long long s_ForcedDesyncUpdate; //!< The simulation update at which this machine throws its simulation off for testing, or -1.
		static long long s_ForcedFogDesyncUpdate; //!< The simulation update at which this machine changes some of the second team's fog for testing, or -1.
		static long long s_ForcedGoldDesyncUpdate; //!< The simulation update at which this machine changes the first team's gold for testing, or -1.
		static std::string s_Attack; //!< The attack the host puts into its corrections for testing, or empty.
		static bool s_StatsDisabled; //!< Whether this machine's matches go unreported to the lobby server.
		static std::string s_LastGameEnding; //!< Why the last game that was set up in the menus ended.

		/// Gets whether what this machine sends is held back at all, for the artificial latency, jitter, spike or bandwidth.
		/// @return Whether it is.
		static bool HoldsBackMessages() { return s_ArtificialLatencyMS > 0 || s_ArtificialBandwidthKBps > 0 || s_ArtificialJitterMS > 0 || s_SpikeFromUpdate >= 0; }

		/// Says in the detail log that this machine's input delay changes, and what it went by.
		/// @param newDelay The input delay it changes to, in simulation updates.
		static void LogInputDelayChange(long long newDelay);

		/// Measures how long the connection takes, and fits the input delay of this machine to it. Each machine does this for its own input, without the other having to agree.
		/// @return The line that asks the other machine to answer for the measurement, when it is time for one.
		static std::string AdaptInputDelay();
		static void NoteStall();

		/// Does what a wait for the other machine does each time round, besides receiving: says in the log what it is still waiting on, ends the game when the other machine is gone or this player leaves, and keeps the window alive with a message once the wait is long enough to notice.
		/// @param waitStart When the wait began.
		/// @param lastWaitDraw When the window was last kept alive during the wait. Set to now when it is.
		/// @param lastProgressLog When the log was last told what this machine is waiting on. Set to now when it is.
		/// @return Whether to keep waiting. When not, the game ended or the program is quitting.
		static bool KeepWaiting(std::chrono::steady_clock::time_point waitStart, std::chrono::steady_clock::time_point& lastWaitDraw, std::chrono::steady_clock::time_point& lastProgressLog);

		/// Waits for and installs the host's decision. Pending visual feedback stays separate.
		static bool AwaitLaunch();
		static bool AlignLaunchTerrain();
		static bool AwaitFrame(Tick inputUpdate, std::vector<std::string> lines);

		/// Measures the ping while the two machines wait for each other at the start of a game, sets the first input delay from it, and has both send their first input at about the same moment, so that they start in step.
		/// @return Whether the game goes on. When not, it ended or the program is quitting.
		static bool MeetAtStart();

		/// Sends the other machine everything it may still be missing: the input it hasn't confirmed having, how far this machine has its input, and the latest state hashes.
		/// @param extraLines Lines that only get sent this once, since nothing depends on them getting there.
		static void SendState(const std::string& extraLines = "");

		/// Sends the lobby server this machine's numbers about the match so far, if reports are on and its address was found. Nothing is waited for.
		/// @param isFinal Whether this is the last report, at the end of the match.
		static void SendReport(bool isFinal);

		/// Sends a message to the other machine, after the artificial latency and loss if there are any.
		/// @param text The message.
		static void SendToPeer(const std::string& text);
		static bool QueueDatagram(int socket, const sockaddr_in& endpoint, std::string_view text);

		/// Reads the messages that have arrived from the other machine.
		static void Receive();

		/// Handles one message that arrived from the other machine.
		/// @param text The message.
		static void HandleDatagram(const std::string& text);

		/// Handles a message from the other machine.
		/// @param text The message.
		static void HandleMessage(const std::string& text);

		/// Has the host get the other machine matching it again, at the start of a simulation update that both machines are at.
		/// The other machine first gets to set the state of its objects to the host's, which changes no more than what had gone off. If it no longer has the same objects, both machines rebuild their game from the host's.
		/// @return Whether the machines match again.
		static bool CorrectOtherMachine();
		static bool RecoverGroup();
		static std::string MakeCorrection(const std::string& digest, size_t tileCount, std::string_view wanted, uint64_t seed, size_t* encodedTiles = nullptr, bool removals = false);
		static std::string SaveRebuild(std::string& reload);

		/// Uses what has arrived in full from the host, if it is for the simulation update that this machine is at the start of.
		/// @return Whether this machine's game was rebuilt, and the simulation updates are being counted over.
		static bool UseReceivedBlob(bool* tilesOnly = nullptr);

		/// Rebuilds this machine's game from the host's, which both machines do at the start of the same simulation update. The simulation updates are counted over from there.
		/// @param packed The host's game, as RebuildPacket packs it.
		/// @return Whether that worked.
		static bool RebuildGame(std::string_view packed);

		/// Starts counting the simulation updates over, forgetting all input and hashes from before.
		/// @param epoch Which time this is.
		static void StartEpoch(int epoch);

		/// Forgets the state hashes so far, which are no longer of use once the state has been set to the host's.
		static void ForgetStateHashes(bool resumeUpdate = false);

		/// Sends the other machine something too big for one message, in parts, and sends each part again until the other machine has confirmed it. This doesn't return until it has all of them.
		/// @param blob What to send.
		/// @return Whether the other machine got all of it.
		static bool SendBlob(const std::string& blob);

		/// Handles a part of something big arriving, or the other machine confirming one.
		/// @param text The message.
		static void HandleBlobPart(const std::string& text);

		/// Compares the state hashes of the two machines for a simulation update, if both are known.
		/// @param simUpdate The simulation update.
		static void CompareStateHashes(long long simUpdate);
	};
} // namespace RTE
