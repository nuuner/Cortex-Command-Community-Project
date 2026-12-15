#pragma once

#include "NetLinks.h"
#include "NetRules.h"

#include <memory>

namespace RTE {

	/// One frozen boundary. Hosts send one request at a time per guest. Replies
	/// echo the link's request number. NetLinks supplies ordering and retries.
	class NetRecovery {
	public:
		explicit NetRecovery(int epoch): m_Epoch(epoch) {}
		void Begin(Tick boundary, Mask active, Mask divergent);
		void Verdict(int slot, int epoch, bool matches);
		void Remove(int slot);
		bool CanResume() const;
		Tick Boundary() const { return m_Boundary; }
		Mask Guests() const { return m_Active & ~1; }
		Mask Divergent() const { return m_Divergent; }
		Mask Missing() const { return Guests() & ~m_Verified; }

		static constexpr size_t c_MaxBlobSize = 64 * 1024 * 1024;
		using Blob = std::shared_ptr<const std::string>;
		bool Request(Mask guests, Blob blob);
		using Replies = std::array<std::string, 4>;
		bool Collect(Mask waiting, Replies& answers, const std::function<bool()>& pump);
		bool Reply(std::string text);
		/// Return the source slot of malformed traffic, including zero for an invalid host.
		std::optional<int> Pump(NetLinks& links, bool host, int bandwidthKBps = 0);
		/// Fail a pending request on its own link. Unsolicited traffic has no request to retry.
		bool RejectReply(int slot);
		std::string Take(int slot);
		bool Receiving(char kind) const;
		int Stalled(Mask reconnecting = 0, NetLinks::Clock::time_point now = NetLinks::Clock::now());
		int Percent() const;
		uint64_t Bytes() const { return m_Bytes; }

	private:
		using Clock = NetLinks::Clock;
		struct Transfer {
			uint32_t id = 0;
			Blob sending;
			size_t sent = 0;
			std::string incoming;
			size_t total = 0;
			bool awaiting = false;
			Clock::time_point progress;
			std::optional<Clock::time_point> paused;
			Clock::time_point paced;
			double budget = 1;
		};
		std::array<Transfer, 4> m_Transfers;
		int m_Epoch;
		Tick m_Boundary = 0;
		Mask m_Active = 0;
		Mask m_Divergent = 0;
		Mask m_Verified = 0;
		uint64_t m_Bytes = 0;
	};
} // namespace RTE
