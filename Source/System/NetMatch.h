#pragma once

#include "InputDelayRule.h"
#include "NetBoundary.h"
#include "NetFrames.h"
#include "NetMesh.h"

#include <deque>
#include <set>

namespace RTE {

	/// Drives one scoped match. The simulation owns the clock and applies only Take()'s frames.
	class NetMatch {
	public:
		NetMatch(NetLinks&& links, Mask active, int local, uint64_t match);
		/// Test-only handshake on an unconnected UDP socket. The returned links own the socket.
		static std::optional<NetLinks> ConnectTest(int socket, const std::string& address, int local, const Teams& teams, uint64_t& match);

		/// Called once after loading. The host checks all agreements before committing any frame.
		void Loaded(uint64_t agreement);
		bool LaunchAgreementComplete() const;
		void ConfirmTerrain();
		bool ReleasedForPlay() const { return m_InitialDelay != 0; }
		NetMesh& Mesh() { return m_Mesh; }
		Mask Ready() const { return m_Mesh.Ready(); }
		double MeshRTT() const { return m_Mesh.RTTMS(); }
		void Stall() { m_Mesh.Stall(); }
		bool TakeStall() { return m_Mesh.TakeStall(); }
		/// Ask P1 once, then wait for cancellation or commitment up to the disconnect deadline.
		bool RequestLoadCancellation();
		/// Complete every missing tick through inputTick and exchange this update's pre-simulation hash.
		void Submit(Tick inputTick, const Lines& lines, Tick update, uint64_t hash, bool slow);
		uint64_t BytesSent() const { return m_Links.BytesSent() - m_InitialBytes; }
		double RTTMS(int slot) const { return m_Links.RTTMS(slot); }
		void SetTarget(Tick delay) { m_Wanted = delay; }
		/// The advertised delay takes effect only when the corresponding frame is consumed.
		Tick Delay() const { return m_Delay; }
		int SlowSlot() const { return m_SlowSlot; }
		int WaitingFor() const;
		using Dispatch = std::function<void(Tick, int)>;
		using Receipt = std::function<void(Tick, int, int)>; //!< Tick, origin and repair source (-1 for original).
		void OnDispatch(Dispatch log) { m_Dispatch = std::move(log); }
		void OnReceive(Receipt log) { m_Log = std::move(log); }
		enum class TestFault { None, OnlyP3, ConflictingChat };
		void FaultNextSubmission(TestFault fault) { m_TestFault = fault; }
		void Pump();

		using Mismatch = std::function<void(int, Tick, uint64_t, uint64_t)>;
		void OnMismatch(Mismatch log) { m_Mismatch = std::move(log); }
		void Freeze();
		bool AtBoundary() const;
		bool AtLeadLimit() const;
		bool Agreed() const { return m_Stop.Complete(); }
		Mask Guests() const { return m_ControlPeers & ~1; }
		Mask Divergent() const { return m_Divergent & Guests(); }
		NetLinks& Links() { return m_Links; }
		void NoteProgress(int percent = -1);
		int RecoveryPercent() const { return m_RecoveryPercent; }
		static constexpr std::chrono::seconds c_Quiet{3}, c_Grace{30};
		void CheckConnections(NetLinks::Clock::time_point start, NetLinks::Clock::time_point now);
		int ReconnectSeconds(int slot, NetLinks::Clock::time_point now) const;
		Mask Reconnecting() const;
		void ContinueWithout(int slot);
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
		friend bool CheckMatchRepair();
		friend bool CheckReconnect();
		using Channel = NetLinks::Channel;
		NetLinks m_Links;
		uint64_t m_InitialBytes = m_Links.BytesSent();
		NetFrames m_Frames;
		int m_Local;
		Mask m_ControlPeers;
		Mask m_InputPeers;
		NetMesh m_Mesh;
		Tick m_InitialDelay = 0;
		std::array<std::string, 4> m_Reasons;
		Mask m_Loaded = 0;
		bool m_TerrainConfirmed = false;
		std::optional<NetLinks::Clock::time_point> m_CancelRequestedAt;
		Mask m_Finished = 0;
		std::array<uint64_t, 4> m_FinalDigest{};
		bool m_AwaitingReturn = false;
		std::string m_Agreement;
		std::string m_Error;
		bool m_Disconnected = false;
		Tick m_Submitted = 0;
		Tick m_Update = 0;
		std::optional<NetLinks::Clock::time_point> m_LastProgress;
		long long m_SplitMessages = 0;
		InputDelayRule m_Rule;
		Tick m_Wanted = 3;
		Tick m_Target = 3;
		Tick m_Delay = 3;
		int m_SlowSlot = -1;
		std::array<bool, 4> m_Slow{};
		std::array<Tick, 4> m_Through{};
		Receipt m_Log;
		Dispatch m_Dispatch;
		TestFault m_TestFault = TestFault::None;
		Mismatch m_Mismatch;
		NetLinks::Clock::time_point m_LastNotice{};
		int m_RecoveryPercent = -1;
		struct Reservation {
			NetLinks::Clock::time_point until{};
			uint64_t challenge = 0;
			int announced = 0;
		};
		std::array<Reservation, 4> m_Reservations{};
		void Reserve(int slot, NetLinks::Clock::time_point now);
		void AnnounceHold(int slot, NetLinks::Clock::time_point now);
		void ClearReservation(int slot);
		Tick m_Boundary = 0;
		NetBoundary m_Stop;
		bool m_NeedRecovery = false;
		bool m_Recovering = false;
		bool m_Resuming = false;
		bool m_Finishing = false;
		Mask m_Arrivals = 0;
		std::array<uint64_t, 4> m_States{};
		Tick m_Minimum = 1;

		// Each requester waits on one gap at a time. An original can arrive
		// on another path before an earlier donor has answered P1.
		struct Gap {
			Tick tick = 0;
			int origin = -1;
			int donor = -1;
		};
		std::array<Gap, 4> m_Gaps{};
		struct Request {
			Tick tick;
			int origin, requester, donor;
			auto operator<=>(const Request&) const = default;
		};
		// Scoped to this revision and the retained tick window.
		std::set<Request> m_Requests;
		NetLinks::Clock::time_point m_GapSince{};
		Tick m_GapTick = 0;
		Mask m_Divergent = 0;
		int m_Epoch = 0;
		bool m_ExpectResume = false;
		bool m_Released = false;
		Tick m_DifferingUpdates = 0;
		std::set<Tick> m_Unmatched;
		std::array<std::deque<std::pair<Channel, std::string>>, 4> m_Outgoing;
		struct Checkpoint {
			uint64_t state;
			uint64_t inputs;
		};
		uint64_t m_LastDigest = 0;
		std::array<std::map<Tick, Checkpoint>, 4> m_Hashes;
		std::array<Tick, 4> m_Compared{};

		void Start(Tick delay);
		void BeginStop(uint64_t revision, Mask survivors);
		void AdvanceStop();
		void ReleaseStop();
		void Repair();
		bool RepairControl(int slot, std::string_view kind, Tick tick, int origin, std::string_view data);
		bool BoundaryControl(int slot, std::string_view kind, std::string_view data);
		void InputConflict(int slot, Tick tick);
		void SubmitLines(Tick inputTick, const Lines& lines);
		void Control(const NetLinks::Packet& packet);
		bool DrainControl();
		void Broadcast(std::string_view text);
		void FlushOutgoing();
		void Compare();
	};
} // namespace RTE
