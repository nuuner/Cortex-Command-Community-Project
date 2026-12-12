#include "NetMesh.h"
#include "InputDelayRule.h"

#include <charconv>
#include <cmath>
#include <format>
#include <random>
#include <utility>

#include "NetSocket.h"

using namespace RTE;
using namespace std::chrono_literals;

NetMesh::NetMesh(int local, Mask active, uint64_t match): m_Local(local), m_Active(active), m_Match(match) {}

bool NetMesh::Introduce(NetLinks& links) {
	// The host link scopes each offer to its recipient and this match.
	// Only the new pair ID and the remote's direct candidate cross it.
	for (int a = 1; a < 4; ++a) {
		for (int b = a + 1; b < 4; ++b) {
			if (!(m_Active & (1 << a)) || !(m_Active & (1 << b))) {
				continue;
			}
			std::random_device device;
			const auto id = std::uniform_int_distribution<uint64_t>(1)(device);
			for (int recipient: {a, b}) {
				const int remote = a + b - recipient;
				m_Pairs[recipient][remote] = id;
				const auto* address = links.DirectEndpoint(remote);
				const auto message = std::format("pair {}{:016x}{:08x}{:04x}", remote, id,
				                                 address ? ntohl(address->sin_addr.s_addr) : 0, address ? ntohs(address->sin_port) : 0);
				if (!links.Send(recipient, message, NetLinks::Channel::Control)) {
					return false;
				}
			}
		}
	}
	return true;
}

bool NetMesh::Offer(int remote, uint64_t pair, const sockaddr_in& candidate) {
	if (m_Local <= 0 || m_Local >= 4 || remote <= 0 || remote >= 4 || !(m_Active & (1 << remote)) || remote == m_Local ||
	    !m_Match || !pair || (candidate.sin_port && candidate.sin_family != AF_INET)) {
		return false;
	}
	auto& id = m_Pairs[m_Local][remote];
	if (id && id != pair) {
		return false;
	}
	id = pair;
	m_Candidates[remote] = {candidate.sin_addr.s_addr, candidate.sin_port};
	return true;
}

bool NetMesh::BindOffer(NetLinks& links, int remote) {
	if (!(m_Bound & (1 << remote))) {
		if (!links.BindPair(remote, m_Pairs[m_Local][remote], m_Match, 0)) {
			return false;
		}
		m_Bound |= 1 << remote;
	}
	// Probe directly in the same flush as forwarding. An unavailable
	// direct candidate cannot invalidate an otherwise working pair.
	const auto endpoint = std::exchange(m_Candidates[remote], {});
	if (endpoint.port) {
		sockaddr_in candidate{};
		candidate.sin_family = AF_INET;
		candidate.sin_addr.s_addr = endpoint.address;
		candidate.sin_port = endpoint.port;
		links.AddPath(remote, Route::Direct, candidate);
	}
	return true;
}

bool NetMesh::Load(NetLinks& links) {
	if (!m_Local) {
		if (!m_Bound && !Introduce(links)) {
			return false;
		}
		m_Bound = m_Active & ~1;
		return true;
	}
	// Consume just the expected introductions while the loader owns the
	// socket. Leave agreements and cancellation queued for the game thread.
	const Mask expected = m_Active & ~1 & ~(1 << m_Local);
	while (m_Bound != expected) {
		auto packet = links.Take(NetLinks::Channel::Control);
		if (!packet) {
			break;
		}
		const std::string_view text = packet->payload;
		auto read = [](std::string_view field, auto& value) {
			const auto end = field.data() + field.size();
			auto result = std::from_chars(field.data(), end, value, 16);
			return result.ec == std::errc{} && result.ptr == end;
		};
		uint64_t pair;
		uint32_t address;
		uint16_t port;
		if (packet->slot || text.size() != 34 || !text.starts_with("pair ") || !read(text.substr(6, 16), pair) ||
		    !read(text.substr(22, 8), address) || !read(text.substr(30), port) || ((port == 0) != (address == 0))) {
			return false;
		}
		const int remote = text[5] - '0';
		sockaddr_in candidate{};
		candidate.sin_family = AF_INET;
		candidate.sin_addr.s_addr = htonl(address);
		candidate.sin_port = htons(port);
		if (!Offer(remote, pair, candidate) || !BindOffer(links, remote)) {
			return false;
		}
	}
	return true;
}

void NetMesh::Revoke(int slot) {
	if (slot <= 0 || slot >= 4 || slot == m_Local) {
		return;
	}
	for (int peer = 1; peer < 4; ++peer) {
		m_Pairs[slot][peer] = m_Pairs[peer][slot] = 0;
	}
	m_Candidates[slot] = {};
	m_Bound &= ~(1 << slot);
	m_Active &= ~(1 << slot);
	m_Ready &= m_Active;
}

void NetMesh::Pump(NetLinks& links) {
	for (int slot = 1; slot < 4; ++slot) {
		if (m_Candidates[slot].port) {
			BindOffer(links, slot);
		}
	}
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
	m_Reported[from] = packet.received;
	m_Stalled |= text.back() != 0 && NetLinks::Clock::now() - packet.received <= 2s;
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
