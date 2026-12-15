#include "NetRecovery.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

using namespace RTE;

namespace {
	constexpr size_t c_Piece = 1000;
	constexpr size_t c_MaxReply = 801; // One type byte and the existing 800-byte wanted bitmap.
	constexpr size_t c_Header = 2 * sizeof(uint32_t);
}

void NetRecovery::Begin(Tick boundary, Mask active, Mask divergent) {
	m_Transfers = {};
	m_Bytes = 0;
	m_Boundary = boundary;
	m_Active = (active & 1) && active <= 15 ? active : 0;
	m_Divergent = divergent & Guests();
	m_Verified = 0;
}

void NetRecovery::Verdict(int slot, int epoch, bool matches) {
	if (epoch == m_Epoch && slot > 0 && slot < 4 && (m_Active & (1 << slot))) {
		if (matches) {
			m_Verified |= 1 << slot;
		} else {
			m_Verified &= ~(1 << slot);
		}
	}
}

void NetRecovery::Remove(int slot) {
	if (slot > 0 && slot < 4) {
		m_Active &= ~(1 << slot);
		m_Divergent &= m_Active;
		m_Transfers[slot] = {};
	}
}

bool NetRecovery::CanResume() const {
	return m_Boundary > 0 && m_Active && !Missing();
}

bool NetRecovery::Request(Mask guests, Blob blob) {
	if (!blob || blob->empty() || blob->size() > c_MaxBlobSize) {
		return false;
	}
	for (int slot = 1; slot < 4; ++slot) {
		if (guests & Guests() & (1 << slot)) {
			auto& link = m_Transfers[slot];
			if (link.awaiting || link.sending || link.id == UINT32_MAX) {
				return false;
			}
			++link.id;
			link.sending = blob;
			link.sent = 0;
			link.awaiting = true;
			link.progress = Clock::now();
			link.paused.reset();
		}
	}
	return true;
}

bool NetRecovery::Collect(Mask waiting, Replies& answers, const std::function<bool()>& pump) {
	answers = {};
	// A lost guest stops owing a reply, even partway through a transfer.
	while (waiting & Guests()) {
		if (!pump()) {
			return false;
		}
		for (int slot = 1; slot < 4; ++slot) {
			if (waiting & (1 << slot)) {
				answers[slot] = Take(slot);
				if (!answers[slot].empty()) {
					waiting &= ~(1 << slot);
				}
			}
		}
	}
	// A guest may reply, then leave while another guest is still
	// receiving. Only surviving requests belong in the correction.
	for (int slot = 1; slot < 4; ++slot) {
		if (!(Guests() & (1 << slot))) {
			answers[slot].clear();
		}
	}
	return true;
}

bool NetRecovery::Reply(std::string text) {
	auto& link = m_Transfers[0];
	if (!link.id || link.sending || text.empty() || text.size() > c_MaxReply) {
		return false;
	}
	link.sending = std::make_shared<const std::string>(std::move(text));
	link.sent = 0;
	return true;
}

std::optional<int> NetRecovery::Pump(NetLinks& links, bool host, int bandwidthKBps) {
	// Leave room for ACKs, retries and control on a known constrained uplink.
	const int peers = std::max(1, std::popcount(Guests()));
	const double rate = bandwidthKBps > 0 ? std::min(4000.0, 0.8 * bandwidthKBps / peers) : 4000.0;
	const auto now = Clock::now();
	for (int slot = 0; slot < 4; ++slot) {
		auto& link = m_Transfers[slot];
		if (!link.sending) {
			continue;
		}
		// Cap each link independently at 4000 pieces/s, with a sixteen-piece
		// burst. The link's own cumulative ACK window bounds outstanding bytes.
		const double burst = std::clamp(rate * 0.05, 1.0, 16.0);
		link.budget = std::min(burst, link.budget + rate * std::chrono::duration<double>(now - link.paced).count());
		link.paced = now;
		while (link.sending && link.budget >= 1) {
			uint32_t header[] = {link.id, static_cast<uint32_t>(link.sending->size())};
			std::string part(reinterpret_cast<const char*>(header), sizeof(header));
			part.append(*link.sending, link.sent, c_Piece);
			if (!links.Send(slot, part, NetLinks::Channel::Recovery)) {
				break;
			}
			link.budget -= 1;
			link.sent += part.size() - c_Header;
			link.progress = now;
			m_Bytes += part.size();
			if (link.sent == link.sending->size()) {
				link.sending.reset();
			}
		}
	}
	while (auto packet = links.Take(NetLinks::Channel::Recovery)) {
		if (host ? !(Guests() & (1 << packet->slot)) : packet->slot != 0) {
			return packet->slot;
		}
		auto& link = m_Transfers[packet->slot];
		std::string_view part = packet->payload;
		if (part.size() <= c_Header || link.sending || (host && !link.awaiting)) {
			return packet->slot;
		}
		uint32_t id, total;
		std::memcpy(&id, part.data(), sizeof(id));
		std::memcpy(&total, part.data() + sizeof(id), sizeof(total));
		part.remove_prefix(c_Header);
		if (!id || id != link.id + (!host && !link.total) || !total || total > (host ? c_MaxReply : c_MaxBlobSize) ||
		    (link.total && total != link.total) || part.size() != std::min(c_Piece, total - link.incoming.size())) {
			return packet->slot;
		}
		link.id = id;
		link.total = total;
		link.incoming += part;
		link.progress = now;
		m_Bytes += packet->payload.size();
	}
	return {};
}

bool NetRecovery::RejectReply(int slot) {
	if (slot <= 0 || slot >= 4) {
		return false;
	}
	auto& link = m_Transfers[slot];
	if (!link.awaiting || link.sending || link.total) {
		return false;
	}
	// Guest replies fit one piece. A malformed answer to a completed request
	// follows the same fallback and retry limits as a negative verdict.
	link.incoming = "N";
	link.total = link.incoming.size();
	return true;
}

std::string NetRecovery::Take(int slot) {
	if (slot < 0 || slot >= 4) {
		return {};
	}
	auto& link = m_Transfers[slot];
	if (!link.total || link.incoming.size() < link.total) {
		return {};
	}
	link.total = 0;
	link.awaiting = false;
	return std::exchange(link.incoming, {});
}

bool NetRecovery::Receiving(char kind) const {
	return m_Transfers[0].incoming.starts_with(kind) && m_Transfers[0].incoming.size() < m_Transfers[0].total;
}

int NetRecovery::Percent() const {
	int percent = 100;
	for (const auto& link: m_Transfers) {
		if (link.sending) {
			percent = std::min(percent, static_cast<int>(100 * link.sent / link.sending->size()));
		} else if (link.total) {
			percent = std::min(percent, static_cast<int>(100 * link.incoming.size() / link.total));
		}
	}
	return percent;
}

int NetRecovery::Stalled(Mask reconnecting, Clock::time_point now) {
	for (int slot = 1; slot < 4; ++slot) {
		auto& link = m_Transfers[slot];
		if (!link.awaiting) {
			continue;
		}
		if (reconnecting & (1 << slot)) {
			if (!link.paused) {
				link.paused = now;
			}
			continue;
		}
		if (link.paused) {
			// Exclude only the interrupted part of this link's idle time.
			link.progress += now - std::max(*link.paused, link.progress);
			link.paused.reset();
		}
		if (now - link.progress > std::chrono::seconds(60)) {
			return slot;
		}
	}
	return -1;
}
