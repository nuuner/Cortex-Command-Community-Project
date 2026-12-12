#pragma once

#include "NetLinks.h"
#include "NetRules.h"

#include <array>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	using Lines = std::vector<std::string>;

	struct Contribution {
		Tick tick;
		Lines lines;
		Tick delay = 0;
		int slowSlot = -1;

		bool operator==(const Contribution&) const = default;
	};

	struct Frame {
		Tick tick;
		Mask active, removed;
		std::array<Lines, 4> inputs;
		Tick delay = 0;
		int slowSlot = -1;
		uint32_t epoch = 0;
		std::array<std::string, 4> reasons{};
	};

	/// Assemble slot inputs independently of simulation consumption.
	class NetFrames {
	public:
		NetFrames(Mask active, Tick first);
		Tick Next() const { return m_Next; }

		/// Submit local input or accept its wire equivalent from the packet's bound slot.
		bool Submit(int slot, Contribution input);
		bool Accept(const NetLinks::Packet& packet, Tick* accepted = nullptr);
		static std::string Encode(const Contribution& input);

		void Remove(int slot, std::string_view reason = {});
		/// At a drained boundary retain membership changes, discard old-epoch input.
		void ResetPending(uint32_t epoch = 0);
		Mask Removed() const { return m_Removed; }
		/// Consume the next complete tick. Applied frames remain available for 120 ticks.
		std::optional<Frame> Commit();
		const Frame* Applied(Tick tick) const;
		Mask Active() const { return m_Active; }
		bool Has(int slot, Tick tick) const;
		/// Original encoded input, including P1's timing, or no record if unavailable.
		std::string Record(int slot, Tick tick) const;
		static uint64_t Digest(const Frame& frame);

		/// Legacy host decision path. Timing is supplied separately.
		bool Submit(int slot, Tick tick, Lines lines);

		/// Guest to host. The link supplies the slot. Simulation code checks event permissions.
		static std::string EncodeInput(Tick tick, const Lines& lines);
		bool SubmitInput(const NetLinks::Packet& packet, Tick* accepted = nullptr);

		/// Host to guest. Deliver the records in order on NetLinks' input channel.
		/// An invalid frame or input encodes to an empty vector or string respectively.
		static std::vector<std::string> Encode(const Frame& frame);
		std::optional<Frame> Receive(std::string_view record);

	private:
		Mask m_Active;
		Tick m_Next;

		Mask m_Removed = 0;
		uint32_t m_Epoch = 0;
		std::array<std::string, 4> m_Reasons;
		std::map<Tick, std::array<std::optional<Contribution>, 4>> m_Pending;
		std::deque<Frame> m_Applied;

		bool Queue(int slot, Contribution input);

		// NetLinks delivers records in order, so only one frame can be in assembly.
		std::optional<Frame> m_Decision;
		Mask m_Received = 0;
	};
} // namespace RTE
