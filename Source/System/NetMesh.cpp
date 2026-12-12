#include "NetMesh.h"
#include "InputDelayRule.h"
#include "NetLobbyServer.h"

#include <charconv>
#include <cmath>
#include <format>
#include <random>
#include <utility>

#include "NetSocket.h"

using namespace RTE;
using namespace std::chrono_literals;

NetMesh::NetMesh(int local, Mask active, uint64_t match): m_Local(local), m_Active(active), m_Match(match) {}

void NetMesh::RequestOffers(NetLinks& links, bool initial) {
	if (!m_Request) {
		return;
	}
	const auto now = NetLinks::Clock::now();
	if (initial || m_Changed || now >= m_Retry) {
		const bool refresh = initial || m_Changed || now >= m_Refresh;
		m_Revision = m_Request(m_Active, {m_Pairs[1][2], m_Pairs[1][3], m_Pairs[2][3]}, refresh ? 0 : m_Revision);
		if (refresh) {
			// Renew unused offers before their 30-second expiry. Repeating
			// this exact request in between also repairs lost introductions.
			m_Refresh = now + 15s;
			m_Notify = initial ? 0 : m_Active & ~1;
			m_Changed = false;
		}
		m_Retry = now + (refresh ? 1s : 4s);
	}
	for (int slot = 1; slot < 4; ++slot) {
		if ((m_Notify & (1 << slot)) && links.Send(slot, std::format("renew {:016x}", m_Revision), NetLinks::Channel::Control)) {
			m_Notify &= ~(1 << slot);
		}
	}
}

bool NetMesh::Renew(std::string_view message) {
	if (!m_Local || !m_Revision || !message.starts_with("renew ") || message.size() != 22) {
		return false;
	}
	uint64_t revision;
	const auto end = message.data() + message.size();
	const auto parsed = std::from_chars(message.data() + 6, end, revision, 16);
	if (parsed.ec != std::errc{} || parsed.ptr != end || revision < m_Revision) {
		return false;
	}
	m_Revision = revision;
	return true;
}

bool NetMesh::Introduce(NetLinks& links) {
	for (int a = 1; a < 4; ++a) {
		for (int b = a + 1; b < 4; ++b) {
			if ((m_Active & (1 << a)) && (m_Active & (1 << b))) {
				std::random_device device;
				m_Pairs[a][b] = m_Pairs[b][a] = std::uniform_int_distribution<uint64_t>(1)(device);
			}
		}
	}
	RequestOffers(links, true);
	// The host link scopes each offer to its recipient and this match.
	// Only LAN candidates come from P1. Online addresses and per-endpoint
	// relay keys arrive separately from the service.
	for (int recipient = 1; recipient < 4; ++recipient) {
		for (int remote = 1; remote < 4; ++remote) {
			if (const auto id = m_Pairs[recipient][remote]) {
				const auto* address = m_Request ? nullptr : links.DirectEndpoint(remote);
				const auto message = std::format("pair {}{:016x}{:08x}{:04x}{:016x}", remote, id,
				                                 address ? ntohl(address->sin_addr.s_addr) : 0, address ? ntohs(address->sin_port) : 0, m_Revision);
				if (!links.Send(recipient, message, NetLinks::Channel::Control)) {
					return false;
				}
			}
		}
	}
	return true;
}

bool NetMesh::AcceptOffer(const NetLobbyServer::Reply& reply) {
	const int slot = reply.PeerSlot;
	return reply.What == NetLobbyServer::Reply::Kind::Pair && m_Local > 0 && m_Local < 4 &&
	       slot > 0 && slot < 4 && slot != m_Local && (m_Active & (1 << slot)) &&
	       reply.Match == m_Match && m_Revision && reply.Revision == m_Revision &&
	       reply.PairID && m_Pairs[m_Local][slot] == reply.PairID;
}

bool NetMesh::Offer(int remote, uint64_t pair, const sockaddr_in& candidate, uint64_t revision) {
	if (m_Local <= 0 || m_Local >= 4 || remote <= 0 || remote >= 4 || !(m_Active & (1 << remote)) || remote == m_Local ||
	    !m_Match || !pair || (candidate.sin_port && candidate.sin_family != AF_INET)) {
		return false;
	}
	auto& id = m_Pairs[m_Local][remote];
	if ((id && id != pair) || (m_Bound && revision != m_Revision) || (revision && candidate.sin_port)) {
		return false;
	}
	m_Revision = revision;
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
		uint64_t pair, revision;
		uint32_t address;
		uint16_t port;
		if (packet->slot || text.size() != 50 || !text.starts_with("pair ") || !read(text.substr(6, 16), pair) ||
		    !read(text.substr(22, 8), address) || !read(text.substr(30, 4), port) || !read(text.substr(34), revision) ||
		    ((port == 0) != (address == 0)) || ((revision != 0) != links.HasService())) {
			return false;
		}
		const int remote = text[5] - '0';
		sockaddr_in candidate{};
		candidate.sin_family = AF_INET;
		candidate.sin_addr.s_addr = htonl(address);
		candidate.sin_port = htons(port);
		if (!Offer(remote, pair, candidate, revision) || !BindOffer(links, remote)) {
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
	m_Changed = true;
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
	// An empty survivor snapshot still has to retire the previous pairs.
	if (!m_Local && m_Revision) {
		RequestOffers(links, false);
	}
	links.Pump();
	if (m_Local && m_Revision && m_Bound == (m_Active & ~1 & ~(1 << m_Local))) {
		NetLobbyServer::Reply reply;
		while (links.TakeOffer(m_Revision, reply)) {
			if (AcceptOffer(reply)) {
				links.AddOffer(reply.PeerSlot, reply);
			}
		}
	}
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
