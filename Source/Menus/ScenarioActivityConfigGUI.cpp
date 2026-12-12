#include "ScenarioActivityConfigGUI.h"

#include "NetLockstep.h"
#include "NetRules.h"
#include "NetRoster.h"
#include <bit>
#include <format>
#include "PresetMan.h"
#include "UInputMan.h"
#include "FrameMan.h"
#include "SceneMan.h"
#include "LuaMan.h"

#include "DataModule.h"
#include "GameActivity.h"
#include "Scene.h"

#include "GUI.h"
#include "AllegroBitmap.h"
#include "GUICollectionBox.h"
#include "GUIComboBox.h"
#include "GUICheckbox.h"
#include "GUIButton.h"
#include "GUILabel.h"
#include "GUISlider.h"
#include "GUITextBox.h"

using namespace RTE;

ScenarioActivityConfigGUI::ScenarioActivityConfigGUI(GUIControlManager* parentControlManager) :
    m_GUIControlManager(parentControlManager) {
	m_ActivityConfigBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxActivityConfig"));
	m_ActivityConfigBox->CenterInParent(true, true);
	m_ActivityConfigBox->SetVisible(false);

	m_CancelConfigButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonCancelConfig"));

	m_ActivityDifficultyLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelActivityDifficultyValue"));
	m_ActivityDifficultySlider = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderActivityDifficulty"));
	m_StartingGoldLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStartingGoldValue"));
	m_StartingGoldSlider = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderStartingGold"));

	m_RequireClearPathToOrbitCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxRequireClearPathToOrbit"));
	m_FogOfWarCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxFogOfWar"));
	m_DeployUnitsCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxDeployUnits"));
	m_MultiplayerLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelMultiplayer"));
	m_MultiplayerComboBox = dynamic_cast<GUIComboBox*>(m_GUIControlManager->GetControl("ComboBoxMultiplayer"));
	m_PlayerNameLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelPlayerName"));
	m_PlayerNameTextBox = dynamic_cast<GUITextBox*>(m_GUIControlManager->GetControl("TextBoxPlayerName"));
	m_LANSceneButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonLANScene"));
	m_LANControlsButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonLANControls"));

	m_PlayersAndTeamsConfigBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxPlayersAndTeamsConfig"));
	m_TeamIconBoxes[TeamRows::DisabledTeam] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxDisabledTeamIcon"));
	m_TeamNameLabels[TeamRows::DisabledTeam] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelDisabledTeam"));

	GUILabel* teamTechLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeamTech"));
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		std::string teamNumber = std::to_string(team + 1);
		m_TeamIconBoxes[team] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxTeam" + teamNumber + "Icon"));
		m_TeamNameLabels[team] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeam" + teamNumber));

		m_TeamTechComboBoxes[team] = dynamic_cast<GUIComboBox*>(m_GUIControlManager->GetControl("ComboBoxTeam" + teamNumber + "Tech"));
		m_TeamTechComboBoxes[team]->Move(teamTechLabel->GetXPos(), teamTechLabel->GetYPos() + teamTechLabel->GetHeight() + 5 + (25 * (team + 1)));
		m_TeamTechComboBoxes[team]->SetVisible(false);

		m_TeamAISkillSliders[team] = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderTeam" + teamNumber + "AISkill"));
		m_TeamAISkillSliders[team]->SetValue(Activity::AISkillSetting::DefaultSkill);
		m_TeamAISkillLabels[team] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeam" + teamNumber + "AISkill"));
		m_TeamAISkillLabels[team]->SetText(Activity::GetAISkillString(m_TeamAISkillSliders[team]->GetValue()));
	}
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
			m_PlayerBoxes[player][team] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("P" + std::to_string(player + 1) + "T" + std::to_string(team + 1) + "Box"));
		}
	}
	m_CPULockLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelCPUTeamLock"));
	for (int slot = 0; slot < 4; ++slot) {
		if (slot) {
			m_KickButtons[slot] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonKick" + std::to_string(slot + 1)));
		}
		m_RosterLabels[slot] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelRoster" + std::to_string(slot + 1)));
		m_RosterLabels[slot]->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
	}
	m_StartErrorLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStartError"));
	m_StartGameButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonStartGame"));
	m_TitleLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("PlayerSetupHeader"));
	m_DefaultTitle = m_TitleLabel->GetText();
	m_LANSwitchesLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelLANSwitches"));
}

void ScenarioActivityConfigGUI::PopulateTechComboBoxes() {
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		m_TeamTechComboBoxes[team]->GetListPanel()->AddItem("-All-", "", nullptr, nullptr, -2);
		m_TeamTechComboBoxes[team]->GetListPanel()->AddItem("-Random-", "", nullptr, nullptr, -1);
		m_TeamTechComboBoxes[team]->SetSelectedIndex(0);
	}
	for (int moduleID = 0; moduleID < g_PresetMan.GetTotalModuleCount(); ++moduleID) {
		if (const DataModule* dataModule = g_PresetMan.GetDataModule(moduleID)) {
			if (dataModule->IsFaction()) {
				for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
					m_TeamTechComboBoxes[team]->GetListPanel()->AddItem(dataModule->GetFriendlyName(), "", nullptr, nullptr, moduleID);
				}
			}
		}
	}
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		m_TeamTechComboBoxes[team]->GetListPanel()->ScrollToTop();
	}
	m_TechListFetched = true;
}

bool ScenarioActivityConfigGUI::IsEnabled() const {
	return m_ActivityConfigBox->GetEnabled() && m_ActivityConfigBox->GetVisible();
}

bool ScenarioActivityConfigGUI::CanBeHosted(const Activity& activity) {
	const auto* game = dynamic_cast<const GameActivity*>(&activity);
	return game && NetRules::Capacity(*game) >= 2;
}

void ScenarioActivityConfigGUI::SetEnabled(bool enable, const Activity* selectedActivity, const Scene* selectedScene, const std::vector<Scene*>& scenes) {
	m_ConfirmReach = -2;
	m_LANLook = -1;
	m_CompatibleScenes = scenes;
	m_CanHost = enable && selectedActivity && CanBeHosted(*selectedActivity);
	m_SetupApplied = false;
	m_RequestedTech.clear();
	m_LANHadPeer = false;
	m_LANPeerLeft = false;
	m_LANCouldStart = false;
	m_LANWasReady = false;
	if (NetLobby::IsHosting() && enable && !m_CanHost && NetLobby::GetRoster().occupied == 1) {
		NetLobby::Leave();
	} else if (NetLobby::IsHosting() && !enable && NetLobby::IsStarting()) {
		NetLobby::CancelStart("The host cancelled the start.");
	}
	// The online entries are there when there is a server to put games on.
	m_MultiplayerComboBox->ClearList();
	int entryCount = NetLobby::GetServerAddressText().empty() ? 2 : 4;
	for (int entry = 0; entry < entryCount; ++entry) {
		m_MultiplayerComboBox->GetListPanel()->AddItem(std::array{"Off", "LAN", "Online", "Online (code only)"}[entry], "", nullptr, nullptr, entry - 1);
	}
	m_MultiplayerComboBox->SetSelectedIndex(0);
	m_ActivityConfigBox->SetEnabled(enable);
	m_ActivityConfigBox->SetVisible(enable);

	bool selectingPreviousActivityWithManuallyAdjustedGold = m_StartingGoldAdjustedManually && m_PreviouslySelectedActivity == selectedActivity;
	if (enable) {
		m_SelectedActivity = dynamic_cast<const GameActivity*>(selectedActivity);
		m_SelectedScene = selectedScene;
		RTEAssert(m_SelectedActivity && m_SelectedScene, "Trying to start a scenario game without an Activity or a Scene!");
	} else {
		m_PreviouslySelectedActivity = m_SelectedActivity;
		m_SelectedActivity = nullptr;
		m_SelectedScene = nullptr;
	}
	// The tech select ComboBoxes aren't children of the config box (dirty hack to allow the drop-down list to extend beyond the parent box bounds without clipping) so we need to set their visibility separately.
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		m_TeamTechComboBoxes[team]->SetVisible(enable);
	}
	if (enable && m_SelectedActivity && m_SelectedScene) {
		if (!m_TechListFetched) {
			PopulateTechComboBoxes();
		}

		int startingGoldOverride = selectingPreviousActivityWithManuallyAdjustedGold ? m_StartingGoldSlider->GetValue() : -1;
		ResetActivityConfigBox();

		if (startingGoldOverride >= 0) {
			m_StartingGoldSlider->SetValue(startingGoldOverride);
			m_StartingGoldAdjustedManually = true;
			UpdateStartingGoldSliderAndLabel();
		}
		// The game still hosted goes on with what was picked, without hosting it anew, which would drop the player who joined.
		if (NetLobby::IsHosting()) {
			m_MultiplayerComboBox->SetSelectedIndex(static_cast<int>(NetLobby::GetHostedReach()) + 1);
			PlaceHostedPlayers();
		}
	}
}

void ScenarioActivityConfigGUI::ResetActivityConfigBox() {
	m_ActivityDifficultyLabel->SetText(" " + Activity::GetDifficultyString(m_ActivityDifficultySlider->GetValue()));

	m_StartingGoldAdjustedManually = false;
	UpdateStartingGoldSliderAndLabel();
	m_StartingGoldSlider->SetEnabled(m_SelectedActivity->GetGoldSwitchEnabled());

	m_FogOfWarCheckbox->SetCheck(m_SelectedActivity->GetDefaultFogOfWar() > 0);
	m_FogOfWarCheckbox->SetEnabled(m_SelectedActivity->GetFogOfWarSwitchEnabled());

	m_RequireClearPathToOrbitCheckbox->SetCheck(m_SelectedActivity->GetDefaultRequireClearPathToOrbit() > 0);
	m_RequireClearPathToOrbitCheckbox->SetEnabled(m_SelectedActivity->GetRequireClearPathToOrbitSwitchEnabled());

	m_DeployUnitsCheckbox->SetCheck(m_SelectedActivity->GetDefaultDeployUnits() > 0);
	m_DeployUnitsCheckbox->SetEnabled(m_SelectedActivity->GetDeployUnitsSwitchEnabled());

	m_StartGameButton->SetVisible(false);
	m_StartErrorLabel->SetVisible(true);

	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
			m_PlayerBoxes[player][team]->SetDrawType(GUICollectionBox::Color);
			m_PlayerBoxes[player][team]->SetDrawColor(c_GUIColorBlue);
		}
		if (player < Players::MaxPlayerCount) {
			if (const Icon* playerDeviceIcon = GetPlayerIcon(player)) {
				m_PlayerBoxes[player][TeamRows::DisabledTeam]->SetDrawImage(new AllegroBitmap(playerDeviceIcon->GetBitmaps32()[0]));
			}
			m_PlayerBoxes[player][TeamRows::DisabledTeam]->SetDrawType(GUICollectionBox::Image);
		} else {
			int cpuInitialTeam = TeamRows::DisabledTeam;
			m_LockedCPUTeam = m_SelectedActivity->GetCPUTeam();
			if (m_LockedCPUTeam != Activity::Teams::NoTeam) {
				cpuInitialTeam = m_LockedCPUTeam;
				m_CPULockLabel->SetPositionAbs(m_CPULockLabel->GetXPos(), m_TeamNameLabels.at(m_LockedCPUTeam)->GetYPos());
				m_CPULockLabel->SetVisible(true);
			} else {
				m_CPULockLabel->SetVisible(false);
			}
			std::vector<int> cpuInitialTeams;
			if (m_SelectedActivity->GetHumansCanSpectate()) {
				// Humans can just watch this Activity, so every team starts out given to the CPU. Putting a human player on a team still takes it over from the CPU as usual.
				for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
					if (m_SelectedActivity->TeamActive(team)) {
						cpuInitialTeams.push_back(team);
					}
				}
			}
			if (cpuInitialTeams.empty()) {
				cpuInitialTeams.push_back(cpuInitialTeam);
			}
			const Icon* cpuIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
			for (int team: cpuInitialTeams) {
				m_PlayerBoxes.at(player).at(team)->SetDrawType(GUICollectionBox::Image);
				if (cpuIcon) {
					m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(team)->SetDrawImage(new AllegroBitmap(cpuIcon->GetBitmaps32()[0]));
				}
			}
		}
	}

	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		const Icon* teamIcon = nullptr;
		if (m_SelectedActivity->TeamActive(team)) {
			teamIcon = m_SelectedActivity->GetTeamIcon(team);
			if (!teamIcon) {
				teamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Team " + std::to_string(team + 1) + " Default"));
			}
			m_TeamNameLabels.at(team)->SetText(m_SelectedActivity->GetTeamName(team));
		} else {
			teamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Locked Team"));
			m_TeamNameLabels.at(team)->SetText("Unavailable");
		}
		if (teamIcon) {
			m_TeamIconBoxes.at(team)->SetDrawImage(new AllegroBitmap(teamIcon->GetBitmaps32()[0]));
		}

		m_TeamTechComboBoxes.at(team)->SetVisible(m_SelectedActivity->TeamActive(team));

		std::string teamModule = m_SelectedActivity->GetTeamTech(team);
		int teamModuleID = g_PresetMan.GetModuleID(teamModule);

		if (teamModuleID != -1) {
			auto items = m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList();
			for (int i = 0; i < items->size(); i++) {
				if (teamModuleID == items->at(i)->m_ExtraIndex) {
					teamModuleID = i;
				}
			}
			m_TeamTechComboBoxes.at(team)->SetSelectedIndex(teamModuleID);
		} else {
			m_TeamTechComboBoxes.at(team)->SetSelectedIndex(0);
		}

		m_TeamTechComboBoxes.at(team)->SetEnabled(m_SelectedActivity->GetTeamTechSwitchEnabled(team));

		m_TeamAISkillSliders.at(team)->SetVisible(m_SelectedActivity->TeamActive(team));
		m_TeamAISkillLabels.at(team)->SetVisible(m_SelectedActivity->TeamActive(team));
	}
	if (const Icon* disabledTeamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Disabled Team"))) {
		m_TeamIconBoxes.at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(disabledTeamIcon->GetBitmaps32()[0]));
	}
}

NetLobby::Setup ScenarioActivityConfigGUI::GetLANGameSetup(bool pickRandomTechs) {
	NetLobby::Setup setup;
	setup.ActivityClass = m_SelectedActivity->GetClassName();
	setup.ActivityPreset = m_SelectedActivity->GetModuleAndPresetName();
	setup.ScenePreset = m_SelectedScene->GetModuleAndPresetName();
	setup.Difficulty = m_ActivityDifficultySlider->GetValue();
	setup.StartingGold = (m_StartingGoldSlider->GetValue() == m_StartingGoldSlider->GetMaximum()) ? 1000000000 : static_cast<int>(std::floor(m_StartingGoldSlider->GetValue()));
	setup.RequireClearPathToOrbit = m_RequireClearPathToOrbitCheckbox->GetCheck();
	setup.FogOfWar = m_FogOfWarCheckbox->GetCheck();
	setup.DeployUnits = m_DeployUnitsCheckbox->GetCheck();

	setup.Occupied = NetLobby::GetRoster().occupied;
	setup.Revision = NetLobby::GetRoster().revision;
	setup.PlayerTeams.fill(Activity::Teams::NoTeam);
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
				setup.PlayerTeams[player] = team;
			}
		}
		if (m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(team)->GetDrawType() == GUICollectionBox::Image) {
			setup.CPUs |= 1 << team;
		}
		if (const GUIListPanel::Item* techItem = m_TeamTechComboBoxes.at(team)->GetSelectedItem()) {
			if (techItem->m_ExtraIndex == -2) {
				setup.TeamTechs[team] = "-All-";
			} else if (techItem->m_ExtraIndex == -1) {
				setup.TeamTechs[team] = pickRandomTechs ? g_PresetMan.GetDataModuleName(m_TeamTechComboBoxes.at(team)->GetItem(RandomNum<int>(2, m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList()->size() - 1))->m_ExtraIndex) : "-Random-";
			} else {
				setup.TeamTechs[team] = g_PresetMan.GetDataModuleName(techItem->m_ExtraIndex);
			}
		}
		setup.TeamAISkills[team] = m_TeamAISkillSliders.at(team)->IsEnabled() ? m_TeamAISkillSliders.at(team)->GetValue() : Activity::AISkillSetting::DefaultSkill;
	}
	return setup;
}

std::string ScenarioActivityConfigGUI::GetLANGameStatus(bool& canStart) {
	canStart = false;
	NetLobby::Setup setup = GetLANGameSetup(false);
	if (!NetLobby::HasPeer()) {
		if (m_LANPeerLeft && m_LANPeerLeftTimer.GetElapsedRealTimeMS() < 4000) {
			return m_LANPeerName + " left the game.";
		}
		// The title says what there is to say about the server, so there is nothing to add under it.
		if (!NetLobby::GetServerStatus().empty()) {
			return "";
		}
		return NetLobby::GetHostedReach() == NetLobby::Reach::OnlinePrivate ? "Waiting for a player to join. Give them the code." : "Waiting for a player to join. They find your game in their Multiplayer menu.";
	}
	if (NetLobby::IsStarting()) {
		return "Waiting for everyone to confirm...";
	}
	if (std::string disagreement = NetLobby::GetDisagreement(); !disagreement.empty()) {
		return disagreement;
	}
	if (std::string error = setup.TeamError(*m_SelectedActivity); !error.empty()) {
		return error;
	}
	canStart = NetLobby::GetRoster().CanStart(*m_SelectedActivity);
	return canStart ? "Everyone is ready." : "Waiting for players to ready up.";
}

bool ScenarioActivityConfigGUI::CanPlace(int player, int row) const {
	return (row == TeamRows::DisabledTeam || m_SelectedActivity->TeamActive(row)) && row != m_LockedCPUTeam && (m_LockedCPUTeam == Activity::Teams::NoTeam || player != PlayerColumns::PlayerCPU);
}

const Icon* ScenarioActivityConfigGUI::GetPlayerIcon(int player) const {
	if (player == PlayerColumns::PlayerCPU) {
		return dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
	}
	if (NetLobby::IsHosting() || NetLobby::IsJoined()) {
		return g_UInputMan.GetDeviceIcon(player == NetLobby::GetLocalPlayer() ? NetLobby::GetOwnDevice() : NetLobby::GetRoster().GetPlayer(player).device);
	}
	return g_UInputMan.GetSchemeIcon(player);
}

void ScenarioActivityConfigGUI::PlaceInColumn(int player, int row) {
	for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
		GUICollectionBox* cell = m_PlayerBoxes.at(player).at(team);
		if (team == row) {
			cell->SetDrawType(GUICollectionBox::Image);
			if (const Icon* icon = GetPlayerIcon(player)) {
				cell->SetDrawImage(new AllegroBitmap(icon->GetBitmaps32()[0]));
			}
		} else {
			cell->SetDrawType(GUICollectionBox::Color);
			cell->SetDrawColor(c_GUIColorBlue);
		}
	}
}

void ScenarioActivityConfigGUI::RefreshLANIcons() {
	const auto& roster = NetLobby::GetRoster();
	int open = NetLobby::GetCapacity() - std::popcount(roster.occupied);
	auto* font = m_GUIControlManager->GetSkin()->GetFont("FontSmall.png");
	for (int slot = 0; slot < 4; ++slot) {
		auto* label = m_RosterLabels[slot];
		const auto& player = roster.GetPlayer(slot);
		if (!(roster.occupied & (1 << slot))) {
			label->SetText(std::format("P{}   {}", slot + 1, open-- > 0 ? "Open" : "Unavailable"));
			continue;
		}
		const auto device = player.device == InputDevice::DEVICE_KEYB_ONLY ? "Keys" : player.device == InputDevice::DEVICE_MOUSE_KEYB ? "Mouse" : "Pad";
		const auto team = roster.GetSetup().PlayerTeams[slot];
		const auto status = !player.compatible ? "Not matched" : team < 0 ? "Choosing" : !slot ? "Host" : roster.ready & (1 << slot) ? "Ready" : "Waiting";
		const auto prefix = std::format("P{}{}  ", slot + 1, slot == NetLobby::GetLocalPlayer() ? " (you)" : "");
		const auto suffix = std::format("   {}   {}   {}", device, team < 0 ? "-" : "Team " + std::to_string(team + 1), status);
		std::string name = player.name;
		if (font->CalculateWidth(prefix + name + suffix) > label->GetWidth()) {
			while (!name.empty() && font->CalculateWidth(prefix + name + "..." + suffix) > label->GetWidth()) {
				name.pop_back();
			}
			name += "...";
		}
		label->SetText(prefix + name + suffix);
	}
	std::array<int, 4> devices;
	for (int slot = 0; slot < 4; ++slot) {
		devices[slot] = NetLobby::GetRoster().GetPlayer(slot).device;
	}
	if (devices != m_LANShownDevices) {
		m_LANShownDevices = devices;
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
				if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
					PlaceInColumn(player, team);
					break;
				}
			}
		}
	}
}

bool ScenarioActivityConfigGUI::SelectTech(int team, const std::string& tech) {
	int moduleID = tech == "-All-" ? -2 : (tech == "-Random-" ? -1 : g_PresetMan.GetModuleID(tech));
	if (moduleID < 0 && tech != "-All-" && tech != "-Random-") {
		return false;
	}
	const std::vector<GUIListPanel::Item*>* items = m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList();
	for (size_t index = 0; index < items->size(); ++index) {
		if (items->at(index)->m_ExtraIndex == moduleID) {
			m_TeamTechComboBoxes.at(team)->SetSelectedIndex(static_cast<int>(index));
			return true;
		}
	}
	return false;
}

void ScenarioActivityConfigGUI::ApplySetup(const NetLobby::Setup& setup) {
	auto onOrOff = [](bool on) { return on ? "On" : "Off"; };
	m_ActivityDifficultySlider->SetValue(setup.Difficulty);
	m_ActivityDifficultyLabel->SetText(" " + Activity::GetDifficultyString(setup.Difficulty));
	m_StartingGoldAdjustedManually = true;
	m_StartingGoldSlider->SetValue(std::min<int>(setup.StartingGold, m_StartingGoldSlider->GetMaximum()));
	UpdateStartingGoldSliderAndLabel();
	m_RequireClearPathToOrbitCheckbox->SetCheck(setup.RequireClearPathToOrbit ? GUICheckbox::Checked : GUICheckbox::Unchecked);
	m_FogOfWarCheckbox->SetCheck(setup.FogOfWar ? GUICheckbox::Checked : GUICheckbox::Unchecked);
	m_DeployUnitsCheckbox->SetCheck(setup.DeployUnits ? GUICheckbox::Checked : GUICheckbox::Unchecked);
	m_LANSwitchesLabel->SetText(std::string("Clear path to orbit required: ") + onOrOff(setup.RequireClearPathToOrbit) + "      Fog of War: " + onOrOff(setup.FogOfWar) + "      Deploy units: " + onOrOff(setup.DeployUnits));

	// The other machine is not to be trusted with which teams there are.
	auto rowOfTeam = [](int team) { return (team >= Activity::Teams::TeamOne && team < Activity::Teams::MaxTeamCount) ? team : static_cast<int>(TeamRows::DisabledTeam); };
	for (int slot = 0; slot < 4; ++slot) {
		PlaceInColumn(slot, (setup.Occupied & (1 << slot)) ? rowOfTeam(setup.PlayerTeams[slot]) : -1);
	}
	PlaceInColumn(PlayerColumns::PlayerCPU, setup.CPUs ? -1 : static_cast<int>(TeamRows::DisabledTeam));
	for (int team = 0; team < 4; ++team) {
		if (setup.CPUs & (1 << team)) {
			HandleClickOnPlayerTeamSetupCell(PlayerColumns::PlayerCPU, team);
		}
	}
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		SelectTech(team, setup.TeamTechs[team]);
		m_TeamAISkillSliders.at(team)->SetValue(setup.TeamAISkills[team]);
		m_TeamAISkillLabels.at(team)->SetText(Activity::GetAISkillString(setup.TeamAISkills[team]));
	}
}

int ScenarioActivityConfigGUI::GetPickedReach() {
	// While the list is open its selection follows the mouse, so what was picked is what it was before.
	if (!m_MultiplayerComboBox->IsDropped()) {
		const GUIListPanel::Item* picked = m_MultiplayerComboBox->GetSelectedItem();
		m_PickedReach = picked ? picked->m_ExtraIndex : -1;
	}
	return m_PickedReach;
}

bool ScenarioActivityConfigGUI::StartHostingGame(NetLobby::Reach reach) {
	if (!m_CanHost) {
		return false;
	}
	m_MultiplayerComboBox->SetSelectedIndex(static_cast<int>(reach) + 1);
	// Online the game goes by the player's name, so it waits for them to set one.
	if (reach != NetLobby::Reach::LAN && !NetLobby::HasPlayerName()) {
		m_GUIControlManager->GetManager()->SetFocus(m_PlayerNameTextBox);
		return false;
	}
	if (!NetLobby::StartHosting(reach)) {
		m_MultiplayerComboBox->SetSelectedIndex(0);
		return false;
	}
	PlaceHostedPlayers();
	return true;
}

void ScenarioActivityConfigGUI::PlaceHostedPlayers() {
	m_LANHadPeer = NetLobby::HasPeer();
	m_LANGuestsWereReady = false;
	m_LANPeerLeft = false;
	m_LANPeerName.clear();
	for (int slot = 1; slot < 4; ++slot) {
		PlaceInColumn(slot, (NetLobby::GetRoster().occupied & (1 << slot)) ? static_cast<int>(TeamRows::DisabledTeam) : -1);
	}
}

void ScenarioActivityConfigGUI::RestoreHostedGame(const NetLobby::Setup& setup, NetLobby::Reach reach) {
	ApplySetup(setup);
	m_LANHadPeer = NetLobby::HasPeer();
	m_LANGuestsWereReady = false;
	m_LANPeerLeft = false;
	if (!NetLobby::IsHosting()) {
		StartHostingGame(reach);
	}
}

void ScenarioActivityConfigGUI::UpdateLANLook() {
	bool joined = NetLobby::IsJoined();
	bool inLANGame = joined || NetLobby::IsHosting();
	bool askingForName = IsAskingForName();
	if (int look = joined ? 2 : (inLANGame ? 1 : (askingForName ? 3 : 0)); look != m_LANLook) {
		m_LANLook = look;
		// A LAN game always has something to say about how it is coming along, so that gets a row of its own above the button. So does asking for a name, which goes on the row below.
		const int contentHeight = inLANGame ? 352 : askingForName ? 320 : 298;
		auto* notice = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelOnlineNotice"));
		notice->SetText(NetLobby::c_OnlineNotice);
		notice->SetPositionRel(10, contentHeight);
		notice->SetVisible(!joined && m_CanHost && !NetLobby::GetServerAddressText().empty());
		const int height = contentHeight + (notice->GetVisible() ? notice->GetHeight() : 0);
		m_ActivityConfigBox->Resize(m_ActivityConfigBox->GetWidth(), height);
		const int available = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("ConfigRoot"))->GetHeight();
		m_ActivityConfigBox->SetPositionRel(m_ActivityConfigBox->GetRelXPos(), std::min((available - 298) / 2, available - height));
		m_StartErrorLabel->SetPositionRel(15, look != 0 ? 266 : 270);
		m_StartErrorLabel->Resize(497, look != 0 ? 24 : 20);
		m_StartGameButton->SetPositionRel(214, look != 0 ? 293 : 270);
		m_StartGameButton->SetText("Start Game");
		m_CancelConfigButton->SetText(joined ? "Leave" : "Cancel");
		m_TitleLabel->SetText(m_DefaultTitle);
	}
	// What the player who joined can't change shows as its value alone, since nothing about a control tells that it is locked.
	m_ActivityDifficultySlider->SetVisible(!joined);
	m_StartingGoldSlider->SetVisible(!joined);
	m_RequireClearPathToOrbitCheckbox->SetVisible(!joined);
	m_FogOfWarCheckbox->SetVisible(!joined);
	m_DeployUnitsCheckbox->SetVisible(!joined);
	m_LANSwitchesLabel->SetVisible(joined);
	if (joined) {
		for (GUISlider* teamAISkillSlider: m_TeamAISkillSliders) {
			teamAISkillSlider->SetVisible(false);
		}
	}
	bool canHost = !joined && m_CanHost;
	m_MultiplayerLabel->SetVisible(canHost);
	m_MultiplayerComboBox->SetVisible(canHost);
	m_PlayerNameLabel->SetVisible(askingForName);
	m_PlayerNameTextBox->SetVisible(askingForName);
	// The title makes way for the Multiplayer list, and takes two lines when it has to.
	if (int titleX = canHost ? 250 : 0; m_TitleLabel->GetRelXPos() != titleX) {
		m_TitleLabel->SetPositionRel(titleX, 0);
		m_TitleLabel->Resize(canHost ? 212 : m_ActivityConfigBox->GetWidth(), m_TitleLabel->GetHeight());
	}
	m_LANSceneButton->SetVisible(NetLobby::IsHosting() && m_CompatibleScenes.size() > 1);
	m_LANSceneButton->SetEnabled(!NetLobby::IsStarting());
	if (m_LANSceneButton->GetVisible()) {
		m_LANSceneButton->SetText("Scene: " + m_SelectedScene->GetPresetName());
	}
	m_MultiplayerComboBox->SetEnabled(!NetLobby::IsStarting());
	m_LANControlsButton->SetEnabled(!NetLobby::IsStarting());
	m_LANControlsButton->SetVisible(inLANGame);
	if (!NetLobby::IsHosting() || NetLobby::IsStarting() || m_KickTimer.IsPastRealMS(4000)) {
		m_ConfirmKick = 0;
	}
	const auto& roster = NetLobby::GetRoster();
	for (int slot = 0; slot < 4; ++slot) {
		auto* label = m_RosterLabels[slot];
		label->SetVisible(inLANGame);
		if (slot) {
			auto* button = m_KickButtons[slot];
			const auto& player = roster.GetPlayer(slot);
			const bool show = NetLobby::IsHosting() && !player.name.empty() && roster.Allows(0, MatchAction::Kick, -1, slot);
			button->SetVisible(show);
			button->SetEnabled(show && !NetLobby::IsStarting());
			button->SetText(m_ConfirmKick && player.session == m_ConfirmKick ? "Confirm" : std::format("Kick P{}", slot + 1));
			if (label->GetWidth() != (show ? 194 : 255)) {
				label->Resize(show ? 194 : 255, label->GetHeight());
			}
		}
	}
	m_LANControlsButton->SetText("Controls: " + NetLobby::GetOwnControlsName());
}

bool ScenarioActivityConfigGUI::UpdateAsHost(std::string& status, bool& canStart) {
	// Publish host edits before draining requests. A menu refresh must never
	// overwrite a guest's new placement with the previous frame's column.
	NetLobby::SetHostedSetup(GetLANGameSetup(false));
	const auto& roster = NetLobby::GetRoster();
	const auto previous = roster.GetSetup();
	for (int slot = 1; slot < 4; ++slot) {
		if (!roster.GetPlayer(slot).name.empty()) {
			m_LANPeerName = roster.GetPlayer(slot).name;
			break;
		}
	}
	NetLobby::Update();
	const auto& current = roster.GetSetup();
	if (current.Revision != previous.Revision) {
		for (int slot = 1; slot < 4; ++slot) {
			PlaceInColumn(slot, !(roster.occupied & (1 << slot)) ? -1 : current.PlayerTeams[slot] < 0 ? static_cast<int>(TeamRows::DisabledTeam) : current.PlayerTeams[slot]);
		}
		for (int team = 0; team < 4; ++team) {
			if (previous.TeamTechs[team] != current.TeamTechs[team]) {
				SelectTech(team, current.TeamTechs[team]);
			}
		}
	}
	for (int team = 0; team < 4; ++team) {
		m_TeamTechComboBoxes[team]->SetEnabled(!NetLobby::IsStarting() && roster.TechOwner(team) <= 0 && m_SelectedActivity->GetTeamTechSwitchEnabled(team));
	}
	bool hasPeer = NetLobby::HasPeer();
	if (hasPeer != m_LANHadPeer) {
		m_LANHadPeer = hasPeer;
		m_LANPeerLeft = !hasPeer;
		if (hasPeer) {
			g_GUISound.EnterMenuSound()->Play();
		} else {
			m_LANPeerLeftTimer.Reset();
			g_GUISound.BackButtonPressSound()->Play();
		}
	}
	RefreshLANIcons();
	NetLobby::SetHostedSetup(GetLANGameSetup(false));
	status = GetLANGameStatus(canStart);
	if (m_ReachTimer.IsPastRealMS(5000) || m_ReachRevision != roster.revision || NetLobby::IsStarting()) {
		m_ConfirmReach = -2;
	}
	if (m_ConfirmReach >= -1) {
		const auto& mode = m_MultiplayerComboBox->GetListPanel()->GetItem(m_ConfirmReach + 1)->m_Name;
		status = std::format("Disconnect all guests? Select {} again to confirm.", mode);
	} else if (m_ConfirmKick) {
		for (int slot = 1; slot < 4; ++slot) {
			const auto& player = roster.GetPlayer(slot);
			if (player.session == m_ConfirmKick) {
				status = std::format("Remove P{} ({}) from the lobby? Press Confirm to kick.", slot + 1, player.name);
				break;
			}
		}
	}
	if (canStart && !m_LANCouldStart) {
		g_GUISound.ConfirmSound()->Play();
	}
	m_LANCouldStart = canStart;
	// A restart only starts the game as it was. Once the joiner stops being ready, or the setup changes, the host starts it as ever.
	const bool guestsReady = hasPeer && roster.ready == (roster.occupied & ~1);
	if (m_LANGuestsWereReady && !guestsReady) {
		NetLobby::EndRestart();
	}
	m_LANGuestsWereReady = guestsReady;
	if (canStart && NetLobby::IsRestarting()) {
		StartGame();
	}
	// How the game before this one ended is what there is to say first, to the players who come back from it, then what there is to say about the lobby server.
	const std::string& lastGameEnding = NetLobby::WasCancelled() ? NetLobby::GetError() : NetLockstep::GetLastGameEnding();
	const std::string& code = NetLobby::GetHostedCode();
	if (!lastGameEnding.empty() || !NetLobby::GetServerStatus().empty()) {
		const auto& message = lastGameEnding.empty() ? NetLobby::GetServerStatus() : lastGameEnding;
		m_TitleLabel->SetText(code.empty() ? message.substr(0, 60) : "Code: " + code + "   " + message.substr(0, 44));
	} else if (NetLobby::IsOnline()) {
		m_TitleLabel->SetText(std::string("ONLINE GAME") + (NetLobby::IsRelayed() ? " (relayed)" : "") + (code.empty() ? "" : "   Code: " + code));
	} else {
		m_TitleLabel->SetText(std::format("LAN GAME   {}/{}   {}", std::popcount(roster.occupied), NetLobby::GetCapacity(), m_SelectedActivity->GetPresetName()));
	}

	if (NetLobby::GameIsToStart()) {
		if (NetLobby::LaunchGame()) {
			SetEnabled(false);
			return true;
		}
		NetLobby::CancelStart("Could not start this setup.");
	}
	return false;
}

bool ScenarioActivityConfigGUI::UpdateAsJoiner(int mouseX, int mouseY) {
	const NetLobby::Setup& setup = NetLobby::GetSetup();
	// Asking the host for a tech that it doesn't give leaves the screen showing what was asked for, so it gets filled in again after a while.
	if (!m_SetupApplied || setup != m_AppliedSetup || (!m_RequestedTech.empty() && m_RequestTimer.GetElapsedRealTimeMS() > 1000)) {
		ApplySetup(setup);
		m_AppliedSetup = setup;
		m_SetupApplied = true;
		m_RequestedTech.clear();
	}
	RefreshLANIcons();
	UpdatePlayerTeamSetupCell(mouseX, mouseY);

	int hostTeam = setup.PlayerTeams[0];
	int ownTeam = setup.PlayerTeams[NetLobby::GetLocalPlayer()];
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		// The first occupied slot on a team picks its tech.
		bool ownsTech = !setup.Picking && !NetLobby::IsStarting() && NetLobby::GetRoster().TechOwner(team) == NetLobby::GetLocalPlayer() && m_SelectedActivity->GetTeamTechSwitchEnabled(team);
		m_TeamTechComboBoxes.at(team)->SetEnabled(ownsTech);
		if (ownsTech && !m_TeamTechComboBoxes.at(team)->IsDropped()) {
			std::string pickedTech = GetLANGameSetup(false).TeamTechs[team];
			if (pickedTech != setup.TeamTechs[team] && pickedTech != m_RequestedTech) {
				NetLobby::SendRequest("tech " + pickedTech);
				m_RequestedTech = pickedTech;
				m_RequestTimer.Reset();
			}
		}
	}

	const std::string& hostName = NetLobby::GetHostName();
	std::string status;
	bool canBeReady = false;
	if (NetLobby::IsStarting()) {
		status = "Waiting for the host to start...";
	} else if (setup.Picking) {
		status = hostName + " is picking an activity and map.";
	} else if (std::string disagreement = NetLobby::GetDisagreement(); !disagreement.empty()) {
		status = "You can't play this game: " + disagreement;
	} else if (ownTeam == Activity::Teams::NoTeam) {
		status = std::format("Pick a team in your column (P{}).", NetLobby::GetLocalPlayer() + 1);
	} else if (hostTeam == Activity::Teams::NoTeam) {
		status = hostName + " is not on a team yet.";
	} else if (std::string error = setup.TeamError(*m_SelectedActivity); !error.empty()) {
		status = error;
	} else {
		canBeReady = true;
		if (NetLobby::IsReady()) {
			status = "You are ready. Waiting for " + hostName + " to start the game...";
		} else if (!NetLobby::GetChangeSinceReady().empty()) {
			status = NetLobby::GetChangeSinceReady() + " Press Ready again.";
		} else {
			status = "Press Ready when you are good to go.";
		}
	}
	if (!canBeReady && NetLobby::IsReady()) {
		NetLobby::SetReady(false);
	} else if (canBeReady && NetLobby::IsRestarting()) {
		NetLobby::SetReady(true);
		NetLobby::EndRestart();
	}
	if (m_LANWasReady && !NetLobby::IsReady() && !NetLobby::GetChangeSinceReady().empty()) {
		g_GUISound.UserErrorSound()->Play();
	}
	m_LANWasReady = NetLobby::IsReady();

	const std::string& lastGameEnding = NetLobby::WasCancelled() ? NetLobby::GetError() : NetLockstep::GetLastGameEnding();
	const auto& code = NetLobby::GetHostedCode();
	const auto title = !lastGameEnding.empty() ? lastGameEnding : m_SelectedActivity->GetPresetName() + " on " + m_SelectedScene->GetPresetName();
	m_TitleLabel->SetText((code.empty() ? "" : "Code: " + code + "   ") + title.substr(0, 60));
	m_StartErrorLabel->SetText(status);
	m_StartErrorLabel->SetVisible(true);
	m_StartGameButton->SetVisible(canBeReady);
	m_StartGameButton->SetText(NetLobby::IsReady() ? "Cancel Ready" : "Ready");
	if (canBeReady && !NetLobby::IsReady()) {
		m_GUIControlManager->GetManager()->SetFocus(m_StartGameButtonBlinkTimer.AlternateReal(500) ? m_StartGameButton : nullptr);
	}
	return HandleInputEvents();
}

void ScenarioActivityConfigGUI::StartGame() {
	if (NetLobby::IsHosting()) {
		// The game gets made from the setup on both machines, once the other one has confirmed that it is starting too. See Update.
		NetLobby::StartGame(GetLANGameSetup(true));
		return;
	}
	GameActivity* gameActivity = dynamic_cast<GameActivity*>(m_SelectedActivity->Clone());

	gameActivity->SetDifficulty(m_ActivityDifficultySlider->GetValue());
	gameActivity->SetStartingGold((m_StartingGoldSlider->GetValue() == m_StartingGoldSlider->GetMaximum()) ? 1000000000 : static_cast<int>(std::floor(m_StartingGoldSlider->GetValue())));

	gameActivity->SetRequireClearPathToOrbit(m_RequireClearPathToOrbitCheckbox->GetCheck());
	gameActivity->SetFogOfWarEnabled(m_FogOfWarCheckbox->GetCheck());
	g_SceneMan.SetSceneToLoad(m_SelectedScene, true, m_DeployUnitsCheckbox->GetCheck());

	gameActivity->ClearPlayers(false);
	// Humans can choose to just watch some Activities, but there still has to be a human player to watch from, so player one goes on the first CPU team if no humans were put on a team.
	if (m_SelectedActivity->GetHumansCanSpectate() && GetHumanPlayers().empty()) {
		for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
			if (m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(team)->GetDrawType() == GUICollectionBox::Image) {
				gameActivity->AddPlayer(Players::PlayerOne, true, team, 0);
				break;
			}
		}
	}
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
			if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
				if (player == PlayerColumns::PlayerCPU) {
					gameActivity->SetCPUTeam(team);
				} else {
					gameActivity->AddPlayer(player, true, team, 0);
					break;
				}
			}
		}
	}

	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		if (const GUIListPanel::Item* techItem = m_TeamTechComboBoxes.at(team)->GetSelectedItem()) {
			if (techItem->m_ExtraIndex == -2) {
				gameActivity->SetTeamTech(team, "-All-");
			} else if (techItem->m_ExtraIndex == -1) {
				gameActivity->SetTeamTech(team, g_PresetMan.GetDataModuleName(m_TeamTechComboBoxes.at(team)->GetItem(RandomNum<int>(2, m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList()->size() - 1))->m_ExtraIndex));
			} else {
				gameActivity->SetTeamTech(team, g_PresetMan.GetDataModuleName(techItem->m_ExtraIndex));
			}
		}
		gameActivity->SetTeamAISkill(team, (m_TeamAISkillSliders.at(team)->IsEnabled()) ? m_TeamAISkillSliders.at(team)->GetValue() : Activity::AISkillSetting::DefaultSkill);
	}
	g_LuaMan.FileCloseAll();
	g_ActivityMan.SetStartActivity(gameActivity);
}

bool ScenarioActivityConfigGUI::Update(int mouseX, int mouseY) {
	UpdateLANLook();
	if (NetLobby::IsJoined()) {
		return UpdateAsJoiner(mouseX, mouseY);
	}
	UpdatePlayerTeamSetupCell(mouseX, mouseY);

	int teamsWithPlayers = 0;
	bool teamWithHumans = false;
	int humansInTeams = 0;
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		bool foundPlayer = false;
		if (m_SelectedActivity->TeamActive(team)) {
			for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
				if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
					foundPlayer = true;
					if (player != PlayerColumns::PlayerCPU) {
						humansInTeams++;
						teamWithHumans = true;
					}
				}
			}
			if (foundPlayer) {
				teamsWithPlayers++;
			}
		}
	}

	int maxHumanPlayers = m_SelectedActivity->GetMaxPlayerSupport();
	int minTeamsRequired = m_SelectedActivity->GetMinTeamsRequired();

	std::vector humanPlayers = GetHumanPlayers();
	std::string errorMessage = "";
	if (humansInTeams > maxHumanPlayers) {
		errorMessage = "Too many players assigned! Max for this activity is " + std::to_string(maxHumanPlayers);
	} else if (minTeamsRequired > teamsWithPlayers) {
		errorMessage = "Assign players to at least " + std::to_string(minTeamsRequired) + " of the teams!";
	} else if (teamWithHumans == 0 && !m_SelectedActivity->GetHumansCanSpectate()) {
		errorMessage = "Assign human players to at least one team!";
	} else if (!NetLobby::IsHosting() && g_UInputMan.CheckMultiMouseKeyboardEnabled(humanPlayers) && !g_UInputMan.AllPlayerInputDevicesKnown(humanPlayers)) {
		errorMessage = "Some players have not set keyboard or mouse devices. Please go to input settings to configure!";
	}

	bool canStart = errorMessage.empty();
	if (IsAskingForName()) {
		errorMessage = "Set your name first, on the line below.";
		canStart = false;
	}
	// A LAN game is kept going whatever is wrong with the teams, since the player who joins is who puts that right.
	if (NetLobby::IsHosting() && UpdateAsHost(errorMessage, canStart)) {
		return true;
	}
	m_StartErrorLabel->SetText(errorMessage);
	m_StartErrorLabel->SetVisible(!errorMessage.empty());
	m_StartGameButton->SetVisible(canStart);

	if (m_StartGameButton->GetVisible()) {
		m_GUIControlManager->GetManager()->SetFocus(m_StartGameButtonBlinkTimer.AlternateReal(500) ? m_StartGameButton : nullptr);
	}

	return HandleInputEvents();
}

void ScenarioActivityConfigGUI::UpdateStartingGoldSliderAndLabel() {
	if (!m_StartingGoldAdjustedManually) {
		if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::CakeDifficulty && m_SelectedActivity->GetDefaultGoldCakeDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldCakeDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::EasyDifficulty && m_SelectedActivity->GetDefaultGoldEasyDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldEasyDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::MediumDifficulty && m_SelectedActivity->GetDefaultGoldMediumDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMediumDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::HardDifficulty && m_SelectedActivity->GetDefaultGoldHardDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldHardDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::NutsDifficulty && m_SelectedActivity->GetDefaultGoldNutsDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldNutsDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::MaxDifficulty && m_SelectedActivity->GetDefaultGoldMaxDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMaxDifficulty());
		} else if (m_SelectedActivity->GetDefaultGoldMaxDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMaxDifficulty());
		} else {
			m_StartingGoldSlider->SetValue(2000);
		}
	}
	std::string goldString(16, '\0');
	if (m_StartingGoldSlider->GetValue() == m_StartingGoldSlider->GetMaximum()) {
		std::snprintf(goldString.data(), goldString.size(), " %c Infinite", -58);
	} else {
		int startGold = m_StartingGoldSlider->GetValue();
		std::snprintf(goldString.data(), goldString.size(), " %c %d oz", -58, startGold);
	}
	m_StartingGoldLabel->SetText(goldString);
}

void ScenarioActivityConfigGUI::UpdatePlayerTeamSetupCell(int mouseX, int mouseY) {
	if (const GUICollectionBox* hoveredCell = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControlUnderPoint(mouseX, mouseY, m_PlayersAndTeamsConfigBox, 1))) {
		int hoveredPlayer = PlayerColumns::PlayerColumnCount;
		int hoveredTeam = TeamRows::TeamRowCount;
		for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
			for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
				if (m_PlayerBoxes.at(player).at(team) == hoveredCell) {
					hoveredPlayer = player;
					hoveredTeam = team;
				} else if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Color) {
					m_PlayerBoxes.at(player).at(team)->SetDrawColor(c_GUIColorBlue);
				}
			}
		}
		bool canClick = hoveredPlayer < PlayerColumns::PlayerColumnCount && CanPlace(hoveredPlayer, hoveredTeam) && m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawType() != GUICollectionBox::Image;
		// In a LAN game each player puts themselves on a team, and the CPU is the host's to place.
		if (NetLobby::IsHosting()) {
			canClick = canClick && (hoveredPlayer == Players::PlayerOne || hoveredPlayer == PlayerColumns::PlayerCPU);
		} else if (NetLobby::IsJoined()) {
			canClick = canClick && !NetLobby::GetSetup().Picking && hoveredPlayer == NetLobby::GetLocalPlayer() && (hoveredTeam == TeamRows::DisabledTeam || m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(hoveredTeam)->GetDrawType() != GUICollectionBox::Image);
		}
		if (canClick && !NetLobby::IsStarting()) {
			if (g_UInputMan.MenuButtonReleased(UInputMan::MenuCursorButtons::MENU_PRIMARY)) {
				if (NetLobby::IsJoined()) {
					// The host is who puts players on teams, so that both machines have them the same.
					NetLobby::SendRequest("team " + std::to_string(hoveredTeam == TeamRows::DisabledTeam ? static_cast<int>(Activity::Teams::NoTeam) : hoveredTeam));
					g_GUISound.FocusChangeSound()->Play();
				} else {
					HandleClickOnPlayerTeamSetupCell(hoveredPlayer, hoveredTeam);
				}
			} else if (m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawType() == GUICollectionBox::Color && m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawColor() != c_GUIColorLightBlue) {
				m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->SetDrawColor(c_GUIColorLightBlue);
				g_GUISound.SelectionChangeSound()->Play();
			}
		}
	}
}

void ScenarioActivityConfigGUI::HandleClickOnPlayerTeamSetupCell(int clickedPlayer, int clickedTeam) {
	m_PlayerBoxes.at(clickedPlayer).at(clickedTeam)->SetDrawType(GUICollectionBox::Image);
	const Icon* playerIcon = GetPlayerIcon(clickedPlayer);
	if (playerIcon) {
		m_PlayerBoxes.at(clickedPlayer).at(clickedTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
	}

	if (clickedPlayer == PlayerColumns::PlayerCPU) {
		if (clickedTeam == TeamRows::DisabledTeam) {
			for (int nonClickedTeam = Activity::Teams::TeamOne; nonClickedTeam < TeamRows::DisabledTeam; ++nonClickedTeam) {
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawColor(c_GUIColorBlue);
			}
		} else {
			m_PlayerBoxes.at(clickedPlayer).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Color);
			m_PlayerBoxes.at(clickedPlayer).at(TeamRows::DisabledTeam)->SetDrawColor(c_GUIColorBlue);
		}
	} else {
		for (int nonClickedTeam = Activity::Teams::TeamOne; nonClickedTeam < TeamRows::TeamRowCount; ++nonClickedTeam) {
			if (nonClickedTeam != clickedTeam) {
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawColor(c_GUIColorBlue);
			}
		}
	}

	// Remove human players from their team row if a CPU player is added to it, and vice - versa for CPU players.
	if (clickedPlayer == PlayerColumns::PlayerCPU && clickedTeam != TeamRows::DisabledTeam) {
		for (int humanPlayer = Players::PlayerOne; humanPlayer < Players::MaxPlayerCount; ++humanPlayer) {
			if (m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->GetDrawType() == GUICollectionBox::Image) {
				m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->SetDrawColor(c_GUIColorBlue);
				m_PlayerBoxes.at(humanPlayer).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Image);
				playerIcon = GetPlayerIcon(humanPlayer);
				if (playerIcon) {
					m_PlayerBoxes.at(humanPlayer).at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
				}
			}
		}
	} else if (clickedPlayer != PlayerColumns::PlayerCPU && clickedTeam != TeamRows::DisabledTeam && m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->GetDrawType() == GUICollectionBox::Image) {
		m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->SetDrawType(GUICollectionBox::Color);
		m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->SetDrawColor(c_GUIColorBlue);

		int cpuTeamCount = 0;
		for (int teamToCount = Activity::Teams::TeamOne; teamToCount < TeamRows::DisabledTeam; ++teamToCount) {
			if (m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(teamToCount)->GetDrawType() == GUICollectionBox::Image) {
				cpuTeamCount++;
			}
		}
		if (cpuTeamCount == 0) {
			m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Image);
			playerIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
			if (playerIcon) {
				m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
			}
		}
	}
	g_GUISound.FocusChangeSound()->Play();
}

bool ScenarioActivityConfigGUI::HandleInputEvents() {
	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			m_ConfirmReach = -2;
			for (int slot = 1; slot < 4; ++slot) {
				if (guiEvent.GetControl() == m_KickButtons[slot] && NetLobby::IsHosting() && !NetLobby::IsStarting()) {
					const auto session = NetLobby::GetRoster().GetPlayer(slot).session;
					if (session && m_ConfirmKick == session && !m_KickTimer.IsPastRealMS(4000)) {
						NetLobby::Kick(slot);
						PlaceInColumn(slot, -1);
						m_ConfirmKick = 0;
					} else {
						m_ConfirmKick = session;
						m_KickTimer.Reset();
					}
				}
			}
			if (guiEvent.GetControl() == m_LANSceneButton && NetLobby::IsHosting() && !NetLobby::IsStarting() && !m_CompatibleScenes.empty()) {
				auto current = std::find(m_CompatibleScenes.begin(), m_CompatibleScenes.end(), m_SelectedScene);
				if (current != m_CompatibleScenes.end()) {
					++current;
				}
				m_SelectedScene = current == m_CompatibleScenes.end() ? m_CompatibleScenes.front() : *current;
				NetLobby::SetHostedSetup(GetLANGameSetup(false));
				g_GUISound.ItemChangeSound()->Play();
			} else if (guiEvent.GetControl() == m_LANControlsButton) {
				g_GUISound.ButtonPressSound()->Play();
				NetLobby::CycleOwnControls();
			} else if (guiEvent.GetControl() == m_CancelConfigButton) {
				g_GUISound.BackButtonPressSound()->Play();
				if (NetLobby::IsJoined()) {
					// Whoever shows this screen for the joined game stops doing so once it is left.
					NetLobby::Leave();
					continue;
				}
				SetEnabled(false);
			} else if (guiEvent.GetControl() == m_StartGameButton) {
				// Make sure all players have known input devices if multimouse is enabled.
				g_GUISound.ButtonPressSound()->Play();
				if (NetLobby::IsJoined()) {
					NetLobby::SetReady(!NetLobby::IsReady());
					continue;
				}
				StartGame();
				if (NetLobby::IsHosting()) {
					continue;
				}
				SetEnabled(false);
				return true;
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification) {
			if (guiEvent.GetControl() == m_MultiplayerComboBox && guiEvent.GetMsg() == GUIComboBox::Closed) {
				// Picking what is already hosted changes nothing.
				const int pickedReach = GetPickedReach();
				const int currentReach = NetLobby::IsHosting() ? static_cast<int>(NetLobby::GetHostedReach()) : -1;
				const auto& roster = NetLobby::GetRoster();
				if (pickedReach != currentReach && NetLobby::IsHosting() && roster.occupied != 1 &&
				    (m_ConfirmReach != pickedReach || m_ReachRevision != roster.revision || m_ReachTimer.IsPastRealMS(5000))) {
					m_ConfirmKick = 0;
					m_ConfirmReach = pickedReach;
					m_ReachRevision = roster.revision;
					m_ReachTimer.Reset();
					m_MultiplayerComboBox->SetSelectedIndex(currentReach + 1);
					continue;
				}
				m_ConfirmReach = -2;
				if (pickedReach != currentReach) {
					if (NetLobby::IsHosting()) {
						NetLobby::Leave();
						for (int slot = 1; slot < 4; ++slot) {
							PlaceInColumn(slot, TeamRows::DisabledTeam);
						}
						for (int team = 0; team < 4; ++team) {
							m_TeamTechComboBoxes[team]->SetEnabled(m_SelectedActivity->GetTeamTechSwitchEnabled(team));
						}
					}
					if (pickedReach >= 0) {
						NetLockstep::ClearLastGameEnding();
						StartHostingGame(static_cast<NetLobby::Reach>(pickedReach));
					}
				}
			} else if (guiEvent.GetControl() == m_PlayerNameTextBox && guiEvent.GetMsg() == GUITextBox::Enter) {
				NetLobby::SetPlayerName(m_PlayerNameTextBox->GetText());
				m_PlayerNameTextBox->SetText(NetLobby::HasPlayerName() ? NetLobby::GetPlayerName() : "");
				if (IsAskingForName() && NetLobby::HasPlayerName()) {
					StartHostingGame(static_cast<NetLobby::Reach>(GetPickedReach()));
				}
			} else if (guiEvent.GetControl() == m_ActivityDifficultySlider) {
				m_ActivityDifficultyLabel->SetText(" " + Activity::GetDifficultyString(m_ActivityDifficultySlider->GetValue()));
				if (!m_StartingGoldAdjustedManually) {
					UpdateStartingGoldSliderAndLabel();
				}
			} else if (guiEvent.GetControl() == m_StartingGoldSlider) {
				if (guiEvent.GetMsg() == GUISlider::Clicked) {
					m_StartingGoldAdjustedManually = true;
				}
				UpdateStartingGoldSliderAndLabel();
			} else if (guiEvent.GetMsg() == GUISlider::Changed) {
				for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; team++) {
					if (guiEvent.GetControl() == m_TeamAISkillSliders.at(team)) {
						m_TeamAISkillLabels.at(team)->SetText(Activity::GetAISkillString(m_TeamAISkillSliders.at(team)->GetValue()));
					}
				}
			}
		}
	}
	return false;
}

std::vector<int> ScenarioActivityConfigGUI::GetHumanPlayers() {
	std::vector<int> humanPlayers;
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
			if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
				if (player != PlayerColumns::PlayerCPU) {
					humanPlayers.push_back(player);
					break;
				}
			}
		}
	}
	return humanPlayers;
}

void ScenarioActivityConfigGUI::Draw() {
	m_GUIControlManager->Draw();

	int rectPosY = 50;
	// Apply a colored overlay on top of team rows that are locked or disabled by the Activity and are not modifiable.
	for (int team = Activity::Teams::TeamOne; team < Activity::Teams::MaxTeamCount; ++team) {
		if (!m_SelectedActivity->TeamActive(team) || m_LockedCPUTeam == team) {
			drawing_mode(DRAW_MODE_TRANS, nullptr, 0, 0);
			int blendAmount = 230;
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			rectfill(g_FrameMan.GetBackBuffer32(), m_PlayersAndTeamsConfigBox->GetXPos() + 2, m_PlayersAndTeamsConfigBox->GetYPos() + rectPosY, m_PlayersAndTeamsConfigBox->GetXPos() + m_PlayersAndTeamsConfigBox->GetWidth() - 3, m_PlayersAndTeamsConfigBox->GetYPos() + rectPosY + 25, c_GUIColorDarkBlue);
			drawing_mode(DRAW_MODE_SOLID, nullptr, 0, 0);
		}
		rectPosY += 25;
	}

	int linePosY = 25;
	for (int i = 0; i < 6; ++i) {
		hline(g_FrameMan.GetBackBuffer32(), m_PlayersAndTeamsConfigBox->GetXPos() + 2, m_PlayersAndTeamsConfigBox->GetYPos() + linePosY, m_PlayersAndTeamsConfigBox->GetXPos() + m_PlayersAndTeamsConfigBox->GetWidth() - 2, c_GUIColorLightBlue);
		linePosY += 25;
	}

	// The colored overlay is semi-transparent and is drawn on top of GUI elements, so we need to redraw the relevant elements again so they aren't affected.
	for (int team = Activity::Teams::MaxTeamCount - 1; team >= Activity::Teams::TeamOne; --team) {
		if (m_TeamTechComboBoxes.at(team)->GetVisible()) {
			m_TeamTechComboBoxes.at(team)->Draw(m_GUIControlManager->GetScreen());
			if (m_TeamTechComboBoxes.at(team)->IsDropped()) {
				m_TeamTechComboBoxes.at(team)->GetListPanel()->Draw(m_GUIControlManager->GetScreen());
			}
		}
		if (m_TeamAISkillSliders.at(team)->GetVisible()) {
			m_TeamAISkillSliders.at(team)->Draw(m_GUIControlManager->GetScreen());
			m_TeamAISkillLabels.at(team)->Draw(m_GUIControlManager->GetScreen());
		}
	}
}
