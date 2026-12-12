#include "NetRules.h"

#include "GameActivity.h"

#include <algorithm>
#include <bit>

using namespace RTE;

std::string NetRules::Error(const GameActivity& activity, Mask humans, const Teams& teams, Mask cpus) {
	if (humans > 15 || cpus > 15) {
		return "Invalid player or CPU slots.";
	}
	if (!(humans & 1) || std::popcount(humans) < 2) {
		return "A game needs a host and at least one guest.";
	}
	if (activity.GetHumansCanSpectate() || activity.GetMaxPlayerSupport() < 2) {
		return "This activity cannot be hosted.";
	}
	if (std::popcount(humans) > activity.GetMaxPlayerSupport()) {
		return "Too many players! Max for this activity is " + std::to_string(activity.GetMaxPlayerSupport()) + ".";
	}

	const int locked = activity.GetCPUTeam();
	if (locked != Activity::NoTeam && (!activity.TeamActive(locked) || cpus != (1 << locked))) {
		return "Keep the CPU on its locked team.";
	}
	for (int team = 0; team < Activity::MaxTeamCount; ++team) {
		if ((cpus & (1 << team)) && !activity.TeamActive(team)) {
			return "Assign the CPU to an available team.";
		}
	}

	Mask occupied = cpus;
	std::array<int, Activity::MaxTeamCount> counts{};
	const int limit = activity.GetMaxNetworkPlayersPerTeam();
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		if (!(humans & (1 << slot))) {
			continue;
		}
		const int team = teams[slot];
		if (!activity.TeamActive(team)) {
			return "Assign P" + std::to_string(slot + 1) + " to an available team.";
		}
		if (cpus & (1 << team)) {
			return "P" + std::to_string(slot + 1) + " cannot join a CPU team.";
		}
		++counts[team];
		if (limit > 0 && counts[team] > limit) {
			return "Team " + std::to_string(team + 1) + " is full. Max players per team is " + std::to_string(limit) + ".";
		}
		occupied |= 1 << team;
	}
	if (std::popcount(occupied) < activity.GetMinTeamsRequired()) {
		return "Assign players to at least " + std::to_string(activity.GetMinTeamsRequired()) + " of the teams!";
	}
	return {};
}

int NetRules::Capacity(const GameActivity& activity) {
	if (activity.GetHumansCanSpectate()) {
		return 0;
	}
	// Slots are interchangeable for capacity. Try each enabled assignment for P1 through Pn.
	Teams teams{};
	for (int count = std::min<int>(Players::MaxPlayerCount, activity.GetMaxPlayerSupport()); count >= 2; --count) {
		const Mask humans = (1 << count) - 1;
		auto assign = [&](auto& self, int slot, Mask occupied) -> bool {
			if (slot == count) {
				for (Mask cpus = 0; cpus < 16; ++cpus) {
					if (!(cpus & occupied) && Error(activity, humans, teams, cpus).empty()) {
						return true;
					}
				}
				return false;
			}
			for (int team = 0; team < Activity::MaxTeamCount; ++team) {
				if (activity.TeamActive(team) && team != activity.GetCPUTeam()) {
					teams[slot] = team;
					if (self(self, slot + 1, occupied | (1 << team))) {
						return true;
					}
				}
			}
			return false;
		};
		if (assign(assign, 0, 0)) {
			return count;
		}
	}
	return 0;
}
