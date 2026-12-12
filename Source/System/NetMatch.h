#pragma once

#include "InputDelayRule.h"
#include "NetFrames.h"

#include <deque>
#include <set>

namespace RTE {

	/// Drives one host-mediated match. The simulation owns the clock and applies only Take()'s frames.
	class NetMatch {
	public:
		NetMatch(NetLinks&& links, Mask active, int local);
		/// Test-only handshake on an unconnected UDP socket. The returned links own the socket.
		static std::optional<NetLinks> ConnectTest(int socket, const std::string& address, int local, const Teams& teams, uint64_t& match);

		/// Called once after loading. The host checks all agreements before committing any frame.
		void Loaded(uint64_t agreement);
		/// Ask P1 once, then wait for cancellation or commitment up to the disconnect deadline.
		bool RequestLoadCancellation();
		/// Complete every missing tick through inputTick and exchange this update's pre-simulation hash.
		void Submit(Tick inputTick, const Lines& lines, Tick update, uint64_t hash, bool slow);
		uint64_t BytesSent() const { return m_Links.BytesSent() - m_InitialBytes; }
		double RTTMS(int slot) const { return m_Links.RTTMS(slot); }
		void SetTarget(Tick delay) { m_Wanted = delay; }
		/// The delay applies only once this decision is consumed, on every machine.
		Tick Delay() const { return m_Delay; }
		int SlowSlot() const { return m_SlowSlot; }
		int WaitingFor() const;
		using Receipt = std::function<void(Tick, int)>;
		void OnReceive(Receipt log) { m_Log = std::move(log); }
		void Pump();

		using Mismatch = std::function<void(int, Tick, uint64_t, uint64_t)>;
		void OnMismatch(Mismatch log) { m_Mismatch = std::move(log); }
		void Freeze();
		bool AtBoundary() const;
		Mask Guests() const { return m_Peers & ~1; }
		Mask Divergent() const { return m_Divergent & Guests(); }
		NetLinks& Links() { return m_Links; }
		void NoteProgress();
		void ExpectResume(bool rebuilt, int epoch);
		bool Released() const { return m_Released; }
		void Resume(uint64_t match, int epoch, const std::map<Tick, Lines>& pending);
		void AbortRecovery();
		std::optional<Frame> Take();
		void DropGuest(int slot, std::string_view reason);
		const std::string& DepartureReason(int slot) const { return m_Reasons[slot]; }
		void Leave();
		/// For menu matches, hand off to this match's lobby after the final comparison.
		void Finish(uint64_t returnMatch);

		struct Wait {
			int slot; //!< Direct peer heard from least recently.
			NetLinks::Clock::time_point heard;
			bool silent;
			bool stalled;
		};
		/// Heartbeats prove liveness. Only useful match traffic extends the progress deadline.
		Wait WaitStatus(NetLinks::Clock::time_point start, NetLinks::Clock::time_point now, std::chrono::seconds silenceLimit) const;
		const std::string& Error() const { return m_Error; }
		bool Disconnected() const { return m_Disconnected; }
		Tick DifferingUpdates() const { return m_DifferingUpdates; }
		Tick Compared(int slot) const { return m_Compared[slot]; }
		Tick Next() const { return m_Frames.Next(); }
		long long SplitMessages() const { return m_SplitMessages; }

	private:
		using Channel = NetLinks::Channel;
		NetLinks m_Links;
		uint64_t m_InitialBytes = m_Links.BytesSent();
		NetFrames m_Frames;
		int m_Local;
		Mask m_Peers;
		std::array<std::string, 4> m_Reasons;
		Mask m_Loaded = 0;
		std::optional<NetLinks::Clock::time_point> m_CancelRequestedAt;
		Mask m_Finished = 0;
		bool m_AwaitingReturn = false;
		std::string m_Agreement;
		std::string m_Error;
		bool m_Disconnected = false;
		Tick m_Submitted = 0;
		Tick m_Update = 0;
		std::optional<NetLinks::Clock::time_point> m_LastProgress;
		long long m_SplitMessages = 0;
		struct Decision {
			Frame frame;
			Tick delay;
			int slowSlot;
		};
		InputDelayRule m_Rule;
		Tick m_Wanted = 3;
		Tick m_Target = 3;
		Tick m_Delay = 3;
		int m_SlowSlot = -1;
		std::array<bool, 4> m_Slow{};
		std::array<Tick, 4> m_Through{};
		std::optional<std::pair<Tick, int>> m_IncomingTiming;
		Receipt m_Log;
		Mismatch m_Mismatch;
		NetLinks::Clock::time_point m_LastNotice{};
		Tick m_Boundary = 0;
		Mask m_Divergent = 0;
		int m_Epoch = 0;
		bool m_ExpectResume = false;
		bool m_Released = false;
		Tick m_DifferingUpdates = 0;
		std::set<Tick> m_Unmatched;
		std::deque<Decision> m_Ready;
		std::array<std::deque<std::pair<Channel, std::string>>, 4> m_Outgoing;
		std::array<std::map<Tick, uint64_t>, 4> m_Hashes;
		std::array<Tick, 4> m_Compared{};

		void SubmitLines(Tick inputTick, const Lines& lines);
		void ReceiveDecision(std::string_view packet);
		void Control(const NetLinks::Packet& packet);
		void Broadcast(std::string_view text);
		void Compare();
	};
} // namespace RTE
