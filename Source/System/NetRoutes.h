#pragma once

#include "NetLinks.h"

#include <array>

#include "NetSocket.h"

namespace RTE {

	/// Physical paths for one logical peer. No sequence or acknowledgement state lives here.
	class NetRoutes {
	public:
		using Time = std::chrono::steady_clock::time_point;
		struct Candidate {
			sockaddr_in endpoint{};
			bool proven = false;
			uint64_t nonce = 0;
			Time retry{};
			std::optional<Time> firstChallenge{};
			bool Challenge(Time now);
			bool Confirm(uint64_t echo);
		};

		std::array<Candidate, 2> direct{}; //!< Public and LAN candidates.
		sockaddr_in relay{};
		std::string relayHeader;
		bool viaHost = false;

		Candidate* FindDirect(const sockaddr_in& endpoint);
		const sockaddr_in* Direct() const;
		bool AddDirect(const sockaddr_in& endpoint);
		std::optional<Route> Preferred() const;
		void Sample(Route path, double rttMS, bool lost, Time now);
		void Delivered(Route path);
		Route Choose(Time now, bool failed, bool setup = false);
		std::optional<Route> Backup(Time now, bool overdue) const;
		double RTTMS() const;

		/// Each path has at most one timed probe in flight. Zero means no probe due.
		uint64_t ProbeDue(Route path, Time now);
		void ProbeUnsent(Route path);
		bool Echo(Route path, uint64_t id, Time now);
		void ResetMeasurements();
		void Forget(Route path);

	private:
		struct Measurement {
			double rtt = 0;
			double smoothed = 0;
			double jitter = 0;
			double penalty = 0;
			int improvements = 0;
			int losses = 0;
			int expiredProbes = 0;
			bool delivered = false;
			Time sampled{};
			Time sent{};
			Time next{};
			uint64_t pending = 0;
			bool Fresh(Time now) const;
			bool ProbeExpired(Time now) const;
			double Score() const { return smoothed + jitter + penalty; }
		};
		std::array<Measurement, 3> m_Paths{};
		std::optional<Route> m_Choice;
		std::optional<Route> m_Previous;
		Time m_Switched{};
		Time m_OverlapEnd{};
		uint64_t m_NextProbe = 0;
		std::optional<Route> BestAlternate(Time now, bool requireImprovement) const;
	};
} // namespace RTE
