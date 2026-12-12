#include "NetRoutes.h"

#include <random>

using namespace RTE;

bool NetRoutes::Candidate::Challenge(Time now) {
	if (!endpoint.sin_port || proven || now < retry) {
		return false;
	}
	// Reuse the outstanding challenge on loss so a slow response stays valid.
	if (!nonce) {
		std::random_device device;
		nonce = std::uniform_int_distribution<uint64_t>(1, UINT64_MAX)(device);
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
