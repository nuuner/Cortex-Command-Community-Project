#include "InputDelayRule.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>
#include <string>
#include <vector>

using namespace RTE;

double InputDelayRule::MeshRTT(const std::array<std::array<double, 4>, 4>& rtt, Mask active) {
	double slowest = 0;
	for (size_t from = 0; from < rtt.size(); ++from) {
		for (size_t to = 0; to < rtt.size(); ++to) {
			if (from != to && (active & (1 << from)) && (active & (1 << to))) {
				slowest = std::max(slowest, rtt[from][to]);
			}
		}
	}
	return slowest;
}

double InputDelayRule::PathMS(const std::array<double, 4>& rtt, uint8_t active) {
	double slowest = 0.0;
	for (size_t slot = 1; slot < rtt.size(); ++slot) {
		if (active & (1 << slot)) {
			slowest = std::max(slowest, rtt[slot]);
		}
	}
	return slowest;
}

double InputDelayRule::GetTypicalPingMS(const std::deque<double>& pingSamplesMS) {
	if (pingSamplesMS.empty()) {
		return 0.0;
	}
	std::vector<double> sorted(pingSamplesMS.begin(), pingSamplesMS.end());
	std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
	return sorted[sorted.size() / 2];
}

double InputDelayRule::GetMarginMS(const std::deque<double>& pingSamplesMS, double frameMS) {
	if (pingSamplesMS.empty()) {
		return 0.0;
	}
	// How far the worst measurement is above the typical one says how much the connection wobbles, and the messages between the measurements wobble too.
	// Up to two updates of that are only when each end got to read the measurement, which GetWantedDelay already allows for, so half of the rest is added on top of the update to spare. It is capped so that a lag spike doesn't make the delay overshoot.
	double worstPingMS = *std::max_element(pingSamplesMS.begin(), pingSamplesMS.end());
	return std::clamp((worstPingMS - GetTypicalPingMS(pingSamplesMS)) * 0.5 - frameMS, frameMS, 3.0 * frameMS);
}

long long InputDelayRule::GetWantedDelay(const std::deque<double>& pingSamplesMS, double frameMS, long long stallAllowance, long long maxDelay) {
	// Input has to get there in half the time a message takes to go there and back, with time to spare.
	// Each machine only reads what has arrived once per update, unless it is waiting for it, so the worst measurement has up to an update on either end that waiting input wouldn't have.
	double worstPingMS = *std::max_element(pingSamplesMS.begin(), pingSamplesMS.end());
	double connectionPingMS = std::max(0.0, worstPingMS - 2.0 * frameMS);
	long long wantedDelay = static_cast<long long>(std::ceil((connectionPingMS * 0.5 + 4.0 + GetMarginMS(pingSamplesMS, frameMS)) / frameMS)) + stallAllowance;
	return std::clamp(wantedDelay, 1LL, maxDelay);
}

long long InputDelayRule::GetNextDelay(long long simUpdate, long long currentDelay, long long wantedDelay) {
	if (wantedDelay > currentDelay) {
		m_LowerSince = -1;
		m_LastGrowth = simUpdate;
		return wantedDelay;
	}
	if (wantedDelay >= currentDelay - 1) {
		m_LowerSince = -1;
		return currentDelay;
	}
	if (m_LowerSince < 0) {
		m_LowerSince = simUpdate;
	}
	if (simUpdate - m_LowerSince >= c_ShrinkHoldUpdates && simUpdate - m_LastGrowth >= c_NoShrinkAfterGrowthUpdates && simUpdate - m_LastStep >= c_ShrinkStepUpdates) {
		m_LastStep = simUpdate;
		return currentDelay - 1;
	}
	return currentDelay;
}

void InputDelayRule::Reset() {
	m_LowerSince = -1;
	m_LastGrowth = -1000;
	m_LastStep = -1000;
}

bool InputDelayRule::Check() {
	std::array<double, 4> ping{0, 30, 80, 400};
	if (PathMS(ping, 3) != 30 || PathMS(ping, 7) != 80 || PathMS(ping, 15) != 400) {
		return false;
	}
	bool allPassed = true;
	auto expect = [&allPassed](const std::string& name, bool passed, const std::string& what) {
		if (!passed) {
			std::cerr << std::format("Input delay case {}: expected {}.", name, what) << std::endl;
			allPassed = false;
		}
	};
	std::array<std::array<double, 4>, 4> samples{};
	samples[1][1] = 900;
	samples[0][1] = 80;
	samples[1][3] = 60;
	samples[3][1] = 100;
	expect("mesh RTT", MeshRTT(samples, 15) == 100 && MeshRTT(samples, 7) == 80, "the worst active direction, counted once");
	const double frameMS = 1000.0 / 60.0;
	expect("one way", GetWantedDelay({MeshRTT(samples, 15)}, frameMS, 0, 30) == 4, "four updates for a 100 ms RTT");
	const long long maxDelay = 30;
	const std::deque<double> steady(6, 300.0);

	expect("steady", GetWantedDelay(steady, frameMS, 0, maxDelay) == 10, "a delay of 10 for a steady 300 ms ping, one more than without the margin");
	const std::deque<double> readTiming{300.0, 300.0, 300.0, 300.0, 300.0, 330.0};
	expect("read timing", GetMarginMS(readTiming, frameMS) == frameMS && GetWantedDelay(readTiming, frameMS, 0, maxDelay) == 11, "a margin of one update, since measurements spread that much from when each end reads them, and a delay of 11");
	const std::deque<double> wobbly{300.0, 300.0, 300.0, 300.0, 300.0, 400.0};
	expect("wobbly", std::abs(GetMarginMS(wobbly, frameMS) - (50.0 - frameMS)) < 1e-9 && GetWantedDelay(wobbly, frameMS, 0, maxDelay) == 14, "a margin of 50 ms less an update and a delay of 14");
	const std::deque<double> spiky{300.0, 300.0, 300.0, 300.0, 300.0, 700.0};
	expect("margin capped", GetMarginMS(spiky, frameMS) == 3.0 * frameMS && GetWantedDelay(spiky, frameMS, 0, maxDelay) == 24, "a margin of three updates and a delay of 24");
	expect("LAN", GetWantedDelay({2.0, 2.0, 3.0, 2.0, 2.0, 2.0}, frameMS, 0, maxDelay) == 2, "a delay of 2");
	expect("allowance", GetWantedDelay(steady, frameMS, 2, maxDelay) == 12, "a delay of 12");
	expect("clamped", GetWantedDelay(std::deque<double>(6, 990.0), frameMS, 2, maxDelay) == maxDelay, "the longest delay");

	InputDelayRule rule;
	expect("grows at once", rule.GetNextDelay(100, 10, 19) == 19, "19");

	// Runs the rule over the updates from first to last with the same delays, and gets whether it gave the same answer each time.
	auto holds = [](InputDelayRule& rule, long long first, long long last, long long currentDelay, long long wantedDelay, long long expected) {
		bool same = true;
		for (long long update = first; update <= last; ++update) {
			same = rule.GetNextDelay(update, currentDelay, wantedDelay) == expected && same;
		}
		return same;
	};
	auto shrinkHold = [&](InputDelayRule& rule) {
		return holds(rule, 200, 229, 19, 10, 19) && rule.GetNextDelay(230, 19, 10) == 18;
	};
	InputDelayRule shrinking;
	expect("shrink hold", shrinkHold(shrinking), "19 for 30 updates, then 18");
	expect("shrink steps", holds(shrinking, 231, 233, 18, 10, 18) && shrinking.GetNextDelay(234, 18, 10) == 17, "18 for 3 updates, then 17");

	InputDelayRule aboveWanted;
	expect("stops one above", holds(aboveWanted, 1000, 1100, 11, 10, 11), "11 throughout");

	InputDelayRule grown;
	expect("no shrink after growth", grown.GetNextDelay(300, 10, 19) == 19 && holds(grown, 301, 389, 19, 10, 19) && grown.GetNextDelay(390, 19, 10) == 18, "19 until 90 updates after growing, then 18");

	shrinking.Reset();
	expect("reset", shrinkHold(shrinking), "the shrink hold over again");
	return allPassed;
}
