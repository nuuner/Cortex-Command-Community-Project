#include "NetRoutes.h"

#include <algorithm>
#include <cmath>
#include <random>

using namespace RTE;
using namespace std::chrono_literals;

bool NetRoutes::Candidate::Challenge(Time now) {
	if (!endpoint.sin_port || proven || now < retry) {
		return false;
	}
	// Reuse the outstanding challenge on loss so a slow response stays valid.
	if (!nonce) {
		std::random_device device;
		nonce = std::uniform_int_distribution<uint64_t>(1, UINT64_MAX)(device);
		firstChallenge = now;
	} else {
		firstChallenge.reset();
	}
	retry = now + std::chrono::milliseconds(250);
	return true;
}

bool NetRoutes::Candidate::Confirm(uint64_t echo) {
	if (!nonce || nonce != echo) {
		return false;
	}
	nonce = 0;
	proven = true;
	return true;
}

NetRoutes::Candidate* NetRoutes::FindDirect(const sockaddr_in& endpoint) {
	for (auto& candidate: direct) {
		const auto& address = candidate.endpoint;
		if (address.sin_port && address.sin_family == endpoint.sin_family && address.sin_port == endpoint.sin_port &&
		    address.sin_addr.s_addr == endpoint.sin_addr.s_addr) {
			return &candidate;
		}
	}
	return nullptr;
}

const sockaddr_in* NetRoutes::Direct() const {
	for (const auto& candidate: direct) {
		if (candidate.proven) {
			return &candidate.endpoint;
		}
	}
	return nullptr;
}

bool NetRoutes::AddDirect(const sockaddr_in& endpoint) {
	if (FindDirect(endpoint)) {
		return true;
	}
	for (auto& candidate: direct) {
		if (!candidate.endpoint.sin_port) {
			candidate.endpoint = endpoint;
			return true;
		}
	}
	return false;
}

std::optional<Route> NetRoutes::Preferred() const {
	if (m_Choice) {
		return m_Choice;
	}
	if (Direct()) {
		return Route::Direct;
	}
	if (!relayHeader.empty()) {
		return Route::Relay;
	}
	if (viaHost) {
		return Route::Host;
	}
	return std::nullopt;
}

bool NetRoutes::Measurement::Fresh(Time now) const {
	return rtt > 0 && losses < 2 && now - sampled < 4s;
}

void NetRoutes::ResetMeasurements() {
	m_Paths = {};
	m_Choice.reset();
	m_Previous.reset();
	// Never reuse a probe ID across epochs.
}

void NetRoutes::Forget(Route path) {
	m_Paths[static_cast<size_t>(path)] = {};
	if (path == m_Choice) {
		m_Choice.reset();
		m_Previous.reset();
	}
	if (path == m_Previous) {
		m_Previous.reset();
	}
}

void NetRoutes::Sample(Route path, double rttMS, bool lost, Time now) {
	auto& sample = m_Paths[static_cast<size_t>(path)];
	if (lost) {
		sample.losses = std::min(sample.losses + 1, 2);
		sample.penalty = std::min(sample.penalty + 100, 300.0);
		sample.improvements = 0;
		return;
	}
	if (!std::isfinite(rttMS) || rttMS <= 0 || rttMS >= 4000) {
		return;
	}
	const bool recent = sample.Fresh(now);
	sample.jitter = recent ? 0.75 * sample.jitter + 0.25 * std::abs(rttMS - sample.rtt) : 0;
	sample.smoothed = recent ? 0.5 * (sample.smoothed + rttMS) : rttMS;
	sample.rtt = rttMS;
	sample.penalty *= 0.5;
	sample.losses = 0;
	sample.sampled = now;
	if (m_Choice && path != m_Choice) {
		const double current = m_Paths[static_cast<size_t>(*m_Choice)].Score();
		// Count distinct observations, then require the smoothed score to agree at selection.
		sample.improvements = current - rttMS >= std::max(10.0, 0.15 * current)
		                         ? std::min(3, recent ? sample.improvements + 1 : 1) : 0;
	}
}

std::optional<Route> NetRoutes::BestAlternate(Time now, bool requireImprovement) const {
	std::optional<Route> best;
	for (Route path: {Route::Direct, Route::Host, Route::Relay}) {
		const auto& sample = m_Paths[static_cast<size_t>(path)];
		if (!sample.Fresh(now) || path == m_Choice) {
			continue;
		}
		if (requireImprovement) {
			const auto current = m_Paths[static_cast<size_t>(*m_Choice)].Score();
			if (sample.improvements < 3 || current - sample.Score() < std::max(10.0, 0.15 * current)) {
				continue;
			}
		}
		if (!best || sample.Score() < m_Paths[static_cast<size_t>(*best)].Score()) {
			best = path;
		}
	}
	return best;
}

Route NetRoutes::Choose(Time now, bool failed, bool setup) {
	const bool healthy = m_Choice && !failed && m_Paths[static_cast<size_t>(*m_Choice)].Fresh(now);
	// Forwarding can be measured before the direct challenge is even
	// issued. Before the first input, settle close calls in favor of direct.
	const auto& directPath = m_Paths[static_cast<size_t>(Route::Direct)];
	if (setup && healthy && m_Choice != Route::Direct && directPath.Fresh(now) &&
	    directPath.Score() < m_Paths[static_cast<size_t>(*m_Choice)].Score() + 10) {
		m_Choice = Route::Direct;
		m_Previous.reset();
		m_Switched = now;
		return *m_Choice;
	}
	if (healthy && now - m_Switched < 2s) {
		return *m_Choice;
	}
	const auto next = BestAlternate(now, healthy);
	if (next) {
		m_Previous = m_Choice;
		m_Choice = next;
		m_Switched = now;
		m_OverlapEnd = now + std::chrono::microseconds(static_cast<long long>(std::min(500.0, 2 * RTTMS()) * 1000));
		for (auto& sample: m_Paths) {
			sample.improvements = 0;
		}
	} else if (!healthy) {
		m_Choice.reset();
		m_Previous.reset();
	}
	return Preferred().value_or(Route::Direct);
}

std::optional<Route> NetRoutes::Backup(Time now, bool overdue) const {
	if (overdue) {
		return BestAlternate(now, false);
	}
	if (m_Previous && now < m_OverlapEnd && m_Paths[static_cast<size_t>(*m_Previous)].Fresh(now)) {
		return m_Previous;
	}
	return std::nullopt;
}

double NetRoutes::RTTMS() const {
	return m_Choice ? m_Paths[static_cast<size_t>(*m_Choice)].rtt : 0;
}

uint64_t NetRoutes::ProbeDue(Route path, Time now) {
	if ((path == Route::Direct && !Direct()) || (path == Route::Host && !viaHost) || (path == Route::Relay && relayHeader.empty())) {
		return 0;
	}
	auto& sample = m_Paths[static_cast<size_t>(path)];
	if (sample.pending) {
		// Once a path has no usable RTT, allow slow echoes to establish one.
		// Keep the fast failure deadline while the current estimate is fresh.
		double minimumMS = 500;
		if (sample.losses && !sample.Fresh(now)) {
			minimumMS = sample.losses == 1 ? 1000 : 3000;
		}
		const auto timeout = std::chrono::milliseconds(static_cast<int>(std::clamp(2 * sample.rtt, minimumMS, 3000.0)));
		if (now - sample.sent < timeout) {
			return 0;
		}
		Sample(path, 0, true, now);
	} else if (now < sample.next && (!m_Choice || !m_Paths[static_cast<size_t>(*m_Choice)].losses || now - sample.sent < 250ms)) {
		return 0;
	}
	sample.sent = now;
	sample.next = now + (sample.losses || !m_Choice ? 250ms : 1s);
	sample.pending = ++m_NextProbe;
	return sample.pending;
}

bool NetRoutes::Echo(Route path, uint64_t id, Time now) {
	auto& sample = m_Paths[static_cast<size_t>(path)];
	if (!id || id != sample.pending || now - sample.sent >= 4s) {
		return false;
	}
	sample.pending = 0;
	Sample(path, std::chrono::duration<double, std::milli>(now - sample.sent).count(), false, now);
	return true;
}
