#include "NetRoster.h"

#include "DataModule.h"
#include "GameActivity.h"
#include "InputScheme.h"
#include "NetFragments.h"
#include "PresetMan.h"
#include "SettingsMan.h"

#include <algorithm>
#include <bit>
#include <utility>
#include <sstream>

using namespace RTE;

namespace {
	bool MatchesActivity(const NetLobby::Setup& setup, const GameActivity& activity) {
		return setup.ActivityClass == activity.GetClassName() && setup.ActivityPreset == activity.GetModuleAndPresetName();
	}
} // namespace

NetRoster::NetRoster() {
	m_Setup.Occupied = occupied;
	m_Setup.Revision = revision;
	m_Setup.PlayerTeams.fill(Activity::NoTeam);
}

bool NetRoster::Allows(int slot, MatchAction action, int pauseOwner, int target) const {
	auto present = [this](int player) { return player >= 0 && player < Players::MaxPlayerCount && (occupied & (1 << player)); };
	if (!present(slot)) {
		return false;
	}
	switch (action) {
		case MatchAction::Pause:
			return pauseOwner == -1;
		case MatchAction::Resume:
			return present(pauseOwner) && (slot == 0 || slot == pauseOwner);
		case MatchAction::Leave:
			return true;
		case MatchAction::End:
		case MatchAction::Restart:
			return slot == 0;
		case MatchAction::Kick:
			return slot == 0 && target != 0 && present(target);
	}
	return false;
}

void NetRoster::Changed() {
	m_Setup.Occupied = occupied;
	m_Setup.Revision = ++revision;
	ready = 0;
}

int NetRoster::GuestSlot(uint64_t session) const {
	for (int slot = 1; slot < Players::MaxPlayerCount; ++slot) {
		if ((occupied & (1 << slot)) && m_Players[slot].session == session) {
			return slot;
		}
	}
	return -1;
}

int NetRoster::Join(uint64_t session, int capacity) {
	const int existing = GuestSlot(session);
	if (existing != -1) {
		return existing;
	}
	if (!session || std::popcount(occupied) >= capacity) {
		return -1;
	}
	for (int slot = 1; slot < Players::MaxPlayerCount; ++slot) {
		if (!(occupied & (1 << slot))) {
			occupied |= 1 << slot;
			m_Players[slot].session = session;
			Changed();
			return slot;
		}
	}
	return -1;
}

void NetRoster::Leave(int slot) {
	if (slot > 0 && slot < Players::MaxPlayerCount && (occupied & (1 << slot))) {
		occupied &= ~(1 << slot);
		m_Players[slot] = {};
		m_Setup.PlayerTeams[slot] = Activity::NoTeam;
		Changed();
	}
}

bool NetRoster::Ready(uint64_t session, uint64_t acknowledged, bool value) {
	const int slot = GuestSlot(session);
	if (slot < 0 || acknowledged != revision) {
		return false;
	}
	m_Players[slot].acknowledged = acknowledged;
	if (value) {
		ready |= 1 << slot;
	} else {
		ready &= ~(1 << slot);
	}
	return true;
}

bool NetRoster::SetPlayer(int slot, const std::string& name, const std::string& scheme, bool compatible) {
	if (slot < 0 || slot >= Players::MaxPlayerCount || !(occupied & (1 << slot)) || name.empty() || name.size() > 32 || SettingsMan::PlayerNameSafe(name) != name) {
		return false;
	}
	Player& player = m_Players[slot];
	if (name == player.name && scheme == player.scheme && compatible == player.compatible) {
		return true;
	}
	InputScheme controls;
	if (scheme.size() > NetFragments::c_MaxPieces * NetFragments::c_PieceBytes || !controls.FromFixedFields(scheme)) {
		return false;
	}
	player.name = name;
	player.device = controls.GetDevice();
	player.scheme = scheme;
	player.compatible = compatible;
	Changed();
	return true;
}

bool NetRoster::SetSetup(NetLobby::Setup setup, const GameActivity& activity) {
	if (!MatchesActivity(setup, activity) || setup.ScenePreset.empty()) {
		return false;
	}
	// Occupancy and revision always come from the roster, even on a host menu refresh.
	setup.Occupied = occupied;
	setup.Revision = revision;
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		if (!(occupied & (1 << slot))) {
			setup.PlayerTeams[slot] = Activity::NoTeam;
		}
	}
	if (setup.CPUTeam != Activity::NoTeam) {
		if (setup.CPUs || !activity.TeamActive(setup.CPUTeam)) {
			return false;
		}
		setup.CPUs = 1 << setup.CPUTeam;
		setup.CPUTeam = Activity::NoTeam;
	}
	if (setup == m_Setup) {
		return true;
	}
	if (setup.CPUs > 15 || NetRules::Capacity(activity) < std::popcount(occupied)) {
		return false;
	}
	m_Setup = std::move(setup);
	Changed();
	return true;
}

int NetRoster::TechOwner(int team) const {
	if (team >= 0 && team < Activity::MaxTeamCount) {
		for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
			if ((occupied & (1 << slot)) && m_Setup.PlayerTeams[slot] == team) {
				return slot;
			}
		}
	}
	return -1;
}

bool NetRoster::TeamFull(int team, const GameActivity& activity) const {
	const int limit = activity.GetMaxNetworkPlayersPerTeam();
	return limit > 0 && std::ranges::count(m_Setup.PlayerTeams, team) >= limit;
}

bool NetRoster::RequestTeam(uint64_t session, int team, const GameActivity& activity) {
	const int slot = GuestSlot(session);
	if (slot < 0 || !MatchesActivity(m_Setup, activity)) {
		return false;
	}
	if (team != Activity::NoTeam && (!activity.TeamActive(team) || team == activity.GetCPUTeam() || (m_Setup.CPUs & (1 << team)))) {
		return false;
	}
	if (m_Setup.PlayerTeams[slot] != team) {
		if (team != Activity::NoTeam && TeamFull(team, activity)) {
			return false;
		}
		m_Setup.PlayerTeams[slot] = team;
		Changed();
	}
	return true;
}

bool NetRoster::RequestTech(uint64_t session, int team, const std::string& tech, const GameActivity& activity) {
	const int slot = GuestSlot(session);
	if (slot < 0 || TechOwner(team) != slot || !MatchesActivity(m_Setup, activity) || !activity.TeamActive(team) || !activity.GetTeamTechSwitchEnabled(team)) {
		return false;
	}
	// Use the same choices as the local tech picker.
	if (tech != "-All-" && tech != "-Random-") {
		if (tech.empty() || tech.size() > NetFragments::c_MaxPieces * NetFragments::c_PieceBytes) {
			return false;
		}
		const int module = g_PresetMan.GetModuleID(tech);
		if (module < 0 || !g_PresetMan.GetDataModule(module)->IsFaction() || g_PresetMan.GetDataModuleName(module) != tech) {
			return false;
		}
	}
	if (m_Setup.TeamTechs[team] != tech) {
		m_Setup.TeamTechs[team] = tech;
		Changed();
	}
	return true;
}

bool NetRoster::CanStart(const GameActivity& activity) const {
	if (m_Setup.Picking || ready != (occupied & ~1) || !MatchesActivity(m_Setup, activity) || !NetRules::Error(activity, occupied, m_Setup.PlayerTeams, m_Setup.CPUs).empty()) {
		return false;
	}
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		const Player& player = m_Players[slot];
		if ((occupied & (1 << slot)) && (!player.compatible || (slot && player.acknowledged != revision))) {
			return false;
		}
	}
	return true;
}

std::string NetRoster::Snapshot() const {
	std::ostringstream text;
	text << static_cast<int>(ready) << '\n';
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		if (occupied & (1 << slot)) {
			const auto& player = m_Players[slot];
			text << player.compatible << ' ' << player.name << ' ' << player.scheme << '\n';
		}
	}
	return text.str() + m_Setup.ToText();
}

bool NetRoster::ReadSnapshot(const std::string& text) {
	if (text.size() > NetFragments::c_MaxPieces * NetFragments::c_LinkPieceBytes) {
		return false;
	}
	size_t offset = text.size();
	for (int i = 0; i < 8; ++i) {
		if (!offset || (offset = text.rfind('\n', offset - 1)) == std::string::npos) {
			return false;
		}
	}
	NetRoster next;
	NetLobby::Setup setup;
	if (!setup.FromText(text.substr(offset + 1)) || !setup.Revision || setup.CPUTeam != Activity::NoTeam) {
		return false;
	}
	std::istringstream input(text.substr(0, offset + 1));
	int readyMask;
	if (!(input >> readyMask) || readyMask < 0 || (readyMask & ~(setup.Occupied & ~1)) || input.get() != '\n') {
		return false;
	}
	next.occupied = setup.Occupied;
	for (int slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		if (next.occupied & (1 << slot)) {
			bool compatible;
			std::string name, scheme;
			if (!(input >> compatible >> name) || input.get() != ' ' || !std::getline(input, scheme) ||
			    !next.SetPlayer(slot, name, scheme, compatible)) {
				return false;
			}
			if (readyMask & (1 << slot)) {
				next.m_Players[slot].acknowledged = setup.Revision;
			}
		}
	}
	if (!input.eof() && input.peek() != std::char_traits<char>::eof()) {
		return false;
	}
	next.ready = static_cast<Mask>(readyMask);
	next.revision = setup.Revision;
	next.m_Setup = std::move(setup);
	*this = std::move(next);
	return true;
}
