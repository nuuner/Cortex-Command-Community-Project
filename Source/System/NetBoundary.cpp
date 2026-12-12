#include "NetBoundary.h"

#include <algorithm>

using namespace RTE;

void NetBoundary::Begin(uint64_t revision, Mask survivors) {
	if (revision <= m_Revision || !(survivors & 1) || survivors > 15 || (m_Survivors && (survivors & ~m_Survivors))) {
		return;
	}
	m_Revision = revision;
	m_Survivors = survivors;
	m_Reports = {};
	m_Arrived = 0;
	m_Floor = m_Target.value_or(m_Floor);
	m_Target.reset();
}

bool NetBoundary::Report(int slot, uint64_t revision, Tick next) {
	if (revision != m_Revision || slot < 0 || slot >= 4 || !(m_Survivors & (1 << slot)) || next < 1 ||
	    (m_Reports[slot] && m_Reports[slot] != next)) {
		return false;
	}
	m_Reports[slot] = next;
	for (int peer = 0; peer < 4; ++peer) {
		if ((m_Survivors & (1 << peer)) && !m_Reports[peer]) {
			return true;
		}
	}
	return SetTarget(std::max(m_Floor, *std::max_element(m_Reports.begin(), m_Reports.end())));
}

bool NetBoundary::SetTarget(Tick target) {
	if (!m_Survivors || target < m_Floor || (m_Target && *m_Target != target)) {
		return false;
	}
	for (Tick next: m_Reports) {
		if (next && (next > target || target - next > 60)) {
			return false;
		}
	}
	m_Target = target;
	return true;
}

bool NetBoundary::Arrive(int slot, Tick next, uint64_t hash) {
	if (slot < 0 || slot >= 4 || !m_Reports[slot] || next != m_Target || (Arrived(slot) && hash != m_Hashes[slot])) {
		return false;
	}
	m_Arrived |= 1 << slot;
	m_Hashes[slot] = hash;
	return true;
}

Mask NetBoundary::Divergent() const {
	Mask divergent = 0;
	for (int slot = 1; slot < 4; ++slot) {
		if (Arrived(0) && Arrived(slot) && m_Hashes[slot] != m_Hashes[0]) {
			divergent |= 1 << slot;
		}
	}
	return divergent;
}

bool NetBoundary::Release(uint64_t revision, Tick next, Mask survivors) {
	// Only P1 receives everyone's reports. Guests require their own arrival
	// and P1's exact release for this revision.
	if (revision != m_Revision || !survivors || survivors != m_Survivors || next != m_Target ||
	    !m_Arrived || (m_Reports[0] && !Complete())) {
		return false;
	}
	m_Survivors = 0;
	m_Target.reset();
	m_Floor = 0;
	m_Arrived = 0;
	return true;
}
