#pragma once

#include "NetLinks.h"
#include "NetRules.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	using Lines = std::vector<std::string>;

	struct Frame {
		Tick tick;
		Mask active, removed;
		std::array<Lines, 4> inputs;
	};

	/// The host orders submissions with Commit. Guests use only Receive.
	class NetFrames {
	public:
		NetFrames(Mask active, Tick first);
		Tick Next() const { return m_Next; }

		/// Empty lines complete a slot too. Only identical repeats are accepted before commit.
		bool Submit(int slot, Tick tick, Lines lines);
		void Remove(int slot);
		/// At a drained boundary retain membership changes, discard old-epoch input.
		void ResetPending();
		Mask Removed() const { return m_Removed; }
		std::optional<Frame> Commit();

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
		std::map<Tick, std::array<std::optional<Lines>, 4>> m_Pending;

		// NetLinks delivers records in order, so only one frame can be in assembly.
		std::optional<Frame> m_Decision;
		Mask m_Received = 0;
	};
} // namespace RTE
