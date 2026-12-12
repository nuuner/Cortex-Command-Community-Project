#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace RTE {

	class GameActivity;

	using Mask = uint8_t; //!< Low four bits, one per player slot or team.
	using Tick = long long;
	using Teams = std::array<int, 4>; //!< Team by player slot.

	namespace NetRules {
		/// Largest legal number of humans for this preset, or zero if it cannot be hosted.
		int Capacity(const GameActivity& activity);

		/// First problem with the current network assignments, or empty when ready to start.
		std::string Error(const GameActivity& activity, Mask humans, const Teams& teams, Mask cpus);
	} // namespace NetRules
} // namespace RTE
