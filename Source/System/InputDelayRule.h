#pragma once

#include "NetRules.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>

namespace RTE {

	/// Decides how many simulation updates a lockstep machine holds its own input back for, from how long messages take to get to the other machine and back.
	/// Waiting for the other machine's input is what players notice, so the delay keeps a little time to spare, grows at once, and only comes back down once the connection has been quicker for a while.
	class InputDelayRule {

	public:
		static constexpr Tick c_StartupDelay = 5; //!< Conservative mesh target until every direction has a recent measurement.
		static constexpr long long c_PingInterval = 10; //!< How many simulation updates there are between measurements of how long the connection takes.
		static constexpr size_t c_PingSampleCount = 6; //!< How many of the latest measurements the delay goes by: a second of them, so that a lag spike stops counting soon after it ends.
		static constexpr long long c_ShrinkHoldUpdates = 30; //!< How many simulation updates the wanted delay has to stay lower for before the delay starts coming down.
		static constexpr long long c_ShrinkStepUpdates = 4; //!< How many simulation updates there are at least between the steps the delay comes down in.
		static constexpr long long c_NoShrinkAfterGrowthUpdates = 90; //!< How many simulation updates after growing the delay doesn't come down, so that it doesn't go up and down.

		/// Worst active direction. GetWantedDelay converts the RTT to one-way transit.
		static double MeshRTT(const std::array<std::array<double, 4>, 4>& rtt, Mask active);

		/// Half the slowest active guest RTT to reach the host and half to reach every guest, including the origin.
		static double PathMS(const std::array<double, 4>& rtt, uint8_t active);

		/// Gets the typical one of the measurements: the middle one, or the higher of the two in the middle.
		/// @param pingSamplesMS The measurements, in milliseconds.
		/// @return The typical measurement, or 0 when there are none.
		static double GetTypicalPingMS(const std::deque<double>& pingSamplesMS);

		/// Gets how much time to spare the delay keeps on top of what the measurements say input takes to get there. It is at least an update, and more when the measurements spread by more than when each end reads them accounts for, up to three updates.
		/// @param pingSamplesMS The measurements, in milliseconds.
		/// @param frameMS How long a simulation update is, in milliseconds.
		/// @return The time to spare, in milliseconds, or 0 when there are no measurements.
		static double GetMarginMS(const std::deque<double>& pingSamplesMS, double frameMS);

		/// Gets the delay that the measurements call for.
		/// @param pingSamplesMS The measurements, in milliseconds. There has to be at least one.
		/// @param frameMS How long a simulation update is, in milliseconds.
		/// @param stallAllowance How many updates the other machine asked to have added, because it kept waiting.
		/// @param maxDelay The longest delay there can be, in simulation updates.
		/// @return The delay, in simulation updates, from 1 to maxDelay.
		static long long GetWantedDelay(const std::deque<double>& pingSamplesMS, double frameMS, long long stallAllowance, long long maxDelay);

		/// Decides what the delay is to be after a simulation update. It grows at once, since waiting is what players notice, and comes down one update at a time, only to one above the wanted delay, so that a wanted delay that wobbles by one doesn't move it.
		/// @param simUpdate The simulation update this is for.
		/// @param currentDelay The delay now, in simulation updates.
		/// @param wantedDelay The delay that GetWantedDelay gives.
		/// @return The wanted delay when that is higher, one less than the current delay when it is time to come down a step, and the current delay otherwise.
		long long GetNextDelay(long long simUpdate, long long currentDelay, long long wantedDelay);

		/// Forgets when the delay last changed and since when it could come down, for a new game.
		void Reset();

		/// Checks the rule against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool Check();

	private:
		long long m_LowerSince = -1; //!< The simulation update since which the wanted delay has been at least two below the delay, or -1.
		long long m_LastGrowth = -1000; //!< The simulation update the delay last grew in.
		long long m_LastStep = -1000; //!< The simulation update the delay last came down a step in.
	};
} // namespace RTE
