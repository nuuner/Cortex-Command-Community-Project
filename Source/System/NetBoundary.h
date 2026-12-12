#pragma once

#include "NetRules.h"

#include <optional>

namespace RTE {

	/// One stop, possibly revised if another member leaves while stopped.
	class NetBoundary {
	public:
		void Begin(uint64_t revision, Mask survivors);
		bool Report(int slot, uint64_t revision, Tick next);
		std::optional<Tick> Target() const { return m_Target; }
		bool SetTarget(Tick target);
		bool Arrive(int slot, Tick next, uint64_t hash);
		bool Complete() const { return m_Survivors && m_Arrived == m_Survivors; }
		Mask Divergent() const;
		bool Release(uint64_t revision, Tick next, Mask survivors);

		uint64_t Revision() const { return m_Revision; }
		Mask Survivors() const { return m_Survivors; }
		Tick Reported(int slot) const { return m_Reports[slot]; }
		bool Arrived(int slot) const { return m_Arrived & (1 << slot); }

	private:
		uint64_t m_Revision = 0;
		Mask m_Survivors = 0;
		Mask m_Arrived = 0;
		std::array<Tick, 4> m_Reports{};
		std::array<uint64_t, 4> m_Hashes{};
		std::optional<Tick> m_Target;
		Tick m_Floor = 0;
	};
} // namespace RTE
