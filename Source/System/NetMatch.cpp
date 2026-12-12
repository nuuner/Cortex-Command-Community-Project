#include "NetMatch.h"
#include "NetFragments.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <format>
#include <random>
#include <thread>

#include "NetSocket.h"

using namespace RTE;

namespace {
	using Clock = NetLinks::Clock;
	constexpr Tick c_Window = 120;

	// Control links supply the match, epoch and sender. The last byte identifies
	// a roster or the original input slot. Records may contain embedded zeros.
	std::string StopMessage(std::string_view kind, uint64_t revision, Tick tick, int value = 0) {
		return std::format("sync {} {:016x}{:016x}{}", kind, revision, tick, static_cast<char>(value));
	}

	uint64_t RandomID() {
		std::random_device device;
		return std::uniform_int_distribution<uint64_t>(1)(device);
	}

	bool ReadHex(std::string_view text, uint64_t& value) {
		const auto end = text.data() + text.size();
		auto result = std::from_chars(text.data(), end, value, 16);
		return result.ec == std::errc{} && result.ptr == end;
	}

	// One decision header and up to four parts. Pack small records in one
	// sequence. A large record gets its own sequence and normal fragmentation.
	std::vector<std::string> PackDecision(const Frame& frame, Tick delay, int slowSlot) {
		std::vector<std::string> packets;
		for (const auto& record: NetFrames::Encode(frame)) {
			if (packets.empty() || packets.back().size() + 2 + record.size() > NetFragments::c_LinkPieceBytes) {
				packets.emplace_back();
				packets.back().push_back(static_cast<char>(delay));
				packets.back().push_back(static_cast<char>(slowSlot + 1));
			}
			auto& packet = packets.back();
			packet.push_back(static_cast<char>(record.size() >> 8));
			packet.push_back(static_cast<char>(record.size()));
			packet += record;
		}
		return packets;
	}

	bool SameEndpoint(const sockaddr_in& a, const sockaddr_in& b) {
		return a.sin_port == b.sin_port && a.sin_addr.s_addr == b.sin_addr.s_addr;
	}

	void Send(int socket, const sockaddr_in& peer, const std::string& text) {
		sendto(socket, text.data(), static_cast<int>(text.size()), 0, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
	}
} // namespace

std::optional<NetLinks> NetMatch::ConnectTest(int socket, const std::string& address, int local, const Teams& teams, uint64_t& match) {
	NetLinks links(local, socket);
	std::string roster = "CC-test ";
	Mask active = 0;
	for (int slot = 0; slot < 4; ++slot) {
		roster += static_cast<char>('0' + teams[slot] + 1);
		if (teams[slot] >= 0) {
			active |= 1 << slot;
		}
	}
	const auto until = Clock::now() + std::chrono::seconds(120);
	char buffer[128];
	if (local != 0) {
		const auto colon = address.rfind(':');
		addrinfo hints{};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_DGRAM;
		addrinfo* found = nullptr;
		if (colon == std::string::npos || getaddrinfo(address.substr(0, colon).c_str(), address.substr(colon + 1).c_str(), &hints, &found) != 0 || !found) {
			return {};
		}
		const auto host = *reinterpret_cast<const sockaddr_in*>(found->ai_addr);
		freeaddrinfo(found);
		const auto session = RandomID();
		const auto hello = std::format("{} {} {:016x}", roster, local, session);
		const auto welcome = hello + " ";
		while (Clock::now() < until) {
			Send(socket, host, hello);
			if (NetSocket::WaitToReceive(socket, 100)) {
				sockaddr_in source{};
				socklen_t size = sizeof(source);
				int bytes = NetSocket::ReceiveNow(socket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&source), &size);
				std::string_view reply(buffer, std::max(bytes, 0));
				if (SameEndpoint(host, source) && reply.starts_with(welcome) && ReadHex(reply.substr(welcome.size()), match) && match && links.Bind(0, host, session, match)) {
					links.Send(0, "joined", Channel::Control);
					links.Pump();
					return links;
				}
			}
		}
		return {};
	}

	match = RandomID();
	Mask joined = 1;
	std::array<sockaddr_in, 4> endpoints{};
	std::array<uint64_t, 4> sessions{};
	// The host repeats a welcome for the same endpoint and session until a scoped
	// confirmation arrives. Other requests can neither take the slot nor move it.
	while (Clock::now() < until && joined != active) {
		if (!NetSocket::WaitToReceive(socket, 100)) {
			continue;
		}
		sockaddr_in source{};
		socklen_t size = sizeof(source);
		int bytes = NetSocket::ReceiveNow(socket, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&source), &size);
		std::string_view wire(buffer, std::max(bytes, 0));
		for (int slot = 1; slot < 4; ++slot) {
			if (!(active & (1 << slot)) || (joined & (1 << slot))) {
				continue;
			}
			if (sessions[slot] && SameEndpoint(endpoints[slot], source) && links.Accept(slot, wire)) {
				if (auto packet = links.Take(Channel::Control); packet && packet->payload == "joined") {
					joined |= 1 << packet->slot;
				}
				break;
			}
			auto hello = std::format("{} {} ", roster, slot);
			uint64_t session;
			if (!wire.starts_with(hello) || !ReadHex(wire.substr(hello.size()), session) || !session) {
				continue;
			}
			if (!sessions[slot] && std::none_of(endpoints.begin(), endpoints.end(), [&](const auto& peer) { return SameEndpoint(peer, source); }) && links.Bind(slot, source, session, match)) {
				sessions[slot] = session;
				endpoints[slot] = source;
			}
			if (sessions[slot] == session && SameEndpoint(endpoints[slot], source)) {
				Send(socket, source, std::format("{} {:016x}", wire, match));
			}
		}
	}
	if (joined != active) {
		return {};
	}
	links.Pump();
	return links;
}

NetMatch::NetMatch(NetLinks&& links, Mask active, int local, uint64_t match):
    m_Links(std::move(links)), m_Frames(active, 1), m_Local(local), m_ControlPeers(local ? 1 : active & ~1), m_InputPeers(active & ~(1 << local)) {
	if (std::popcount(active) == 2) {
		m_Mesh.emplace(local, active, match);
	}
}

void NetMatch::Broadcast(std::string_view text) {
	for (int slot = 0; slot < 4; ++slot) {
		if (m_ControlPeers & (1 << slot)) {
			m_Outgoing[slot].emplace_back(Channel::Control, text);
		}
	}
}

void NetMatch::Loaded(uint64_t agreement) {
	m_Agreement = std::format("loaded {:016x}", agreement);
	// Queue the local agreement before processing a peer's possible mismatch.
	for (int slot = 0; slot < 4; ++slot) {
		if ((m_ControlPeers & (1 << slot)) && !m_Links.Send(slot, m_Agreement, Channel::Control)) {
			m_Outgoing[slot].emplace_back(Channel::Control, m_Agreement);
		}
	}
}

void NetMatch::Start(Tick delay) {
	if (delay < 1 || delay > 30 || (m_InitialDelay && delay != m_InitialDelay)) {
		m_Error = "Invalid initial input delay.";
	} else if (!m_InitialDelay) {
		m_InitialDelay = m_Target = m_Delay = delay;
		m_CancelRequestedAt.reset();
		m_LastProgress = Clock::now();
		if (!m_Local) {
			Broadcast(std::format("start {:x} {:02}", m_InputPeers | 1, delay));
		}
	}
}

void NetMatch::Submit(Tick inputTick, const Lines& lines, Tick update, uint64_t hash, bool slow) {
	if (m_Mesh && !ReleasedForPlay()) {
		return;
	}
	m_Update = update;
	m_Hashes[m_Local][update] = {hash, m_LastDigest};
	m_States[m_Local] = hash;
	m_Slow[m_Local] = slow;
	Broadcast(std::format("hash {:016x} {:016x}{}{:016x}", update, hash, slow ? '1' : '0', m_LastDigest));
	SubmitLines(inputTick, lines);
}

void NetMatch::SubmitLines(Tick inputTick, const Lines& lines) {
	// Fill the initial delay and any gaps left by delay growth.
	while (m_Submitted < inputTick) {
		++m_Submitted;
		const Lines empty;
		const auto& input = m_Submitted == inputTick ? lines : empty;
		if (m_Mesh) {
			Contribution contribution{m_Submitted, input};
			if (!m_Local) {
				m_Target = m_Rule.GetNextDelay(m_Submitted, m_Target, m_Wanted);
				contribution.delay = m_Target;
				const auto slow = std::find(m_Slow.begin(), m_Slow.end(), true);
				contribution.slowSlot = slow == m_Slow.end() ? -1 : static_cast<int>(slow - m_Slow.begin());
			}
			if (m_Frames.Submit(m_Local, contribution)) {
				const auto record = NetFrames::Encode(contribution);
				for (int slot = 0; slot < 4; ++slot) {
					if (m_InputPeers & (1 << slot)) {
						m_Outgoing[slot].emplace_back(Channel::Input, record);
					}
				}
				continue;
			}
		} else if (m_Local == 0) {
			if (m_Frames.Submit(0, m_Submitted, input)) {
				continue;
			}
		} else if (auto record = NetFrames::EncodeInput(m_Submitted, input); !record.empty()) {
			m_Outgoing[0].emplace_back(Channel::Input, std::move(record));
			continue;
		}
		m_Error = "Input exceeds the frame limits.";
		return;
	}
}

void NetMatch::BeginStop(uint64_t revision, Mask survivors) {
	m_Stop.Begin(revision, survivors);
	m_Stop.Report(m_Local, revision, Next());
	m_Boundary = 0;
	m_Arrivals = 0;
	m_Gaps = {};
	m_Requests = {};
	if (!m_Local) {
		Broadcast(StopMessage("stop", revision, 0, survivors));
	} else {
		// Old-roster records now come only from the survivors, via P1.
		for (int peer = 1; peer < 4; ++peer) {
			if ((m_InputPeers & ~survivors) & (1 << peer)) {
				m_Mesh->Remove(peer);
				m_Links.Unbind(peer);
				m_Outgoing[peer].clear();
			}
		}
		m_InputPeers &= survivors;
		Broadcast(StopMessage("report", revision, Next()));
	}
	m_LastProgress = Clock::now();
}

void NetMatch::AdvanceStop() {
	if (!m_Stop.Survivors()) {
		return;
	}
	if (!m_Local && !m_Boundary && m_Stop.Target()) {
		m_Boundary = *m_Stop.Target();
		Broadcast(StopMessage("target", m_Stop.Revision(), m_Boundary));
	}
	if (!m_Boundary || Next() != m_Boundary || m_Update != m_Boundary) {
		return;
	}
	// The ordered hash stream carries the state before this tick and the
	// previous frame digest. Arrival alone cannot bypass either comparison.
	if (!m_Stop.Arrived(m_Local) && (!m_ControlPeers || m_Compared[m_Local] == m_Boundary)) {
		m_Stop.Arrive(m_Local, m_Boundary, m_States[m_Local]);
		if (m_Local) {
			Broadcast(StopMessage("arrive", m_Stop.Revision(), m_Boundary));
		}
	}
	if (m_Local) {
		return;
	}
	for (int slot = 1; slot < 4; ++slot) {
		if ((m_Arrivals & (1 << slot)) && m_Compared[slot] == m_Boundary) {
			m_Stop.Arrive(slot, m_Boundary, m_States[slot]);
		}
	}
	if (m_Stop.Complete() && !m_Recovering) {
		if (m_NeedRecovery || m_Stop.Divergent()) {
			m_Recovering = true;
			Broadcast(StopMessage("recover", m_Stop.Revision(), m_Boundary));
		} else {
			ReleaseStop();
		}
	}
}

void NetMatch::ReleaseStop() {
	const auto survivors = m_Stop.Survivors();
	if (!m_Stop.Release(m_Stop.Revision(), m_Boundary, survivors)) {
		m_Error = "Incomplete stop agreement.";
		return;
	}
	const Mask removed = m_Frames.Active() & ~survivors;
	auto message = StopMessage("release", m_Stop.Revision(), m_Boundary, survivors);
	message.push_back(static_cast<char>(removed));
	for (int slot = 1; slot < 4; ++slot) {
		if (removed & (1 << slot)) {
			message.push_back(static_cast<char>(m_Reasons[slot].size()));
			message += m_Reasons[slot];
			m_Frames.Remove(slot, m_Reasons[slot]);
		}
	}
	if (!m_Local) {
		Broadcast(message);
	}
	m_Minimum = m_Boundary;
	m_GapTick = 0;
	if (!m_Recovering) {
		m_Boundary = 0;
	}
	m_Gaps = {};
	m_Requests = {};
	m_LastProgress = Clock::now();
}

bool NetMatch::BoundaryControl(int slot, std::string_view kind, std::string_view data) {
	uint64_t revision, number;
	if (data.size() < 33 || !ReadHex(data.substr(0, 16), revision) || !ReadHex(data.substr(16, 16), number) ||
	    number > static_cast<uint64_t>(Next() + c_Window)) {
		return false;
	}
	const Tick tick = static_cast<Tick>(number);
	const auto value = static_cast<uint8_t>(data[32]);
	data.remove_prefix(33);
	if (revision < m_Stop.Revision()) {
		return true;
	}
	if (m_Local && kind == "stop" && !tick && data.empty()) {
		if (revision == m_Stop.Revision()) {
			return true;
		}
		if (!(value & 1) || !(value & (1 << m_Local)) || (value & ~(m_InputPeers | (1 << m_Local)))) {
			return false;
		}
		BeginStop(revision, value);
		return true;
	}
	if (revision != m_Stop.Revision() || !tick) {
		return false;
	}
	if (m_Local && kind == "minimum" && data.empty()) {
		if (tick > Next()) {
			return false;
		}
		m_Minimum = std::max(m_Minimum, tick);
		return true;
	}
	if (kind == "gap" || kind == "ask" || kind == "copy" || kind == "repair") {
		return RepairControl(slot, kind, tick, value, data);
	}
	if (!m_Stop.Survivors()) {
		return kind == "release" || kind == "target" || kind == "report" || kind == "arrive";
	}
	if (!m_Local && kind == "report" && data.empty()) {
		return m_Stop.Report(slot, revision, tick);
	}
	if (m_Local && kind == "target" && data.empty() && m_Stop.SetTarget(tick)) {
		m_Boundary = tick;
		return true;
	}
	if (tick != m_Boundary) {
		return false;
	}
	if (!m_Local && kind == "arrive" && data.empty() && m_Stop.Reported(slot)) {
		m_Arrivals |= 1 << slot;
		return true;
	}
	if (!m_Local || !m_Stop.Arrived(m_Local)) {
		return false;
	}
	if (kind == "recover" && data.empty()) {
		m_Recovering = true;
		return true;
	}
	if (kind != "release" || value != m_Stop.Survivors() || data.empty() || (m_Recovering && !m_Resuming)) {
		return false;
	}
	const auto removed = static_cast<Mask>(data.front());
	data.remove_prefix(1);
	if (removed != (m_Frames.Active() & ~value)) {
		return false;
	}
	for (int guest = 1; guest < 4; ++guest) {
		if (removed & (1 << guest)) {
			if (data.empty() || data.front() <= 0 || data.front() > 80 || data.size() <= static_cast<size_t>(data.front())) {
				return false;
			}
			m_Reasons[guest] = data.substr(1, data.front());
			data.remove_prefix(1 + data.front());
		}
	}
	if (!data.empty()) {
		return false;
	}
	ReleaseStop();
	m_Released = m_Recovering;
	return true;
}

bool NetMatch::RepairControl(int slot, std::string_view kind, Tick tick, int origin, std::string_view data) {
	// Concurrent repairs can cross the release. A late copy for a removed
	// seat must still agree exactly with its retained old-roster frame.
	const bool known = m_Frames.Has(origin, tick);
	if (origin >= 4 || (!known && !(m_Frames.Active() & (1 << origin))) || Next() - tick > c_Window ||
	    (m_Stop.Survivors() && (!m_Boundary || tick >= m_Boundary))) {
		return false;
	}
	if (!m_Local && kind == "gap" && data.empty()) {
		// Reports follow the requester's pre-tick hash on the same link.
		const auto& hashes = m_Hashes[slot];
		if (origin == slot || tick != (hashes.empty() ? m_Compared[slot] : hashes.rbegin()->first)) {
			return false;
		}
		auto& gap = m_Gaps[slot];
		if (tick > gap.tick || (tick == gap.tick && gap.origin != origin)) {
			gap = {tick, origin};
		}
		return true;
	}
	int requester = m_Local;
	if (kind == "ask" || kind == "copy") {
		if (data.empty() || static_cast<uint8_t>(data.front()) >= 4) {
			return false;
		}
		requester = static_cast<uint8_t>(data.front());
		data.remove_prefix(1);
	}
	if (m_Local && kind == "ask" && data.empty()) {
		if (m_Stop.Survivors() ? !m_Frames.Applied(tick) : origin != m_Local) {
			return false;
		}
		m_Requests.insert({tick, origin, requester, m_Local});
		return true;
	}
	if (kind != (m_Local ? "repair" : "copy")) {
		return false;
	}
	const Request reply{tick, origin, requester, slot};
	const auto& gap = m_Gaps[requester];
	const bool requested = m_Local ? gap.tick == tick && gap.origin == origin : m_Requests.contains(reply);
	if (data.empty() || (!known && !requested)) {
		return false;
	}
	Tick accepted;
	if (!m_Frames.Accept({origin, std::string(data)}, &accepted) || accepted != tick) {
		return false;
	}
	if (!m_Local) {
		m_Requests.erase(reply);
	}
	if (!known) {
		if (m_Log) {
			m_Log(tick, origin);
		}
		m_LastProgress = Clock::now();
	}
	return true;
}

void NetMatch::Repair() {
	const bool catchingUp = m_Stop.Survivors();
	const auto revision = m_Stop.Revision();
	auto& local = m_Gaps[m_Local];
	if (local.tick && m_Frames.Has(local.origin, local.tick)) {
		local = {};
	}
	const auto now = Clock::now();
	if (m_GapTick != Next()) {
		m_GapTick = Next();
		m_GapSince = now;
	}
	// Give NetLinks a chance to retry the sequence over an alternate path
	// first. During catch-up a departed sender cannot retry.
	if (!m_Finishing && !local.tick && (!catchingUp || Next() < m_Boundary) && (catchingUp || now - m_GapSince >= std::chrono::milliseconds(250))) {
		for (int origin = 0; origin < 4; ++origin) {
			if (origin != m_Local && (m_Frames.Active() & (1 << origin)) && !m_Frames.Has(origin, Next())) {
				local = {Next(), origin};
				if (m_Local) {
					Broadcast(StopMessage("gap", revision, Next(), origin));
				}
				break;
			}
		}
	}
	while (!m_Requests.empty() && Next() - m_Requests.begin()->tick > c_Window) {
		m_Requests.erase(m_Requests.begin());
	}
	if (m_Local) {
		// The origin may still be sampling. Keep all pending requests,
		// including two from the same requester in one control batch.
		for (auto it = m_Requests.begin(); it != m_Requests.end() && m_Outgoing[0].size() < c_Window;) {
			if (!m_Frames.Has(it->origin, it->tick)) {
				++it;
				continue;
			}
			Broadcast(StopMessage("copy", revision, it->tick, it->origin) + static_cast<char>(it->requester) + m_Frames.Record(it->origin, it->tick));
			it = m_Requests.erase(it);
		}
		return;
	}
	for (int slot = 0; slot < 4; ++slot) {
		auto& gap = m_Gaps[slot];
		if (!gap.tick) {
			continue;
		}
		if (m_Frames.Has(gap.origin, gap.tick)) {
			if (slot && m_Outgoing[slot].size() >= c_Window) {
				continue;
			}
			if (slot) {
				m_Outgoing[slot].emplace_back(Channel::Control, StopMessage("repair", revision, gap.tick, gap.origin) + m_Frames.Record(gap.origin, gap.tick));
			}
			gap = {};
		} else if (gap.donor < 0 && gap.origin) {
			int donor = gap.origin;
			if (catchingUp) {
				for (donor = 1; donor < 4 && m_Stop.Reported(donor) <= gap.tick; ++donor) {}
				if (donor == 4) {
					m_Error = std::format("No survivor retained the input for P{} at tick {}.", gap.origin + 1, gap.tick);
					return;
				}
			}
			if (m_Outgoing[donor].size() >= c_Window) {
				continue;
			}
			gap.donor = donor;
			if (m_Requests.insert({gap.tick, gap.origin, slot, donor}).second) {
				m_Outgoing[donor].emplace_back(Channel::Control, StopMessage("ask", revision, gap.tick, gap.origin) + static_cast<char>(slot));
			}
		}
	}
}

void NetMatch::Freeze() {
	if (!m_Local && m_Mesh) {
		m_NeedRecovery = true;
		if (!m_Stop.Survivors()) {
			BeginStop(m_Stop.Revision() + 1, m_ControlPeers | 1);
		}
	} else if (!m_Local && !m_Boundary) {
		m_Boundary = m_Frames.Next();
		Broadcast(std::format("freeze {:016x}", m_Boundary));
	}
}

bool NetMatch::AtLeadLimit() const {
	return m_Mesh && !m_Stop.Survivors() && m_Frames.Next() - m_Minimum >= 60;
}

bool NetMatch::AtBoundary() const {
	if (m_Mesh) {
		return m_Recovering;
	}
	// Every submitted hash at this tick precedes the correction. Drain even
	// those of the matching guests before determining the final mismatch mask.
	return m_Boundary && m_Update == m_Boundary && m_Ready.empty() &&
	       (!m_ControlPeers || m_Compared[m_Local] == m_Update);
}

void NetMatch::NoteProgress() {
	const auto now = Clock::now();
	m_LastProgress = now;
	// Early finishers can wait longer than their own progress deadline on
	// another guest. Only real transfer progress warrants extending it.
	if (!m_Local && m_Boundary && now - m_LastNotice >= std::chrono::seconds(1)) {
		for (int slot = 1; slot < 4; ++slot) {
			if ((m_ControlPeers & (1 << slot)) && m_Outgoing[slot].empty()) {
				m_Outgoing[slot].emplace_back(Channel::Control, "recovering");
			}
		}
		m_LastNotice = now;
	}
}

void NetMatch::ExpectResume(bool rebuilt, int epoch) {
	m_ExpectResume = true;
	if (rebuilt) {
		m_Links.ExpectRelease(epoch);
	}
}

void NetMatch::Resume(uint64_t match, int epoch, const std::map<Tick, Lines>& pending) {
	if (epoch != m_Epoch) {
		m_Epoch = epoch;
		m_Links.SetScope(match, epoch);
		m_Outgoing = {};
		m_Hashes = {};
		m_Finished = 0;
		m_Frames.ResetPending(epoch);
		m_Through.fill(m_Boundary - 1);
		m_Submitted = m_Boundary - 1;
		m_IncomingTiming.reset();
		m_Rule.Reset();
		// Each sender still owns its uncommitted samples, including the sparse
		// ticks where a growing delay left a gap. Committed input is never replayed.
		for (const auto& [tick, lines]: pending) {
			SubmitLines(tick, lines);
		}
	}
	if (!m_Local && m_Mesh) {
		// NetLinks recognizes this first message in the new scope. The numbered
		// roster release follows it before any guest resumes simulation.
		Broadcast("resume");
		ReleaseStop();
	} else if (!m_Local) {
		Broadcast("resume");
		for (int slot = 1; slot < 4; ++slot) {
			if (m_Frames.Removed() & (1 << slot)) {
				Broadcast(std::format("drop {} {}", slot, m_Reasons[slot]));
			}
		}
	}
	m_NeedRecovery = m_Recovering = m_Resuming = false;
	m_ExpectResume = m_Released = false;
	m_Boundary = 0;
	m_Divergent = 0;
	NoteProgress();
}

void NetMatch::AbortRecovery() {
	if (!m_Local) {
		Broadcast("abort");
		for (auto end = Clock::now() + std::chrono::milliseconds(300); Clock::now() < end;) {
			Pump();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	m_Error = "Host verification failed.";
}

void NetMatch::DropGuest(int slot, std::string_view reason) {
	if (m_Local || slot < 1 || slot >= 4 || !(m_ControlPeers & (1 << slot))) {
		return;
	}
	if (!ReleasedForPlay()) {
		m_Error = std::format("P{} left before the match started.", slot + 1);
		return;
	}

	// Revoke the link now. The mesh still needs the old roster for catch-up.
	if (!m_Mesh) {
		m_Frames.Remove(slot, reason);
	}
	m_InputPeers &= ~(1 << slot);
	if (m_Mesh) {
		m_Mesh->Remove(slot);
	}
	m_ControlPeers &= ~(1 << slot);
	m_Loaded &= m_ControlPeers;
	m_Finished &= m_ControlPeers;
	m_Slow[slot] = false;
	m_Outgoing[slot].clear();
	m_Hashes[slot].clear();
	m_Reasons[slot] = reason.empty() ? "left the game" : reason.substr(0, 80);
	if (reason != "left the game") {
		m_Links.Dismiss(slot);
	} else {
		m_Links.Unbind(slot);
	}
	if (m_Mesh) {
		if (!m_Finishing) {
			BeginStop(m_Stop.Revision() + 1, m_ControlPeers | 1);
		}
	} else if (!m_Boundary) {
		Broadcast(std::format("drop {} {}", slot, m_Reasons[slot]));
	}
	m_LastProgress = Clock::now();
}

bool NetMatch::RequestLoadCancellation() {
	if (!m_Local || m_Agreement.empty() || ReleasedForPlay()) {
		return false;
	}
	if (!m_CancelRequestedAt) {
		Broadcast("failed");
		m_CancelRequestedAt = Clock::now();
	}
	return true;
}

void NetMatch::Leave() {
	Broadcast("leave");
	// Give the final control message a chance to get through even on a lossy link.
	for (auto end = Clock::now() + std::chrono::milliseconds(200); Clock::now() < end;) {
		Pump();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void NetMatch::Control(const NetLinks::Packet& packet) {
	const int slot = packet.slot;
	const std::string_view text = packet.payload;
	if (!m_Local && text == "failed") {
		// A crossed cancellation cannot revoke a launch released by P1.
		if (!ReleasedForPlay()) {
			m_Error = std::format("P{} could not load the game.", slot + 1);
		}
		return;
	}
	if (m_Local && text.starts_with("cancel ")) {
		if (!ReleasedForPlay()) {
			m_Error = text.substr(7, 120);
		}
		return;
	}
	if (text == "leave") {
		if (m_Local) {
			m_Disconnected = true;
			m_Error = "The host left the game.";
		} else {
			DropGuest(slot, "left the game");
		}
		return;
	}
	if (m_Local && text == "removed") {
		m_Disconnected = true;
		m_Error = "The host removed you from the game.";
		return;
	}
	if (m_Mesh && text.starts_with("paths ")) {
		if (!m_Mesh->Report(packet)) {
			m_Error = "Invalid path report.";
		}
		return;
	}
	if (!(m_Loaded & (1 << slot))) {
		if (text == m_Agreement) {
			m_Loaded |= 1 << slot;
			m_LastProgress = Clock::now();
		} else {
			m_Error = std::format("P{} has different game settings, content or initial state.", slot + 1);
		}
		return;
	}
	if (m_Mesh && m_Local && text.starts_with("start ")) {
		const auto roster = m_InputPeers | (1 << m_Local);
		if (text.size() != 10 || !text.starts_with(std::format("start {:x} ", roster)) ||
		    text[8] < '0' || text[8] > '3' || text[9] < '0' || text[9] > '9') {
			m_Error = "Invalid launch release.";
		} else {
			Start((text[8] - '0') * 10 + text[9] - '0');
		}
		return;
	}
	if (m_Mesh && !ReleasedForPlay()) {
		m_Error = "Unexpected control before launch.";
		return;
	}
	if (m_Mesh && text.starts_with("sync ")) {
		const auto end = text.find(' ', 5);
		if (end == text.npos || !BoundaryControl(slot, text.substr(5, end - 5), text.substr(end + 1))) {
			m_Error = std::format("Inconsistent stop or input history from P{} at tick {}.", slot + 1, Next());
		}
		return;
	}
	if (!m_Mesh && m_Local && text.starts_with("freeze ")) {
		uint64_t tick;
		if (m_Boundary || text.size() != 23 || !ReadHex(text.substr(7), tick) ||
		    tick < static_cast<uint64_t>(m_Frames.Next()) || tick > static_cast<uint64_t>(m_Update + c_Window)) {
			m_Error = "Invalid recovery boundary.";
		} else {
			m_Boundary = static_cast<Tick>(tick);
		}
		return;
	}
	if (m_Local && m_Boundary && text == "recovering") {
		NoteProgress();
		return;
	}
	if (m_Local && text == "conflict") {
		m_Error = "Input digest mismatch reported by the host.";
		return;
	}
	if (m_Local && text == "abort") {
		m_Error = "Host verification failed.";
		return;
	}
	if (m_Local && m_ExpectResume && !m_Links.AwaitingRelease() && text == "resume") {
		m_Resuming = true;
		m_Released = !m_Mesh;
		return;
	}
	if (!m_Mesh && m_Local && text.starts_with("drop ") && text.size() >= 8 && text.size() <= 87 && text[5] >= '1' && text[5] <= '3' && text[6] == ' ') {
		const int guest = text[5] - '0';
		if (guest == m_Local || (!m_Reasons[guest].empty() && m_Reasons[guest] != text.substr(7))) {
			m_Error = "Invalid departure from host.";
		} else {
			m_Reasons[guest] = text.substr(7);
		}
		return;
	}
	if (text.starts_with("done ") && !m_AwaitingReturn) {
		uint64_t tick, digest;
		if (text.size() != 38 || text[21] != ' ' || !ReadHex(text.substr(5, 16), tick) || !ReadHex(text.substr(22), digest) ||
		    tick != static_cast<uint64_t>(m_Update)) {
			m_Error = "Invalid final update.";
			return;
		}
		// A faster guest may be done before P1 consumes the final input.
		// P1 compares once it enters Finish. Its reply reaches an already
		// finished guest and can be compared immediately.
		if ((m_Local && digest != m_LastDigest) || ((m_Finished & (1 << slot)) && m_FinalDigest[slot] != digest)) {
			InputConflict(slot, m_Update);
			return;
		}
		m_FinalDigest[slot] = digest;
		if (!(m_Finished & (1 << slot))) {
			m_LastProgress = Clock::now();
			m_Finished |= 1 << slot;
		}
		return;
	}
	// A missing or duplicate hash must never shift later comparisons by one tick.
	auto& hashes = m_Hashes[slot];
	uint64_t tick, hash, digest;
	if (!text.starts_with("hash ") || text.size() != 55 || text[21] != ' ' || (text[38] != '0' && text[38] != '1') ||
	    !ReadHex(text.substr(39), digest) ||
	    !ReadHex(text.substr(5, 16), tick) || !ReadHex(text.substr(22, 16), hash) ||
	    hashes.size() >= c_Window || tick != static_cast<uint64_t>(m_Compared[slot]) + hashes.size() + 1) {
		m_Error = std::format("Invalid state hash from P{}.", slot + 1);
		return;
	}
	m_Slow[slot] = text[38] == '1';
	hashes.emplace(static_cast<Tick>(tick), Checkpoint{hash, digest});
}

void NetMatch::InputConflict(int slot, Tick tick) {
	m_Error = std::format("Input digest mismatch with P{} at update {}.", slot + 1, tick);
	if (!m_Local) {
		Broadcast("conflict");
	}
	// The host may have supplied its hash before the guest flushed its own.
	// Keep that evidence and P1's stop notice moving through the control link.
	for (auto end = Clock::now() + std::chrono::milliseconds(200); Clock::now() < end;) {
		FlushOutgoing();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void NetMatch::Compare() {
	auto& own = m_Hashes[m_Local];
	Tick through = m_Update;
	for (int slot = 0; slot < 4; ++slot) {
		if (!(m_ControlPeers & (1 << slot))) {
			continue;
		}
		auto& hashes = m_Hashes[slot];
		while (!hashes.empty() && hashes.begin()->first <= m_Update) {
			const auto [tick, hash] = *hashes.begin();
			if (own.at(tick).inputs != hash.inputs) {
				InputConflict(slot, tick - 1);
				return;
			}
			if (own.at(tick).state != hash.state) {
				if (m_Unmatched.insert(tick).second) {
					++m_DifferingUpdates;
				}
				if (m_Mismatch && !(m_Divergent & (1 << slot))) {
					m_Mismatch(slot, tick, own.at(tick).state, hash.state);
				}
				m_Divergent |= 1 << slot;
				Freeze();
			}
			m_States[slot] = hash.state;
			m_Compared[slot] = tick;
			m_LastProgress = Clock::now();
			hashes.erase(hashes.begin());
		}
		through = std::min(through, m_Compared[slot]);
	}
	m_Unmatched.erase(m_Unmatched.begin(), m_Unmatched.upper_bound(through));
	own.erase(own.begin(), own.upper_bound(through));
	if (m_Mesh && !m_Local && through > m_Minimum && (!m_ControlPeers || through - m_Minimum >= 8)) {
		m_Minimum = through;
		Broadcast(StopMessage("minimum", m_Stop.Revision(), through));
	}
	if (m_ControlPeers) {
		m_Compared[m_Local] = through;
	}
}

void NetMatch::ReceiveDecision(std::string_view packet) {
	if (packet.size() < 5) {
		m_Error = "Truncated host decision.";
		return;
	}
	const Tick delay = static_cast<uint8_t>(packet[0]);
	const int slowSlot = static_cast<uint8_t>(packet[1]) - 1;
	const std::pair timing{delay, slowSlot};
	if (delay < 1 || delay > 30 || slowSlot >= 4 || (m_IncomingTiming && *m_IncomingTiming != timing)) {
		m_Error = "Invalid host timing.";
		return;
	}
	// A burst spanning several link sequences must retain one target.
	m_IncomingTiming = timing;
	packet.remove_prefix(2);
	for (int i = 0; !packet.empty(); ++i) {
		if (i >= 5 || packet.size() < 2) {
			m_Error = "Invalid host record count.";
			return;
		}
		const size_t length = 256U * static_cast<uint8_t>(packet[0]) + static_cast<uint8_t>(packet[1]);
		packet.remove_prefix(2);
		if (!length || length > packet.size()) {
			m_Error = "Invalid host record size.";
			return;
		}
		auto frame = m_Frames.Receive(packet.substr(0, length));
		packet.remove_prefix(length);
		if (frame) {
			if (!packet.empty() || m_Ready.size() >= c_Window || !(frame->active & (1 << m_Local))) {
				m_Error = "Invalid host decision.";
				return;
			}
			if (m_Log) {
				for (int slot = 0; slot < 4; ++slot) {
					if (frame->active & (1 << slot)) {
						m_Log(frame->tick, slot);
					}
				}
			}
			m_Ready.push_back({std::move(*frame), delay, slowSlot});
			m_IncomingTiming.reset();
			m_LastProgress = Clock::now();
		}
	}
}

void NetMatch::Pump() {
	if (m_Mesh && !m_AwaitingReturn) {
		m_Mesh->Pump(m_Links);
		if (m_Agreement.empty()) {
			return; // Leave the scoped queues intact until our own load completes.
		}
	} else {
		m_Links.Pump();
	}
	if (m_AwaitingReturn && !m_Links.AwaitingRelease()) {
		// NetLinks accepted P1's exact release. Leave any later messages
		// from the same datagram batch for the returned lobby.
		m_Links.Take(Channel::Control);
		m_Finished = m_ControlPeers;
		return;
	}
	while (auto packet = m_Links.Take(Channel::Control)) {
		Control(*packet);
		if (!m_Error.empty() || (m_Mesh && m_Released)) {
			return;
		}
	}
	Compare();
	if (!m_Error.empty()) {
		return;
	}
	if (m_Mesh && m_Resuming) {
		// NetLinks switched scope on "resume". Keep new inputs queued until
		// the following numbered release has also arrived and Resume ran.
		return;
	}
	while (auto packet = m_Links.Take(Channel::Input)) {
		if (m_Mesh || m_Local == 0) {
			Tick tick;
			auto& through = m_Through[packet->slot];
			const bool repaired = m_Mesh && m_Frames.Has(packet->slot, through + 1);
			if (!(m_InputPeers & (1 << packet->slot)) ||
			    !(m_Mesh ? m_Frames.Accept(*packet, &tick) : m_Frames.SubmitInput(*packet, &tick)) || tick > through + 1) {
				m_Error = std::format("Invalid or conflicting input from P{}.", packet->slot + 1);
				return;
			}
			if (tick <= through) {
				continue;
			}
			through = tick;
			if (m_Log && !repaired) {
				m_Log(tick, packet->slot);
			}
			m_LastProgress = Clock::now();
		} else {
			ReceiveDecision(packet->payload);
			if (!m_Error.empty()) {
				return;
			}
		}
	}
	if (m_Mesh && ReleasedForPlay()) {
		AdvanceStop();
		Repair();
	}
	if (m_Mesh && !m_Local && !ReleasedForPlay() && m_Error.empty() && m_Loaded == m_ControlPeers && m_Mesh->Confirmed()) {
		Start(m_Wanted);
	}
	if (!m_Mesh && m_Local == 0 && m_Loaded == m_ControlPeers && !m_Boundary) {
		while (auto frame = m_Frames.Commit()) {
			// Several future decisions may be sent together. Count the rule's
			// hold and shrink steps in decision ticks, never in pump calls.
			m_Target = frame->tick == 1 ? m_Wanted : m_Rule.GetNextDelay(frame->tick, m_Target, m_Wanted);
			auto slow = std::find(m_Slow.begin(), m_Slow.end(), true);
			const int slowSlot = slow == m_Slow.end() ? -1 : static_cast<int>(slow - m_Slow.begin());
			const auto records = PackDecision(*frame, m_Target, slowSlot);
			for (int slot = 1; slot < 4; ++slot) {
				if (m_ControlPeers & (1 << slot)) {
					for (const auto& record: records) {
						m_Outgoing[slot].emplace_back(Channel::Input, record);
					}
				}
			}
			m_Ready.push_back({std::move(*frame), m_Target, slowSlot});
			m_LastProgress = Clock::now();
		}
	}
	FlushOutgoing();
}

void NetMatch::FlushOutgoing() {
	// A send window can fill between any two parts. Retry from that exact part
	// without withholding ready records from other links or awaiting another tick.
	for (int slot = 0; slot < 4; ++slot) {
		auto& queue = m_Outgoing[slot];
		while (!queue.empty() && m_Links.Send(slot, queue.front().second, queue.front().first)) {
			m_SplitMessages += queue.front().second.size() > NetFragments::c_LinkPieceBytes;
			queue.pop_front();
			m_LastProgress = Clock::now();
		}
	}
	m_Links.Pump();
}

std::optional<Frame> NetMatch::Take() {
	if (m_Mesh) {
		if (!ReleasedForPlay() || !m_Error.empty() || AtLeadLimit() || (m_Stop.Survivors() && Next() >= m_Boundary) ||
		    m_Hashes[m_Local].size() >= c_Window || std::any_of(m_Outgoing.begin(), m_Outgoing.end(), [](const auto& queue) { return queue.size() >= c_Window; })) {
			return {};
		}
		auto frame = m_Frames.Commit();
		if (frame) {
			m_LastDigest = NetFrames::Digest(*frame);
			m_Delay = frame->delay;
			m_SlowSlot = frame->slowSlot;
		}
		return frame;
	}
	if ((m_Boundary && m_Update >= m_Boundary) || m_Loaded != m_ControlPeers || m_Ready.empty() || m_Hashes[m_Local].size() >= c_Window ||
	    std::any_of(m_Outgoing.begin(), m_Outgoing.end(), [](const auto& queue) { return !queue.empty(); })) {
		return {};
	}
	// The reliable control and decision channels can arrive in either order.
	for (int slot = 1; slot < 4; ++slot) {
		if ((m_Ready.front().frame.removed & (1 << slot)) && m_Reasons[slot].empty()) {
			return {};
		}
	}
	m_Delay = m_Ready.front().delay;
	m_SlowSlot = m_Ready.front().slowSlot;
	auto frame = std::move(m_Ready.front().frame);
	m_Ready.pop_front();
	return frame;
}

int NetMatch::WaitingFor() const {
	if (m_Mesh && ReleasedForPlay()) {
		if (!m_Stop.Survivors() || Next() < m_Boundary) {
			for (int origin = 0; origin < 4; ++origin) {
				if ((m_InputPeers & (1 << origin)) && !m_Frames.Has(origin, Next())) {
					return origin;
				}
			}
		}
		for (int slot = 1; slot < 4; ++slot) {
			if (!(m_ControlPeers & (1 << slot))) {
				continue;
			}
			if (m_Stop.Survivors()) {
				if (!m_Stop.Reported(slot) || (m_Boundary && Next() == m_Boundary && !(m_Arrivals & (1 << slot)))) {
					return slot;
				}
			} else if (AtLeadLimit() && m_Compared[slot] <= m_Minimum) {
				return slot;
			}
		}
		return m_Local ? 0 : -1;
	}
	if (m_Local) {
		return 0;
	}
	for (int slot = 1; slot < 4; ++slot) {
		if ((m_ControlPeers & (1 << slot)) && (!(m_Loaded & (1 << slot)) || m_Through[slot] < m_Update ||
		    !m_Outgoing[slot].empty() || (m_Boundary == m_Update && m_Compared[slot] < m_Update) || m_Update - m_Compared[slot] >= c_Window)) {
			return slot;
		}
	}
	return -1;
}

NetMatch::Wait NetMatch::WaitStatus(Clock::time_point start, Clock::time_point now, std::chrono::seconds silenceLimit) const {
	Wait wait{-1, now, false, false};
	for (int slot = 0; slot < 4; ++slot) {
		if (m_ControlPeers & (1 << slot)) {
			const auto heard = m_Links.LastHeard(slot);
			if (wait.slot == -1 || heard < wait.heard) {
				wait.slot = slot;
				wait.heard = heard;
			}
		}
	}
	wait.silent = now - std::max(start, wait.heard) > silenceLimit;
	// Give P1 time to cancel a slow launch or remove a stalled peer.
	// Heartbeats do not prove that the host can still make a decision.
	const auto progressLimit = std::chrono::seconds(m_Local ? 130 : 120);
	wait.stalled = now - std::max(start, m_LastProgress.value_or(start)) > progressLimit;
	if (!m_Local && wait.stalled && !wait.silent) {
		wait.slot = WaitingFor();
		if (m_Mesh && ReleasedForPlay()) {
			// A stalled history transfer is ambiguous. A missing input is
			// attributable only after a direct repair request to its origin.
			if (m_Stop.Survivors() && m_Boundary && Next() < m_Boundary) {
				wait.slot = -1;
			} else if (!m_Stop.Survivors() && !AtLeadLimit()) {
				wait.slot = m_Gaps[0].donor;
			}
		}
	}
	if (m_CancelRequestedAt && !ReleasedForPlay() && now - *m_CancelRequestedAt >= std::chrono::seconds(10)) {
		wait.stalled = true;
	}
	return wait;
}

void NetMatch::Finish(uint64_t returnMatch) {
	m_Finishing = true;
	// Keep retransmitting until the slowest player reached the same final tick.
	const auto start = Clock::now();
	bool sent = false;
	while (m_ControlPeers && m_Error.empty() && (!sent || m_Finished != m_ControlPeers)) {
		const auto wait = WaitStatus(start, Clock::now(), std::chrono::seconds(10));
		if (!m_Local && wait.silent) {
			DropGuest(wait.slot, "timed out");
			continue;
		}
		if (wait.silent || wait.stalled) {
			m_Disconnected = wait.silent;
			m_Error = wait.silent ? "Lost the connection to the host." : "Final state comparison stopped progressing.";
			break;
		}
		// A leading finisher can report the tick just beyond the final frame
		// while P1 is repairing that frame. There is no next pre-tick hash
		// or removal to apply. The normal final digest confirms arrival.
		const bool terminalStop = m_Mesh && m_Stop.Survivors() && m_Boundary == Next() && Next() == m_Update + 1;
		if (m_Divergent || (m_Boundary && !terminalStop)) {
			m_Error = "The final states did not match.";
			break;
		}
		// P1 releases the group together. An early guest switching back
		// to the lobby would otherwise time out while P1 waits for a
		// missing final confirmation in the old scope.
		if (!sent && m_Compared[m_Local] == m_Update && (m_Local || m_Finished == m_ControlPeers)) {
			for (int slot = 1; slot < 4; ++slot) {
				if ((m_Finished & (1 << slot)) && m_FinalDigest[slot] != m_LastDigest) {
					InputConflict(slot, m_Update);
					return;
				}
			}
			if (returnMatch && !m_Local) {
				// Send the release as sequence one in the new scope. The
				// lobby keeps retrying it until each survivor acknowledges.
				m_Links.SetScope(returnMatch, NetLinks::c_ReturnEpoch);
				for (int slot = 1; slot < 4; ++slot) {
					if (m_ControlPeers & (1 << slot)) {
						m_Links.Send(slot, "return", Channel::Control);
					}
				}
				m_Links.Flush();
				return;
			}
			if (returnMatch) {
				m_Finished = 0;
				m_AwaitingReturn = true;
				m_Links.ExpectReturn();
			}
			Broadcast(std::format("done {:016x} {:016x}", m_Update, m_LastDigest));
			sent = true;
		}
		Pump();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (returnMatch) {
		return;
	}
	// Command-line matches have no lobby to continue retries after closing.
	for (auto end = Clock::now() + std::chrono::milliseconds(200); m_Error.empty() && Clock::now() < end;) {
		Pump();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}
