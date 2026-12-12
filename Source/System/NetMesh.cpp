#include "NetMesh.h"
#include "InputDelayRule.h"

#include <cmath>
#include <utility>

using namespace RTE;
using namespace std::chrono_literals;

NetMesh::NetMesh(int local, Mask active, uint64_t match): m_Local(local), m_Active(active), m_Match(match) {}

void NetMesh::Remove(int slot) {
	m_Active &= ~(1 << slot);
	m_Ready &= m_Active;
}

void NetMesh::Pump(NetLinks& links) {
	links.Pump();
	const auto now = NetLinks::Clock::now();
	const auto previous = m_Ready;
	m_Ready = 0;
	// A measured probe or input ACK confirms both directions in this scope.
	auto& samples = m_RTT[m_Local];
	for (int slot = 0; slot < 4; ++slot) {
		samples[slot] = slot != m_Local && (m_Active & (1 << slot)) ? links.RTTMS(slot) : 0;
		if (samples[slot] > 0) {
			m_Ready |= 1 << slot;
		}
	}
	auto& sent = m_Reported[m_Local];
	if (!m_Local || (previous == m_Ready && now - sent < 250ms)) {
		return;
	}
	// The link header supplies the match and sender. Four big-endian RTTs
	// in milliseconds, zero for an unconfirmed path, then one stall flag.
	std::string report = "paths ";
	for (double sample: samples) {
		const auto ms = static_cast<uint16_t>(std::ceil(sample));
		report.push_back(static_cast<char>(ms >> 8));
		report.push_back(static_cast<char>(ms));
	}
	report.push_back(m_Stalled);
	if (links.Send(0, report, NetLinks::Channel::Control)) {
		sent = now;
		m_Stalled = false;
	}
}

bool NetMesh::Report(const NetLinks::Packet& packet) {
	const auto& text = packet.payload;
	const int from = packet.slot;
	if (m_Local || from <= 0 || from >= 4 || !(m_Active & (1 << from)) || text.size() != 15 || !text.starts_with("paths ") || static_cast<uint8_t>(text.back()) > 1) {
		return false;
	}
	std::array<double, 4> row{};
	for (int slot = 0; slot < 4; ++slot) {
		row[slot] = 256U * static_cast<uint8_t>(text[6 + slot * 2]) + static_cast<uint8_t>(text[7 + slot * 2]);
		if (row[slot] > 4000 || (slot == from && row[slot])) {
			return false;
		}
	}
	m_RTT[from] = row;
	m_Reported[from] = NetLinks::Clock::now();
	m_Stalled |= text.back() != 0;
	return true;
}

bool NetMesh::TakeStall() {
	return !m_Local && std::exchange(m_Stalled, false);
}

bool NetMesh::Confirmed() const {
	if (!m_Match || m_Ready != (m_Active & ~(1 << m_Local))) {
		return false;
	}
	if (!m_Local) {
		const auto now = NetLinks::Clock::now();
		for (int from = 1; from < 4; ++from) {
			if (!(m_Active & (1 << from))) {
				continue;
			}
			if (now - m_Reported[from] > 2s) {
				return false;
			}
			for (int to = 0; to < 4; ++to) {
				if (from != to && (m_Active & (1 << to)) && !m_RTT[from][to]) {
					return false;
				}
			}
		}
	}
	return true;
}

double NetMesh::RTTMS() const {
	return Confirmed() ? InputDelayRule::MeshRTT(m_RTT, m_Active) : 0;
}
