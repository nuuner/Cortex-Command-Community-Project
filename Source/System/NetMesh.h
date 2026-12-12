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
		void Remove(int slot);

		void Stall() { m_Stalled = true; }
		bool TakeStall();
		bool Report(const NetLinks::Packet& packet);
		double RTTMS() const;

	private:
		int m_Local;
		Mask m_Active;
		uint64_t m_Match;
		Mask m_Ready = 0;
		bool m_Stalled = false;
		std::array<std::array<double, 4>, 4> m_RTT{};
		std::array<NetLinks::Clock::time_point, 4> m_Reported{};
	};
} // namespace RTE
