#include "NetLinks.h"
#include "NetFragments.h"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <thread>

#include "NetLobbyServer.h"
#include "NetRoutes.h"

using namespace RTE;
using namespace std::chrono_literals;

namespace {
	using namespace NetFragments;
	using Clock = NetLinks::Clock;
	constexpr size_t c_Channels = 3;
	// Single-piece input followed by up to two preceding whole sequences, newest first.
	// Use a distinct count outside the range reserved for fragments.
	constexpr uint8_t c_Redundant = 0x80;
	constexpr size_t c_Copies = 2;
	constexpr std::string_view c_Magic = "CCL2";
	constexpr std::string_view c_Forward = "CCF1";
	constexpr std::string_view c_Probe = "CCP1";
	constexpr double c_UploadPerSecond = 256 * 1024;
	constexpr double c_Burst = 48 * 1024;
	constexpr size_t c_InteractiveReserve = 4 * c_MaxDatagramSize;
	constexpr std::chrono::milliseconds c_Heartbeat(500);

	struct Outgoing {
		uint32_t sequence;
		std::string payload;
		Clock::time_point firstSent{};
		std::optional<Route> lastPath{};
		bool singlePath = true; //!< All copies sent over the same path.
		bool measurable = false; //!< Cleared on retransmission or duplication.
		Clock::time_point sent{};
		uint8_t nextPiece = 0; //!< Resume here if the local send queue fills during a burst.
	};

	struct Incoming {
		std::array<std::string, c_MaxPieces> pieces;
		uint8_t count = 0;
		uint8_t received = 0;
		Clock::time_point arrived{};
	};

	struct Stream {
		std::deque<Outgoing> outgoing;
		uint32_t queued = 0;
		uint32_t sent = 0;
		std::map<uint32_t, Incoming> incoming;
		uint32_t contiguous = 0; //!< Fully received through here, even if not yet taken.
		uint32_t taken = 0; //!< The receive window advances only when the application drains it.
		std::optional<Route> oweAck;
		Clock::time_point nextRecoveryRetry{};
	};

	struct RelayOffer {
		std::string token;
		std::string key;
		bool requested = false;
		Clock::time_point next{};
		std::chrono::milliseconds retry{500};
	};

	struct Peer {
		RelayOffer offer;
		NetRoutes routes;
		int slot = 0;
		uint64_t session = 0;
		uint64_t match = 0;
		uint32_t epoch = 0;
		Clock::time_point heard = Clock::now();
		Clock::time_point heartbeat = heard;
		Clock::time_point sent = heard;
		std::array<Stream, c_Channels> streams;
	};

	// Fixed big-endian fields. No cast from wire bytes to an aligned or padded host struct.
	static_assert(c_ForwardHeaderBytes == c_Forward.size() + sizeof(uint64_t));
	static_assert(c_LinkHeaderBytes == c_Magic.size() + 5 + 2 * sizeof(uint64_t) + 3 * sizeof(uint32_t));

	template <typename T> void Append(std::string& wire, T number) {
		for (size_t i = sizeof(T); i > 0; --i) {
			wire.push_back(static_cast<char>(number >> (8 * (i - 1))));
		}
	}

	template <typename T> T Read(std::string_view& wire) {
		T number = 0;
		for (size_t i = 0; i < sizeof(T); ++i) {
			number = (number << 8) | static_cast<uint8_t>(wire[i]);
		}
		wire.remove_prefix(sizeof(T));
		return number;
	}

	// Probes share the scoped prefix and carry a nonce in place of sequence and ack.
	std::string Probe(int from, int to, const Peer& peer, uint64_t nonce, bool echo, bool timed = false) {
		std::string wire(c_Probe);
		Append<uint8_t>(wire, from);
		Append<uint8_t>(wire, to);
		Append<uint8_t>(wire, 0);
		Append<uint8_t>(wire, (timed ? 2 : 0) | echo);
		Append<uint8_t>(wire, 0);
		Append(wire, peer.session);
		Append(wire, peer.match);
		Append(wire, peer.epoch);
		Append(wire, nonce);
		return wire;
	}

	std::string Forward(const Peer& leg, std::string_view inner) {
		std::string wire(c_Forward);
		Append(wire, leg.session);
		wire += inner;
		return wire;
	}

	bool SendNow(int socket, const sockaddr_in& endpoint, std::string_view wire) {
#ifdef _WIN32
		constexpr int flags = 0; // NetSocket::OpenUDP sets FIONBIO.
#else
		constexpr int flags = MSG_DONTWAIT;
#endif
		const int size = static_cast<int>(wire.size());
		return sendto(socket, wire.data(), size, flags, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == size;
	}

	bool SameEndpoint(const sockaddr_in& a, const sockaddr_in& b) {
		return a.sin_family == b.sin_family && a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
	}
} // namespace

struct NetLinks::State {
	int local;
	int socket;
	Sender sender;
	InputObserver observeInput;
	bool switchDuringBurst = false;
	sockaddr_in service{};
	bool forceRelay = false;
	std::array<std::optional<NetLobbyServer::Reply>, 4> offers;
	std::array<std::optional<Peer>, 4> peers;
	size_t next = 0;
	int nextRecovery = 0;
	std::array<std::array<Traffic, 3>, 4> traffic{};
	double credit = c_Burst;
	Clock::time_point refilled = Clock::now();
	uint64_t datagramsSent = 0;
	uint64_t bytesSent = 0;
	size_t maxWireBytes = 0;
	uint64_t heartbeats = 0;
	std::optional<uint32_t> releaseEpoch;
	uint64_t nextMatch = 0;
	bool forwarding = true;
	Clock::duration longestSilence{};

	State(int localSlot, int ownedSocket): local(localSlot), socket(ownedSocket) {}
	~State() { NetSocket::Close(socket); }

	Peer* Find(int slot) {
		return slot >= 0 && slot < 4 && peers[slot] ? &*peers[slot] : nullptr;
	}

	// All paths, including forwarded packets and probes, share this socket's upload budget.
	bool Write(Peer& peer, Route path, const sockaddr_in& endpoint, std::string_view wire, bool bulk = false) {
		const auto now = Clock::now();
		credit = std::min(c_Burst, credit + c_UploadPerSecond * std::chrono::duration<double>(now - std::exchange(refilled, now)).count());
		// A smaller direct packet must not spend credit while a relayed
		// recovery piece waits for its header to fit. Charge actual bytes below.
		const size_t required = bulk ? c_InteractiveReserve + c_MaxDatagramSize : wire.size();
		if (wire.size() > c_MaxDatagramSize || credit < required ||
		    !(sender ? sender(socket, endpoint, wire) : SendNow(socket, endpoint, wire))) {
			return false;
		}
		credit -= wire.size();
		auto& sent = traffic[peer.slot][static_cast<size_t>(path)];
		++sent.datagrams;
		sent.bytes += wire.size();
		longestSilence = std::max(longestSilence, now - std::exchange(peer.sent, now));
		++datagramsSent;
		bytesSent += wire.size();
		maxWireBytes = std::max(maxWireBytes, wire.size());
		return true;
	}

	bool SendVia(Peer& peer, Route path, const std::string& wire, bool bulk = false) {
		if (path == Route::Direct) {
			const auto* endpoint = peer.routes.Direct();
			return endpoint && Write(peer, path, *endpoint, wire, bulk);
		}
		if (path == Route::Relay) {
			return !peer.routes.relayHeader.empty() && Write(peer, path, peer.routes.relay, peer.routes.relayHeader + wire, bulk);
		}
		Peer* host = Find(0);
		if (!peer.routes.viaHost || !host || peer.match != host->match || peer.epoch != host->epoch) {
			return false;
		}
		auto leg = host->routes.Preferred();
		if (leg == Route::Direct) {
			return Write(peer, path, *host->routes.Direct(), Forward(*host, wire));
		}
		return leg == Route::Relay && Write(peer, path, host->routes.relay, host->routes.relayHeader + Forward(*host, wire));
	}

	// A local error can affect just one endpoint. A retry sent on a backup
	// can use the preferred path again, even before new-scope probes return.
	std::optional<Route> Fallback(const NetRoutes& routes, Route failed, Clock::time_point now) const {
		if (auto preferred = routes.Preferred(); preferred && preferred != failed) {
			return preferred;
		}
		if (auto backup = routes.Backup(now, true); backup && backup != failed) {
			return backup;
		}
		if (failed != Route::Direct && routes.Direct()) {
			return Route::Direct;
		}
		if (failed != Route::Host && routes.viaHost) {
			return Route::Host;
		}
		if (failed != Route::Relay && !routes.relayHeader.empty()) {
			return Route::Relay;
		}
		return std::nullopt;
	}

	// Sequence zero carries just a cumulative acknowledgement, also used as an idle heartbeat.
	bool Transmit(int slot, uint8_t channel, Outgoing* message = nullptr) {
		Peer& peer = *peers[slot];
		Stream& stream = peer.streams[channel];
		const bool retry = message && message->sequence <= stream.sent;
		const bool bulk = channel == static_cast<uint8_t>(Channel::Recovery);
		const auto now = Clock::now();
		auto path = !message && stream.oweAck ? stream.oweAck : peer.routes.Preferred();
		std::optional<Route> overlap;
		if (message && !bulk) {
			if (retry && path == message->lastPath) {
				if (auto alternate = peer.routes.Backup(now, true)) {
					path = alternate;
				} else if (channel == static_cast<uint8_t>(Channel::Control) && path == Route::Direct &&
				           !peer.routes.RTTMS() && !peer.routes.relayHeader.empty()) {
					// Before load/resume/return arrives the remote cannot echo
					// a new-scope probe. Try the authenticated relay on retry.
					path = Route::Relay;
				}
			} else if (!retry) {
				overlap = peer.routes.Backup(now, false);
			}
		}
		// Fresh input carries preceding records. A retry starts at the oldest
		// gap and packs adjacent sent records to avoid a round trip per loss.
		// Both use a single newest-first packet, never partial records.
		size_t copies = 0;
		if (message && channel == static_cast<uint8_t>(Channel::Input)) {
			const size_t offset = message->sequence - stream.outgoing.front().sequence;
			const size_t available = retry ? stream.sent - message->sequence : offset;
			size_t size = sizeof(uint16_t) + message->payload.size();
			while (copies < c_Copies && copies < available) {
				const size_t next = retry ? offset + copies + 1 : offset - copies - 1;
				size += sizeof(uint16_t) + stream.outgoing[next].payload.size();
				if (size > c_LinkPieceBytes) {
					break;
				}
				++copies;
			}
			if (retry) {
				message = &stream.outgoing[offset + copies];
			}
		}
		const uint32_t sequence = message ? message->sequence : 0;
		const std::string_view payload = message ? std::string_view(message->payload) : std::string_view{};
		const uint8_t count = static_cast<uint8_t>((payload.size() + c_LinkPieceBytes - 1) / c_LinkPieceBytes);
		uint8_t index = message ? message->nextPiece : 0;
		do {
			std::string wire(c_Magic);
			wire.reserve(c_LinkHeaderBytes + c_LinkPieceBytes);
			Append<uint8_t>(wire, local);
			Append<uint8_t>(wire, slot);
			Append(wire, channel);
			Append(wire, index);
			Append(wire, count);
			Append(wire, peer.session);
			Append(wire, peer.match);
			Append(wire, peer.epoch);
			Append(wire, sequence);
			Append(wire, stream.contiguous);
			if (copies) {
				wire[c_Magic.size() + 3] = static_cast<char>(copies);
				wire[c_Magic.size() + 4] = static_cast<char>(c_Redundant);
				const size_t offset = sequence - stream.outgoing.front().sequence;
				for (size_t i = 0; i <= copies; ++i) {
					const auto& record = stream.outgoing[offset - i].payload;
					Append<uint16_t>(wire, record.size());
					wire += record;
				}
			} else {
				wire += payload.substr(index * c_LinkPieceBytes, c_LinkPieceBytes);
			}
			if (path && !SendVia(peer, *path, wire, bulk)) {
				path = Fallback(peer.routes, *path, now);
				overlap.reset();
				if (path && !SendVia(peer, *path, wire, bulk)) {
					path.reset();
				}
			}
			if (!path) {
				if (message) {
					message->nextPiece = index;
				}
				return false;
			}
			const bool duplicate = overlap && SendVia(peer, *overlap, wire);
			if (message) {
				const size_t offset = sequence - stream.outgoing.front().sequence;
				for (size_t i = 0; i <= copies; ++i) {
					auto& record = stream.outgoing[offset - i];
					record.singlePath &= !duplicate && (!record.lastPath || record.lastPath == path);
					record.lastPath = path;
					record.measurable = !i && !retry && !duplicate && count == 1;
					if (retry && index + 1 == count) {
						record.sent = now;
					}
				}
			}
			if (message && channel == static_cast<uint8_t>(Channel::Input)) {
				++traffic[slot][static_cast<size_t>(*path)].inputs;
				if (duplicate) {
					++traffic[slot][static_cast<size_t>(*overlap)].inputs;
				}
				if (observeInput) {
					observeInput(slot, *path, sequence, index, retry, duplicate);
					// Simulate failure after the first piece. Keep the sequence,
					// remaining fragments and ACK state on the same logical link.
					if (switchDuringBurst && slot == 2 && count > 1 && !index && !retry) {
						switchDuringBurst = false;
						path = peer.routes.Choose(now, true);
						overlap.reset();
					}
				}
			}
		} while (++index < count);
		if (message) {
			message->nextPiece = 0;
			if (bulk) {
				// Advance only on a successful send. Flush can run several
				// times before the shared budget refills by one piece.
				nextRecovery = (slot + 1) % 4;
			}
		}
		// A retransmission may be discarded as a duplicate, including its piggybacked ack.
		if (!sequence || (sequence > stream.sent && stream.oweAck == path)) {
			stream.oweAck.reset();
		}
		return true;
	}
};

NetLinks::NetLinks(int localSlot, int ownedSocket): m_State(std::make_unique<State>(localSlot, ownedSocket)) {}
NetLinks::~NetLinks() = default;
NetLinks::NetLinks(NetLinks&&) noexcept = default;
NetLinks& NetLinks::operator=(NetLinks&&) noexcept = default;

bool NetLinks::Bind(int slot, const sockaddr_in& endpoint, uint64_t session, uint64_t match, uint32_t epoch) {
	const int local = m_State->local;
	if (slot < 0 || slot >= 4 || local < 0 || local >= 4 || (slot == 0) == (local == 0) || !session || endpoint.sin_family != AF_INET || !endpoint.sin_port) {
		return false;
	}
	for (int i = 0; i < 4; ++i) {
		if (i != slot && m_State->peers[i] && m_State->peers[i]->session == session) {
			return false;
		}
	}
	auto& peer = m_State->peers[slot];
	if (!peer || peer->session != session || peer->match != match || peer->epoch != epoch) {
		if (!slot) {
			RemovePairs();
			m_State->nextMatch = 0;
			m_State->releaseEpoch.reset();
		}
		peer.emplace();
		peer->slot = slot;
		peer->session = session;
		peer->match = match;
		peer->epoch = epoch;
	}
	// Bind follows the existing lobby admission handshake. A subsequent SetRelay
	// transfers this initial endpoint to the service path.
	if (!peer->routes.FindDirect(endpoint) && !SameEndpoint(peer->routes.relay, endpoint)) {
		peer->routes = {};
		peer->routes.direct[0] = {endpoint, true};
	}
	return true;
}

bool NetLinks::BindPair(int slot, uint64_t session, uint64_t match, uint32_t epoch) {
	const int local = m_State->local;
	if (slot <= 0 || slot >= 4 || local <= 0 || local >= 4 || slot == local || !session || !match || epoch == c_ReturnEpoch) {
		return false;
	}
	const Peer* host = m_State->Find(0);
	if (host && (host->match != match || host->epoch != epoch)) {
		return false;
	}
	if (auto* peer = m_State->Find(slot)) {
		return peer->session == session && peer->match == match && peer->epoch == epoch;
	}
	for (const auto& peer: m_State->peers) {
		if (peer && peer->session == session) {
			return false;
		}
	}
	Peer& peer = m_State->peers[slot].emplace();
	peer.slot = slot;
	peer.session = session;
	peer.match = match;
	peer.epoch = epoch;
	peer.routes.viaHost = host != nullptr;
	return true;
}

bool NetLinks::AddPath(int slot, Route path, const sockaddr_in& endpoint) {
	auto* peer = m_State->Find(slot);
	if (!peer) {
		return false;
	}
	if (path == Route::Host) {
		// Never use a caller-supplied forwarding address.
		const Peer* host = m_State->Find(0);
		return peer->routes.viaHost && host && (!endpoint.sin_port || SameEndpoint(host->routes.relay, endpoint) ||
		       (host->routes.Direct() && SameEndpoint(*host->routes.Direct(), endpoint)));
	}
	if (endpoint.sin_family != AF_INET || !endpoint.sin_port) {
		return false;
	}
	if (path == Route::Direct) {
		return !SameEndpoint(peer->routes.relay, endpoint) && peer->routes.AddDirect(endpoint);
	}
	if (path != Route::Relay || peer->routes.FindDirect(endpoint)) {
		return false;
	}
	if (!SameEndpoint(peer->routes.relay, endpoint)) {
		peer->routes.Forget(Route::Relay);
		peer->routes.relayHeader.clear();
		peer->routes.relay = endpoint;
	}
	return true;
}

const sockaddr_in* NetLinks::DirectEndpoint(int slot) const {
	const auto* peer = m_State->Find(slot);
	return peer ? peer->routes.Direct() : nullptr;
}

void NetLinks::RemovePairs() {
	m_State->forwarding = false;
	m_State->offers = {};
	if (m_State->local) {
		for (int slot = 1; slot < 4; ++slot) {
			m_State->peers[slot].reset();
		}
	}
}

bool NetLinks::SetRelay(int slot, std::string_view token, std::string_view key) {
	auto* peer = m_State->Find(slot);
	auto header = NetLobbyServer::RelayHeader(token, key);
	if (!peer || header.empty()) {
		return false;
	}
	auto& routes = peer->routes;
	if (!routes.relay.sin_port) {
		if ((m_State->local && slot) || !routes.direct[0].proven) {
			return false;
		}
		routes.relay = routes.direct[0].endpoint;
		routes.direct[0] = {};
		routes.Forget(Route::Direct);
	}
	if (routes.relayHeader != header) {
		routes.Forget(Route::Relay);
		routes.relayHeader = std::move(header);
	}
	return true;
}

void NetLinks::SetService(const sockaddr_in& endpoint, bool forceRelay) {
	m_State->service = endpoint;
	m_State->forceRelay = forceRelay;
}

bool NetLinks::HasService() const { return m_State->service.sin_port != 0; }

void NetLinks::AddOffer(int slot, const NetLobbyServer::Reply& offer) {
	auto* peer = m_State->Find(slot);
	const auto& service = m_State->service;
	if (!peer || !service.sin_port || NetLobbyServer::RelayHeader(offer.Token, offer.Key).empty()) {
		return;
	}
	if (!m_State->forceRelay) {
		for (const auto& candidate: {offer.Public, offer.LAN}) {
			// A remote service must not be able to target local ports.
			if (!SameEndpoint(candidate, service) && (ntohl(candidate.sin_addr.s_addr) >> 24 != 127 || ntohl(service.sin_addr.s_addr) >> 24 == 127)) {
				AddPath(slot, Route::Direct, candidate);
			}
		}
	}
	auto& relay = peer->offer;
	if (relay.token != offer.Token || relay.key != offer.Key) {
		// Expired guest credentials may be replaced. Leave all direct
		// candidates, forwarding and the logical streams intact.
		if (!relay.token.empty()) {
			peer->routes.Forget(Route::Relay);
			peer->routes.relayHeader.clear();
		}
		relay = {offer.Token, offer.Key, false, Clock::now() + 500ms};
	}
}

bool NetLinks::TakeOffer(uint64_t revision, NetLobbyServer::Reply& offer) {
	for (auto& pending: m_State->offers) {
		// A service notice may overtake P1's reliable binding or renewal.
		if (pending && pending->Revision <= revision) {
			offer = std::move(*pending);
			pending.reset();
			return true;
		}
	}
	return false;
}

bool NetLinks::IsRelayed(int slot) const {
	const auto* peer = m_State->Find(slot);
	return peer && peer->routes.Preferred() == Route::Relay;
}

void NetLinks::Unbind(int slot) {
	if (m_State->Find(slot)) {
		m_State->peers[slot].reset();
		if (!slot) {
			RemovePairs();
			m_State->nextMatch = 0;
			m_State->releaseEpoch.reset();
		}
	}
}

void NetLinks::Dismiss(int slot) {
	auto* peer = m_State->Find(slot);
	if (m_State->local || !peer) {
		return;
	}
	const auto& stream = peer->streams[static_cast<size_t>(Channel::Control)];
	const auto deadline = Clock::now() + std::chrono::milliseconds(160);
	bool queued = false;
	do {
		queued = queued || Send(slot, "removed", Channel::Control);
		Pump();
		if ((queued && stream.outgoing.empty()) || m_State->socket < 0) {
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	} while (Clock::now() < deadline);
	Unbind(slot);
}

void NetLinks::ExpectMatch(uint64_t match) {
	if (m_State->nextMatch != match) {
		m_State->offers = {};
	}
	m_State->nextMatch = match;
}

std::chrono::milliseconds NetLinks::LongestSilence() const {
	return std::chrono::duration_cast<std::chrono::milliseconds>(m_State->longestSilence);
}

void NetLinks::SetScope(uint64_t match, uint32_t epoch) {
	m_State->forwarding = match && epoch != c_ReturnEpoch;
	if (m_State->local) {
		for (int slot = 1; slot < 4; ++slot) {
			if (auto* pair = m_State->Find(slot); pair && (pair->match != match || epoch == c_ReturnEpoch)) {
				Unbind(slot);
			}
		}
	}
	m_State->longestSilence = {};
	m_State->nextMatch = 0;
	m_State->releaseEpoch.reset();
	for (auto& peer: m_State->peers) {
		if (peer) {
			peer->sent = Clock::now();
		}
		if (peer && (peer->match != match || peer->epoch != epoch)) {
			peer->match = match;
			peer->epoch = epoch;
			peer->streams = {};
			peer->routes.ResetMeasurements();
			// A new scope needs fresh measurements even on healthy paths.
			peer->offer.next = Clock::now() + 500ms;
			for (auto& candidate: peer->routes.direct) {
				candidate.nonce = 0;
				candidate.retry = {};
			}
		}
	}
}

void NetLinks::ExpectRelease(uint32_t epoch) {
	if (auto* peer = m_State->Find(0); peer && epoch < c_ReturnEpoch && epoch == peer->epoch + 1) {
		m_State->releaseEpoch = epoch;
	}
}

void NetLinks::ExpectReturn() {
	if (auto* peer = m_State->Find(0); peer && peer->match && peer->epoch != c_ReturnEpoch) {
		m_State->releaseEpoch = c_ReturnEpoch;
	}
}

bool NetLinks::AwaitingRelease() const { return m_State->releaseEpoch.has_value(); }

uint64_t NetLinks::Heartbeats() const { return m_State->heartbeats; }

NetLinks::Clock::time_point NetLinks::LastHeard(int slot) const {
	const Peer* peer = m_State->Find(slot);
	return peer ? peer->heard : Clock::time_point{};
}

NetLinks::Traffic NetLinks::SentVia(int slot, Route path) const {
	return m_State->traffic.at(slot).at(static_cast<size_t>(path));
}

void NetLinks::ResetTraffic() {
	m_State->traffic = {};
	m_State->datagramsSent = 0;
	m_State->bytesSent = 0;
	m_State->maxWireBytes = 0;
}

uint64_t NetLinks::DatagramsSent() const { return m_State->datagramsSent; }

size_t NetLinks::MaxWireBytes() const { return m_State->maxWireBytes; }

uint64_t NetLinks::BytesSent() const { return m_State->bytesSent; }

double NetLinks::RTTMS(int slot) const {
	const Peer* peer = m_State->Find(slot);
	return peer ? peer->routes.RTTMS() : 0.0;
}

bool NetLinks::Send(int slot, std::string_view payload, Channel channel) {
	Peer* peer = m_State->Find(slot);
	if (!peer || (m_State->local && slot && channel != Channel::Input) || static_cast<size_t>(channel) >= c_Channels ||
	    payload.empty() || payload.size() > c_MaxPieces * c_LinkPieceBytes) {
		return false;
	}
	Stream& stream = peer->streams[static_cast<size_t>(channel)];
	if (stream.outgoing.size() >= c_Window || stream.queued == UINT32_MAX) {
		return false;
	}
	stream.outgoing.push_back({++stream.queued, std::string(payload)});
	return true;
}

bool NetLinks::Accept(int slot, std::string_view wire) {
	Peer* peer = m_State->Find(slot);
	if (!peer) {
		return false;
	}
	const auto& routes = peer->routes;
	if (!routes.relayHeader.empty() && wire.starts_with(routes.relayHeader)) {
		return Receive(slot, Route::Relay, wire.substr(routes.relayHeader.size()));
	}
	return routes.Direct() && Receive(slot, Route::Direct, wire);
}

bool NetLinks::Receive(int slot, Route path, std::string_view wire) {
	Peer* peer = m_State->Find(slot);
	const bool forwarded = wire.starts_with(c_Forward);
	if (forwarded) {
		if (wire.size() < c_ForwardHeaderBytes || (m_State->local && slot) || !peer->match || peer->epoch == c_ReturnEpoch) {
			return false;
		}
		wire.remove_prefix(c_Forward.size());
		if (Read<uint64_t>(wire) != peer->session) {
			return false;
		}
	}
	// Only a single, bounded link datagram is legal inside the envelope.
	const bool probe = wire.size() == c_LinkHeaderBytes && wire.starts_with(c_Probe);
	if (wire.size() < c_LinkHeaderBytes || wire.size() > c_LinkHeaderBytes + c_LinkPieceBytes || (!probe && !wire.starts_with(c_Magic))) {
		return false;
	}
	const auto inner = wire;
	wire.remove_prefix(c_Magic.size());
	const auto sender = Read<uint8_t>(wire);
	const auto target = Read<uint8_t>(wire);
	const auto channel = Read<uint8_t>(wire);
	const auto index = Read<uint8_t>(wire);
	const auto count = Read<uint8_t>(wire);
	const auto session = Read<uint64_t>(wire);
	const auto match = Read<uint64_t>(wire);
	const auto epoch = Read<uint32_t>(wire);
	if (probe && (channel || count || (index != 2 && index != 3))) {
		return false;
	}
	if (forwarded) {
		if (!sender || !target || sender == target || channel != static_cast<uint8_t>(Channel::Input) ||
		    !session || match != peer->match || epoch != peer->epoch) {
			return false;
		}
		if (!m_State->local) {
			// Check both live roster entries and replace only the outer session.
			// Neither host leg acknowledges or queues the inner sequence.
			Peer* destination = m_State->Find(target);
			if (!m_State->forwarding || sender != slot || !destination || destination->match != match || destination->epoch != epoch) {
				return false;
			}
			auto leg = destination->routes.Preferred();
			return leg && m_State->SendVia(*destination, *leg, Forward(*destination, inner));
		}
		peer = m_State->Find(sender);
		if (!peer || !peer->routes.viaHost) {
			return false;
		}
		slot = sender;
		path = Route::Host;
	}
	if (sender != slot || target != m_State->local || session != peer->session || channel >= c_Channels ||
	    (m_State->local && slot && channel != static_cast<uint8_t>(Channel::Input))) {
		return false;
	}
	if (probe) {
		const auto id = Read<uint64_t>(wire);
		if (!id || match != peer->match || epoch != peer->epoch) {
			return false;
		}
		// Probes measure the path but never move the game progress or silence deadlines.
		return index == 3 ? peer->routes.Echo(path, id, Clock::now())
		                  : m_State->SendVia(*peer, path, Probe(m_State->local, slot, *peer, id, true, true));
	}
	const auto sequence = Read<uint32_t>(wire);
	const auto ack = Read<uint32_t>(wire);
	if (match != peer->match) {
		// Keep retransmitting the lobby confirmation until this exact release.
		if (slot || !match || match != m_State->nextMatch || epoch || channel != static_cast<uint8_t>(Channel::Control) ||
		    sequence != 1 || ack || count != 1 || index || wire != "load") {
			return false;
		}
		SetScope(match, 0);
	}
	if (epoch != peer->epoch) {
		// Keep retrying the old verdict until P1 has it. Only a scoped
		// release can switch us, even if later traffic overtakes it.
		if (slot != 0 || m_State->releaseEpoch != epoch || channel != static_cast<uint8_t>(Channel::Control) ||
		    sequence != 1 || ack || count != 1 || index || wire != (epoch == c_ReturnEpoch ? "return" : "resume")) {
			return false;
		}
		SetScope(peer->match, epoch);
	}
	Stream& stream = peer->streams[channel];
	if (ack > stream.sent) {
		return false;
	}
	if (sequence == 0) {
		if (index || count || !wire.empty()) {
			return false;
		}
	} else {
		const bool redundant = count == c_Redundant;
		if (redundant ? (channel != static_cast<uint8_t>(Channel::Input) || !index || index > c_Copies || sequence <= index)
		              : (count > c_MaxPieces || index >= count || wire.empty() || (index + 1 < count && wire.size() != c_LinkPieceBytes))) {
			return false;
		}
		if (sequence <= stream.contiguous) {
			stream.oweAck = path; // The original acknowledgement may have been lost.
			return false;
		}
		if (sequence - stream.taken > c_Window) {
			return false;
		}
		if (redundant) {
			// Validate the entire packet before creating any entries. A repeated
			// sequence cannot overwrite a fragment or a different complete record.
			std::array<std::string_view, c_Copies + 1> records;
			for (uint32_t i = 0; i <= index; ++i) {
				if (wire.size() < sizeof(uint16_t)) {
					return false;
				}
				const auto length = Read<uint16_t>(wire);
				if (!length || wire.size() < length) {
					return false;
				}
				records[i] = wire.substr(0, length);
				wire.remove_prefix(length);
				auto existing = stream.incoming.find(sequence - i);
				if (existing != stream.incoming.end() && (existing->second.count != 1 || existing->second.pieces[0] != records[i])) {
					return false;
				}
			}
			if (!wire.empty()) {
				return false;
			}
			// A later packet may have supplied the primary record but
			// missed this packet's oldest copy. Keep original arrival times.
			bool added = false;
			for (uint32_t i = 0; i <= index && sequence - i > stream.contiguous; ++i) {
				auto [entry, inserted] = stream.incoming.try_emplace(sequence - i);
				if (!inserted) {
					continue;
				}
				added = true;
				auto& incoming = entry->second;
				incoming.count = incoming.received = 1;
				incoming.pieces[0] = records[i];
				incoming.arrived = Clock::now();
			}
			if (!added) {
				return false;
			}
		} else {
			Incoming& incoming = stream.incoming[sequence];
			if ((incoming.count && incoming.count != count) || !incoming.pieces[index].empty()) {
				return false;
			}
			incoming.count = count;
			incoming.pieces[index] = wire;
			++incoming.received;
			incoming.arrived = Clock::now();
		}
		while (stream.contiguous < UINT32_MAX) {
			auto next = stream.incoming.find(stream.contiguous + 1);
			if (next == stream.incoming.end() || next->second.received != next->second.count) {
				break;
			}
			++stream.contiguous;
			stream.oweAck = path;
		}
	}
	while (!stream.outgoing.empty() && stream.outgoing.front().sequence <= ack) {
		const auto& delivered = stream.outgoing.front();
		if (delivered.sequence == ack && delivered.singlePath && delivered.lastPath == path && channel == static_cast<uint8_t>(Channel::Input)) {
			peer->routes.Delivered(path);
			if (delivered.measurable) {
				const auto now = Clock::now();
				peer->routes.Sample(path, std::chrono::duration<double, std::milli>(now - delivered.firstSent).count(), false, now);
			}
		}
		stream.outgoing.pop_front();
	}
	peer->heard = Clock::now();
	return true;
}

std::optional<NetLinks::Packet> NetLinks::Take() { return TakeNext(std::nullopt); }
std::optional<NetLinks::Packet> NetLinks::Take(Channel channel) { return TakeNext(channel); }

std::optional<NetLinks::Packet> NetLinks::TakeNext(std::optional<Channel> channel) {
	// Rotate across peers and channels even if a single stream is continuously full.
	const size_t streams = m_State->peers.size() * c_Channels;
	for (size_t i = 0; i < streams; ++i) {
		const size_t index = m_State->next;
		m_State->next = (index + 1) % streams;
		const int slot = static_cast<int>(index % 4);
		Peer* peer = m_State->Find(slot);
		if (!peer || (channel && static_cast<size_t>(*channel) != index / 4)) {
			continue;
		}
		Stream& stream = peer->streams[index / 4];
		if (stream.taken < stream.contiguous) {
			auto message = stream.incoming.extract(++stream.taken);
			Packet result{slot, {}, message.mapped().arrived};
			for (size_t j = 0; j < message.mapped().count; ++j) {
				result.payload += message.mapped().pieces[j];
			}
			return result;
		}
	}
	return std::nullopt;
}

void NetLinks::ObserveInput(InputObserver observer, bool switchDuringBurst) {
	m_State->observeInput = std::move(observer);
	m_State->switchDuringBurst = switchDuringBurst;
}

void NetLinks::SetSender(Sender sender) {
	// Probes from admission did not traverse the simulated match path.
	// Invalidate outstanding IDs too, so queued echoes cannot seed its RTT.
	for (auto& peer: m_State->peers) {
		if (peer) {
			peer->routes.ResetMeasurements();
		}
	}
	m_State->sender = std::move(sender);
}

int NetLinks::Socket() const { return m_State->socket; }

bool NetLinks::AcceptFrom(const sockaddr_in& source, std::string_view wire) {
	if (NetLobbyServer::IsServerMessage(wire) && !wire.starts_with(NetLobbyServer::c_DataPrefix)) {
		if (!m_State->service.sin_port || !SameEndpoint(source, m_State->service)) {
			return false;
		}
		using Kind = NetLobbyServer::Reply::Kind;
		auto reply = NetLobbyServer::Parse(wire);
		if (reply.What == Kind::Pair) {
			const auto* host = m_State->Find(0);
			const bool prepared = m_State->nextMatch == reply.Match;
			if (!host || reply.PeerSlot == m_State->local || (!prepared && (!m_State->forwarding || host->match != reply.Match))) {
				return false;
			}
			auto& pending = m_State->offers[reply.PeerSlot];
			if (!pending || pending->Revision < reply.Revision) {
				pending = std::move(reply);
			}
			return true;
		}
		if (reply.What == Kind::RelayAsked || reply.What == Kind::Relayed) {
			for (auto& peer: m_State->peers) {
				if (peer && peer->offer.token == reply.Token) {
					if (reply.What == Kind::RelayAsked) {
						peer->offer.requested = true;
						return true;
					}
					return AddPath(peer->slot, Route::Relay, source) && SetRelay(peer->slot, reply.Token, peer->offer.key);
				}
			}
		}
		return false;
	}
	for (int slot = 0; slot < 4; ++slot) {
		Peer* peer = m_State->Find(slot);
		if (!peer) {
			continue;
		}
		auto& routes = peer->routes;
		if (SameEndpoint(source, routes.relay) && !routes.relayHeader.empty() && wire.starts_with(routes.relayHeader)) {
			return Receive(slot, Route::Relay, wire.substr(routes.relayHeader.size()));
		}
		auto* candidate = routes.FindDirect(source);
		if (!candidate) {
			continue;
		}
		if (wire.size() == c_LinkHeaderBytes && wire.starts_with(c_Probe) && static_cast<uint8_t>(wire[7]) < 2) {
			auto header = wire.substr(c_Probe.size());
			if (Read<uint8_t>(header) != slot || Read<uint8_t>(header) != m_State->local || Read<uint8_t>(header)) {
				continue;
			}
			const auto echo = Read<uint8_t>(header);
			if (echo > 1 || Read<uint8_t>(header) || Read<uint64_t>(header) != peer->session ||
			    Read<uint64_t>(header) != peer->match || Read<uint32_t>(header) != peer->epoch) {
				return false;
			}
			const auto nonce = Read<uint64_t>(header);
			if (!echo) {
				// Our first challenge can beat P1's offer to this guest. Now
				// that the peer is listening, allow one immediate retry. A
				// matching echo in this batch will cancel it before Flush.
				if (nonce && candidate->nonce && candidate->firstChallenge) {
					candidate->retry = {};
				}
				return nonce && m_State->Write(*peer, Route::Direct, source, Probe(m_State->local, slot, *peer, nonce, true));
			}
			if (!candidate->Confirm(nonce)) {
				return false;
			}
			// A first-try challenge also measures the direct path during setup.
			const auto now = Clock::now();
			if (candidate->firstChallenge && now - *candidate->firstChallenge < 250ms && routes.Direct() == &candidate->endpoint) {
				routes.Sample(Route::Direct, std::chrono::duration<double, std::milli>(now - *candidate->firstChallenge).count(), false, now);
			}
			return true;
		}
		if (candidate->proven && Receive(slot, Route::Direct, wire)) {
			return true;
		}
	}
	return false;
}

void NetLinks::Pump() {
	if (m_State->socket < 0) {
		return;
	}
	// A byte beyond the limit distinguishes a truncated datagram from an exact fit.
	char buffer[c_MaxDatagramSize + 1];
	for (size_t i = 0; i < 256; ++i) {
		sockaddr_in source{};
		socklen_t size = sizeof(source);
		const int bytes = NetSocket::ReceiveNow(m_State->socket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&source), &size);
		if (bytes < 0) {
			if (NetSocket::WasRefused()) {
				continue;
			}
			break;
		}
		AcceptFrom(source, {buffer, static_cast<size_t>(bytes)});
	}
	Flush();
}

void NetLinks::Flush() {
	const auto now = Clock::now();
	for (int slot = 0; slot < 4; ++slot) {
		Peer* peer = m_State->Find(slot);
		if (!peer) {
			continue;
		}
		for (auto& candidate: peer->routes.direct) {
			if (candidate.Challenge(now)) {
				m_State->Write(*peer, Route::Direct, candidate.endpoint, Probe(m_State->local, slot, *peer, candidate.nonce, false));
			}
		}
		for (Route path: {Route::Direct, Route::Host, Route::Relay}) {
			if (auto id = peer->routes.ProbeDue(path, now)) {
				if (!m_State->SendVia(*peer, path, Probe(m_State->local, slot, *peer, id, false, true))) {
					peer->routes.ProbeUnsent(path);
				}
			}
		}
		const bool setup = peer->match && !peer->epoch && !peer->streams[static_cast<size_t>(Channel::Input)].queued;
		const auto selected = peer->routes.Choose(now, false, setup);
		auto& offer = peer->offer;
		// During admission the guest alone decides when punching has failed.
		if (!offer.key.empty() && now >= offer.next && ((peer->match && m_State->forwarding) || offer.requested)) {
			// Request standby on demand. A refusal never affects admission.
			const double rtt = peer->routes.RTTMS();
			const bool need = !rtt || (peer->routes.relayHeader.empty() && (offer.requested || selected == Route::Host || rtt > 80));
			if (need && m_State->Write(*peer, Route::Relay, m_State->service, NetLobbyServer::Relay(offer.key))) {
				offer.next = now + offer.retry;
				offer.retry = std::min(5000ms, 2 * offer.retry);
			}
		}
	}
	// Drain interactive traffic across every peer before starting any bulk transfer.
	for (uint8_t channel = 0; channel < c_Channels; ++channel) {
		const bool recovery = channel == static_cast<uint8_t>(Channel::Recovery);
		const int start = recovery ? m_State->nextRecovery : 0;
		for (int offset = 0; offset < 4; ++offset) {
			const int slot = (start + offset) % 4;
			Peer* peer = m_State->Find(slot);
			if (!peer) {
				continue;
			}
			Stream& stream = peer->streams[channel];
			// Retry just the first gap. Allow fresh traffic a separate bounded burst per stream.
			if (!stream.outgoing.empty()) {
				Outgoing& first = stream.outgoing.front();
				// Three recovery streams retrying 1 KiB every 20 ms can drown a
				// shared uplink. Space retries across gaps too, even when an ACK
				// exposes another old piece. At 350 ms all three use under 10 KiB/s,
				// leaving the paced transfer and heartbeats room on a 64 KiB/s link.
				// Use the measured route RTT (zero before any sample). A cumulative recovery
				// ACK can include the time spent waiting for several earlier losses.
				const double delay = 1.5 * RTTMS(slot);
				const auto retry = std::chrono::milliseconds(static_cast<int>(recovery ? std::clamp(delay, 350.0, 1500.0) : std::clamp(delay, 20.0, 500.0)));
				if (first.sequence <= stream.sent && now - first.sent >= retry && (!recovery || now >= stream.nextRecoveryRetry)) {
					if (!m_State->Transmit(slot, channel, &first)) {
						continue;
					}
					if (recovery) {
						stream.nextRecoveryRetry = now + retry;
					}
				}
			}
			size_t budget = c_MaxPieces;
			for (Outgoing& message: stream.outgoing) {
				if (message.sequence <= stream.sent) {
					continue;
				}
				const size_t pieces = (message.payload.size() + c_LinkPieceBytes - 1) / c_LinkPieceBytes;
				if (pieces > budget || !m_State->Transmit(slot, channel, &message)) {
					break;
				}
				budget -= pieces;
				stream.sent = message.sequence;
				message.firstSent = message.sent = now;
			}
			const bool heartbeat = (!m_State->local || !slot) && channel == static_cast<uint8_t>(Channel::Control) && now - peer->heartbeat >= c_Heartbeat;
			if (stream.oweAck || heartbeat) {
				const bool sent = m_State->Transmit(slot, channel);
				if (sent && heartbeat) {
					peer->heartbeat = now;
					++m_State->heartbeats;
				}
			}
		}
	}
}
