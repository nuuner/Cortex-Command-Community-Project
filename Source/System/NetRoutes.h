#pragma once

#include "NetLinks.h"

#include <array>

#include "NetSocket.h"

namespace RTE {

	/// Physical paths for one logical peer. No sequence or acknowledgement state lives here.
	class NetRoutes {
	public:
		using Time = std::chrono::steady_clock::time_point;
		struct Candidate {
			sockaddr_in endpoint{};
			bool proven = false;
			uint64_t nonce = 0;
			Time retry{};
			bool Challenge(Time now);
			bool Confirm(uint64_t echo);
		};

		std::array<Candidate, 2> direct{}; //!< Public and LAN candidates.
		sockaddr_in relay{};
		std::string relayHeader;
		bool viaHost = false;

		Candidate* FindDirect(const sockaddr_in& endpoint);
		const sockaddr_in* Direct() const;
		bool AddDirect(const sockaddr_in& endpoint);
		std::optional<Route> Preferred() const;
	};
} // namespace RTE
