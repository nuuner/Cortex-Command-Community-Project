#pragma once

#include "NetLinks.h"
#include "NetRules.h"

#include <array>

namespace RTE {

	/// Path confirmation and timing for the frozen match roster.
	class NetMesh {
	public:
		NetMesh(int local, Mask active, uint64_t match);
		void Pump(NetLinks& links);
		Mask Ready() const { return m_Ready; }
		bool Confirmed() const;
		/// P1 queues one introduction per remote guest before any load agreement.
		bool Load(NetLinks& links);
		bool Offer(int remote, uint64_t pair, const sockaddr_in& candidate);
		void Revoke(int remote);

		void Stall() { m_Stalled = true; }
		bool TakeStall();
		bool Report(const NetLinks::Packet& packet);
		double RTTMS() const;

	private:
		bool Introduce(NetLinks& links);
		bool BindOffer(NetLinks& links, int remote);
		int m_Local;
		Mask m_Active;
		uint64_t m_Match;
		// Only P1 holds the entire matrix. Guests know their own pairs.
		std::array<std::array<uint64_t, 4>, 4> m_Pairs{};
		struct Endpoint {
			uint32_t address;
			uint16_t port;
		};
		std::array<Endpoint, 4> m_Candidates{};
		Mask m_Bound = 0;
		Mask m_Ready = 0;
		bool m_Stalled = false;
		std::array<std::array<double, 4>, 4> m_RTT{};
		std::array<NetLinks::Clock::time_point, 4> m_Reported{};
	};
} // namespace RTE
