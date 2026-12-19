#include "ScenarioActivityConfigGUI.h"

#include "NetLockstep.h"
#include "NetRules.h"
#include "NetRoster.h"
#include <bit>
#include <cstdlib>
#include <SDL3/SDL_clipboard.h>
#include <format>
#include <iostream>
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
	m_CopyButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonCopyCode"));
	m_SendButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonSendChat"));
	m_ChatInput = dynamic_cast<GUITextBox*>(m_GUIControlManager->GetControl("TextBoxChat"));
	m_ChatInput->EnableChatInput(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
	m_ChatLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelLobbyChat"));
	m_ChatLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
	m_ChatLabel->SetHAlignment(GUIFont::Left);
	m_ChatLabel->SetVAlignment(GUIFont::Top);
	m_SessionLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelLobbySession"));
	m_SessionLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
	m_LobbyPreview = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxLobbyPreview"));
	m_CPULockLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelCPUTeamLock"));
	for (int slot = 0; slot < 4; ++slot) {
		if (slot) {
			m_KickButtons[slot] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonKick" + std::to_string(slot + 1)));
		}
		m_RosterLabels[slot] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelRoster" + std::to_string(slot + 1)));
		m_RosterLabels[slot]->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
		m_RosterLabels[slot]->SetHAlignment(GUIFont::Centre);
		m_RosterLabels[slot]->SetHorizontalOverflowScroll(true);
		m_RosterLabels[slot]->ActivateDeactivateOverflowScroll(true);
		m_StatusLabels[slot] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStatus" + std::to_string(slot + 1)));
		m_StatusLabels[slot]->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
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
	m_ConfirmKick = 0;
	m_Copied = false;
	m_HostError.clear();
	// A site change refreshes the guest's existing lobby in place.
	if (!enable || !IsEnabled()) {
		m_ChatInput->SetText("");
		m_ChatBottom = 0;
		m_ChatWheelRemainder = 0;
	}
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
	if ((NetLobby::IsHosting() || NetLobby::IsJoined()) && player != PlayerCPU && row != DisabledTeam && NetLobby::GetRoster().TeamFull(row, *m_SelectedActivity)) {
		return false;
	}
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
	for (int slot = 0; slot < 4; ++slot) {
		auto* label = m_RosterLabels[slot];
		const auto& player = roster.GetPlayer(slot);
		if (!(roster.occupied & (1 << slot))) {
			label->SetText(open-- > 0 ? "Open" : "Closed");
			m_StatusLabels[slot]->SetText("");
			continue;
		}
		const auto team = roster.GetSetup().PlayerTeams[slot];
		// Compatibility is also false during initial checks. The message below explains any actual mismatch.
		m_StatusLabels[slot]->SetText(!player.compatible ? "Not ready" : team < 0 ? "Choosing" : !slot ? "Host" : roster.ready & (1 << slot) ? "Ready" : "Waiting");
		label->SetText(player.name);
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

bool ScenarioActivityConfigGUI::StartHostingGame(NetLobby::Reach reach, bool nameConfirmed) {
	if (!m_CanHost) {
		return false;
	}
	m_HostError.clear();
	m_MultiplayerComboBox->SetSelectedIndex(static_cast<int>(reach) + 1);
	if (reach != NetLobby::Reach::LAN && !nameConfirmed && !NetLobby::HasPlayerName()) {
		m_PlayerNameTextBox->SetText(NetLobby::GetPlayerName());
		m_GUIControlManager->GetManager()->SetFocus(m_PlayerNameTextBox);
		m_PlayerNameTextBox->SetSelection(0, static_cast<int>(m_PlayerNameTextBox->GetText().size()));
		return false;
	}
	if (!NetLobby::StartHosting(reach)) {
		m_HostError = NetLobby::GetError() + " Select a mode to retry.";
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

void ScenarioActivityConfigGUI::LayoutLobby(bool lobby, bool askingForName) {
	const bool joined = NetLobby::IsJoined();
	const int width = lobby ? 616 : 530;
	auto* root = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("ConfigRoot"));
	auto* notice = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelOnlineNotice"));
	notice->SetText(NetLobby::c_OnlineNotice);
	notice->SetVisible(!joined && m_CanHost && !NetLobby::GetServerAddressText().empty());
	notice->SetFont(m_GUIControlManager->GetSkin()->GetFont(lobby ? "FontSmall.png" : "FontLarge.png"));
	const int content = askingForName ? 320 : 298;
	const int height = lobby ? 470 : content + (notice->GetVisible() ? 32 : 0);
	m_ActivityConfigBox->Resize(width, height);
	m_ActivityConfigBox->SetPositionRel((root->GetWidth() - width) / 2, lobby ? (root->GetHeight() - height) / 2 : std::min((root->GetHeight() - 298) / 2, root->GetHeight() - height));
	notice->SetPositionRel(lobby ? 53 : 10, lobby ? 445 : content);
	notice->Resize(510, lobby ? 23 : 32);
	m_StartErrorLabel->SetPositionRel(lobby ? 10 : 15, lobby ? 420 : askingForName ? 266 : 270);
	m_StartErrorLabel->Resize(lobby ? 412 : 497, lobby || askingForName ? 25 : 20);
	m_StartErrorLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont(lobby ? "FontSmall.png" : "FontLarge.png"));
	m_StartGameButton->Resize(lobby ? 170 : 105, lobby ? 24 : 20);
	m_StartGameButton->SetPositionRel(lobby ? 431 : 214, lobby ? 421 : askingForName ? 293 : 270);
	m_StartGameButton->SetText("Start Game");
	m_CancelConfigButton->SetText(joined ? "Leave" : lobby ? "Back" : "Cancel");
	m_TitleLabel->SetText(m_DefaultTitle);
	const bool modes = !joined && m_CanHost;
	m_TitleLabel->SetPositionRel(modes ? 250 : 0, 0);
	m_TitleLabel->Resize(modes ? width - 318 : width - 70, 30);
	m_MultiplayerComboBox->Move(m_ActivityConfigBox->GetXPos() + 75, m_ActivityConfigBox->GetYPos() + 10);
	m_GUIControlManager->GetControl("CollectionBoxActivityAttribConfig")->GetPanel()->SetPositionRel(lobby ? 50 : 7, lobby ? 55 : 33);

	// Keep the scenario controls and their bindings. The multiplayer grid adds
	// room for names above each device and readiness below it.
	auto* grid = m_PlayersAndTeamsConfigBox;
	grid->Resize(lobby ? 596 : 515, lobby ? 207 : 161);
	grid->SetPositionRel(lobby ? 10 : 7, lobby ? 125 : 103);
	const int offset = lobby ? 15 : 0;
	const int techX = lobby ? 366 : 285;
	const int skillX = lobby ? 501 : 420;
	m_GUIControlManager->GetControl("LabelTeamTech")->GetPanel()->SetPositionRel(techX, 5);
	m_GUIControlManager->GetControl("TeamAISkill")->GetPanel()->SetPositionRel(skillX, 5);
	for (int row = 0; row < TeamRows::TeamRowCount; ++row) {
		const int y = offset + (row == TeamRows::DisabledTeam ? 25 : 50 + 25 * row);
		m_TeamIconBoxes[row]->SetPositionRel(10, y + 7);
		m_TeamNameLabels[row]->SetPositionRel(30, y + 1);
		if (row != TeamRows::DisabledTeam) {
			// Tech lists live on ConfigRoot so the dropdown can extend past the grid.
			m_TeamTechComboBoxes[row]->Move(grid->GetXPos() + techX, grid->GetYPos() + y + 5);
			m_TeamAISkillLabels[row]->SetPositionRel(skillX, y);
			m_TeamAISkillSliders[row]->SetPositionRel(skillX, y + 9);
		}
		for (int slot = 0; slot < PlayerColumns::PlayerColumnCount; ++slot) {
			const int x = lobby ? 113 + 55 * slot : 105 + 35 * slot;
			m_PlayerBoxes[slot][row]->SetPositionRel(x, y);
		}
	}
	m_CPULockLabel->Resize(lobby ? 210 : 135, 25);
	if (m_LockedCPUTeam >= 0) {
		m_CPULockLabel->SetPositionRel(105, 51 + offset + m_LockedCPUTeam * 25);
	}
	m_GUIControlManager->GetControl("CPULabel")->GetPanel()->SetPositionRel(lobby ? 333 : 245, 5);
	for (int slot = 0; slot < 4; ++slot) {
		auto* label = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelPlayer" + std::to_string(slot + 1)));
		label->Resize(lobby ? 54 : 30, 20);
		label->SetPositionRel(lobby ? 101 + slot * 55 : 105 + slot * 35, 3);
		label->SetText(std::format("P{}{}", slot + 1, lobby && slot == NetLobby::GetLocalPlayer() ? " You" : ""));
		m_RosterLabels[slot]->SetVisible(lobby);
		m_StatusLabels[slot]->SetVisible(lobby);
	}
	m_LANControlsButton->SetPositionRel(239, 31);
	m_LANSceneButton->SetPositionRel(413, 31);
	m_SessionLabel->SetVisible(lobby);
	m_ChatLabel->SetVisible(lobby);
	m_ChatInput->SetVisible(lobby);
	m_SendButton->SetVisible(lobby);
	m_CopyButton->SetVisible(false);
	m_LobbyPreview->SetVisible(false);
	m_PreviewScene = nullptr;
	if (!lobby) {
		m_ChatInput->SetText("");
		m_ChatBottom = 0;
		m_ChatWheelRemainder = 0;
	}
}

void ScenarioActivityConfigGUI::UpdateLobbyDetails() {
	const auto& code = NetLobby::GetHostedCode();
	m_CopyButton->SetVisible(!code.empty());
	m_CopyButton->SetText(m_Copied && !m_CopyTimer.IsPastRealMS(1500) ? "Copied" : "Copy");
	m_SessionLabel->SetText(std::format("{}   {}/{}{}", m_SelectedActivity->GetPresetName().substr(0, 24), std::popcount(NetLobby::GetRoster().occupied), NetLobby::GetCapacity(), code.empty() ? "" : "\nCode: " + code));
	if (m_PreviewScene != m_SelectedScene) {
		m_PreviewScene = m_SelectedScene;
		ShowScenePreview(m_LobbyPreview, m_SelectedScene);
	}
	m_SendButton->SetEnabled(NetLobby::CanSendChat(m_ChatInput->GetText()));
	m_ChatInput->SetEnabled(!NetLobby::IsStarting());
	const auto& lines = NetLobby::ChatLines();
	auto* font = m_GUIControlManager->GetSkin()->GetFont("FontSmall.png");
	auto* input = m_GUIControlManager->GetInput();
	const size_t dropped = NetLobby::ChatCount() - lines.size();
	const int count = static_cast<int>(lines.size());
	int end = m_ChatBottom ? static_cast<int>(std::max(m_ChatBottom, dropped) - dropped) : count;
	int mouseX, mouseY;
	input->GetMousePosition(&mouseX, &mouseY);
	const auto* hovered = m_ActivityConfigBox->GetParentPanel()->TopPanelUnderPoint(mouseX, mouseY);
	const bool overChat = hovered == m_ChatLabel || hovered == m_ChatInput;
	const bool reading = overChat || m_ChatInput->HasFocus() || m_ChatLabel->HasFocus();
	const int page = reading ? g_UInputMan.KeyPressed(SDL_SCANCODE_PAGEUP) - g_UInputMan.KeyPressed(SDL_SCANCODE_PAGEDOWN) : 0;
	if (overChat && !page) {
		end -= NetLockstep::ChatWheelSteps(g_UInputMan.GetMouseWheelDelta(), m_ChatWheelRemainder);
	} else {
		m_ChatWheelRemainder = 0;
		end -= page;
	}
	end = std::clamp(end, 0, count);
	const int height = m_ChatLabel->GetHeight() - font->GetFontHeight();
	int first = end;
	std::string chat;
	while (first > 0) {
		std::string next = NetLockstep::ChatToFontSlots(lines[first - 1]) + (chat.empty() ? "" : "\n" + chat);
		if (font->CalculateHeight(next, m_ChatLabel->GetWidth()) > height) {
			break;
		}
		chat = std::move(next);
		--first;
	}
	// At the top, fill any spare rows with newer messages. Wrapped messages use more than one row.
	while (first == 0 && end < count) {
		std::string next = (chat.empty() ? "" : chat + "\n") + NetLockstep::ChatToFontSlots(lines[end]);
		if (font->CalculateHeight(next, m_ChatLabel->GetWidth()) > height) {
			break;
		}
		chat = std::move(next);
		++end;
	}
	const size_t bottom = end < count ? dropped + end : 0;
	if (bottom != m_ChatBottom && std::getenv("CCCP_UI_SCRIPT")) {
		std::cerr << "Lobby chat showing " << dropped + first + 1 << "-" << dropped + end << std::endl;
	}
	m_ChatBottom = bottom;
	std::string title = "L O B B Y   C H A T";
	if (first || m_ChatBottom) {
		title += "    Wheel or PgUp/PgDn";
	}
	if (m_ChatBottom) {
		title += std::format("    {} newer", count - end);
	}
	m_ChatLabel->SetText(title + "\n" + chat);
}

void ScenarioActivityConfigGUI::ShowScenePreview(GUICollectionBox* box, const Scene* scene) {
	auto* preview = scene ? scene->GetPreviewBitmap() : nullptr;
	box->SetVisible(preview != nullptr);
	if (preview) {
		// Scene previews are palette images. Copy into the same depth as the UI
		// rather than retaining a pointer to a reloadable scene preset.
		auto* image = new AllegroBitmap();
		image->Create(box->GetWidth(), box->GetHeight(), 32);
		clear_to_color(image->GetBitmap(), ColorKeys::g_MaskColor);
		draw_sprite(image->GetBitmap(), preview, 0, 0);
		box->SetDrawImage(image);
	}
}

void ScenarioActivityConfigGUI::UpdateLANLook() {
	bool joined = NetLobby::IsJoined();
	bool inLANGame = joined || NetLobby::IsHosting();
	bool askingForName = IsAskingForName();
	if (int look = joined ? 2 : (inLANGame ? 1 : (askingForName ? 3 : 0)); look != m_LANLook) {
		m_LANLook = look;
		LayoutLobby(inLANGame, askingForName);
	}
	if (inLANGame) {
		UpdateLobbyDetails();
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
	for (int slot = 1; slot < 4; ++slot) {
		auto* button = m_KickButtons[slot];
		const auto& player = roster.GetPlayer(slot);
		const bool show = NetLobby::IsHosting() && m_ConfirmKick && player.session == m_ConfirmKick && roster.Allows(0, MatchAction::Kick, -1, slot);
		button->SetVisible(show);
		button->SetEnabled(show && !NetLobby::IsStarting());
		button->SetText("Confirm");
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
	if (!lastGameEnding.empty() || !NetLobby::GetServerStatus().empty()) {
		const auto& message = lastGameEnding.empty() ? NetLobby::GetServerStatus() : lastGameEnding;
		m_TitleLabel->SetText(message.substr(0, 60));
	} else if (NetLobby::IsOnline()) {
		m_TitleLabel->SetText(std::string("ONLINE GAME") + (NetLobby::IsRelayed() ? " (relayed)" : ""));
	} else {
		m_TitleLabel->SetText("A C T I V I T Y   C O N F I G U R A T I O N");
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
		status = disagreement;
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
	const auto title = !lastGameEnding.empty() ? lastGameEnding : m_SelectedActivity->GetPresetName() + " on " + m_SelectedScene->GetPresetName();
	m_TitleLabel->SetText(title.substr(0, 60));
	m_StartErrorLabel->SetText(status);
	m_StartErrorLabel->SetVisible(true);
	m_StartGameButton->SetVisible(true);
	m_StartGameButton->SetEnabled(canBeReady);
	m_StartGameButton->SetText(NetLobby::IsReady() ? "Cancel Ready" : "Ready");
	if (canBeReady && !NetLobby::IsReady() && !m_ChatInput->HasFocus()) {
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
	if (!m_HostError.empty()) {
		errorMessage = m_HostError;
		canStart = false;
	} else if (IsAskingForName()) {
		errorMessage = "Press Enter to use this name or type your own.";
		canStart = false;
	}
	// A LAN game is kept going whatever is wrong with the teams, since the player who joins is who puts that right.
	if (NetLobby::IsHosting() && UpdateAsHost(errorMessage, canStart)) {
		return true;
	}
	m_StartErrorLabel->SetText(errorMessage);
	m_StartErrorLabel->SetVisible(!errorMessage.empty());
	m_StartGameButton->SetVisible(NetLobby::IsHosting() || canStart);
	m_StartGameButton->SetEnabled(canStart);
	m_StartGameButton->SetText(NetLobby::IsHosting() && !canStart ? "Waiting..." : "Start Game");

	if (canStart && !m_ChatInput->HasFocus()) {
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
		if (guiEvent.GetControl() == m_SendButton || guiEvent.GetControl() == m_ChatInput) {
			if ((guiEvent.GetType() == GUIEvent::Command && guiEvent.GetControl() == m_SendButton) ||
			    (guiEvent.GetType() == GUIEvent::Notification && guiEvent.GetControl() == m_ChatInput && guiEvent.GetMsg() == GUITextBox::Enter)) {
				if (NetLobby::SendChat(m_ChatInput->GetText())) {
					m_ChatInput->SetText("");
					m_ChatBottom = 0;
					m_ChatWheelRemainder = 0;
				}
				m_GUIControlManager->GetManager()->SetFocus(m_ChatInput);
			}
			continue;
		}
		if (guiEvent.GetControl() == m_CopyButton && guiEvent.GetType() == GUIEvent::Command) {
			m_Copied = SDL_SetClipboardText(NetLobby::GetHostedCode().c_str());
			m_CopyTimer.Reset();
			continue;
		}
		if (guiEvent.GetType() == GUIEvent::Command) {
			m_ConfirmReach = -2;
			for (int slot = 1; slot < 4; ++slot) {
				if (guiEvent.GetControl() == m_KickButtons[slot] && NetLobby::IsHosting() && !NetLobby::IsStarting() &&
				    m_ConfirmKick && NetLobby::GetRoster().GetPlayer(slot).session == m_ConfirmKick && !m_KickTimer.IsPastRealMS(4000)) {
					NetLobby::Kick(slot);
					PlaceInColumn(slot, -1);
					m_ConfirmKick = 0;
				}
			}
			if (guiEvent.GetControl() == m_LANControlsButton) {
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
			// Only Clicked carries the button mask. With a gamepad connected, a right click also sets the left bit.
			if (guiEvent.GetControl() == m_LANSceneButton && guiEvent.GetMsg() == GUIButton::Clicked &&
			    (guiEvent.GetData() & (GUIPanel::MOUSE_LEFT | GUIPanel::MOUSE_RIGHT)) &&
			    NetLobby::IsHosting() && !NetLobby::IsStarting() && m_CompatibleScenes.size() > 1) {
				m_ConfirmReach = -2;
				const auto& scenes = m_CompatibleScenes;
				const size_t current = std::ranges::find(scenes, m_SelectedScene) - scenes.begin();
				const size_t step = (guiEvent.GetData() & GUIPanel::MOUSE_RIGHT) ? 1 : scenes.size() - 1;
				m_SelectedScene = current == scenes.size() ? scenes.front() : scenes[(current + step) % scenes.size()];
				NetLobby::SetHostedSetup(GetLANGameSetup(false));
				g_GUISound.ItemChangeSound()->Play();
				continue;
			}
			if (NetLobby::IsHosting() && !NetLobby::IsStarting() && guiEvent.GetMsg() == GUILabel::Clicked) {
				const auto& roster = NetLobby::GetRoster();
				for (int slot = 1; slot < 4; ++slot) {
					if (guiEvent.GetControl() == m_RosterLabels[slot] && roster.Allows(0, MatchAction::Kick, -1, slot)) {
						m_ConfirmKick = roster.GetPlayer(slot).session;
						m_KickTimer.Reset();
					}
				}
			}
			if (guiEvent.GetControl() == m_MultiplayerComboBox && guiEvent.GetMsg() == GUIComboBox::Closed) {
				// Picking what is already hosted changes nothing.
				m_HostError.clear();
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
				if (IsAskingForName()) {
					StartHostingGame(static_cast<NetLobby::Reach>(GetPickedReach()), true);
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

void ScenarioActivityConfigGUI::DrawLobbyGrid() {
	// Preserve the native 30x25 device artwork and hit targets. Give each
	// occupied slot its team colour, including the host's CPU assignments.
	auto* buffer = g_FrameMan.GetBackBuffer32();
	const std::array teamColors{makecol(139, 51, 61), makecol(80, 107, 30), makecol(40, 84, 132), makecol(130, 102, 29)};
	for (int slot = 0; slot < PlayerColumns::PlayerColumnCount; ++slot) {
		for (int team = 0; team < TeamRows::TeamRowCount; ++team) {
			auto* cell = m_PlayerBoxes[slot][team];
			if (team == DisabledTeam || !m_SelectedActivity->TeamActive(team) || (team == m_LockedCPUTeam && slot != PlayerCPU)) {
				continue;
			}
			// Leave empty cells and hover feedback to the single-player grid.
			if (cell->GetDrawType() == GUICollectionBox::Image) {
				const int x = cell->GetXPos();
				const int y = cell->GetYPos();
				rectfill(buffer, x - 1, y + 1, x + 30, y + 24, teamColors[team]);
				cell->Draw(m_GUIControlManager->GetScreen());
			}
		}
		if (slot == PlayerCPU || m_StatusLabels[slot]->GetText().empty()) {
			continue;
		}
		auto* status = m_StatusLabels[slot];
		const int color = !slot ? makecol(55, 74, 113) : NetLobby::GetRoster().ready & (1 << slot) ? makecol(42, 91, 56) : makecol(105, 69, 45);
		rectfill(buffer, status->GetXPos() + 3, status->GetYPos(), status->GetXPos() + 50, status->GetYPos() + 14, color);
		status->Draw(m_GUIControlManager->GetScreen());
	}
	auto* screen = m_GUIControlManager->GetScreen()->GetBitmap();
	auto* small = m_GUIControlManager->GetSkin()->GetFont("FontSmall.png");
	const int local = NetLobby::GetLocalPlayer();
	const auto* column = m_PlayerBoxes[local][DisabledTeam];
	const int top = m_PlayersAndTeamsConfigBox->GetYPos();
	const int left = m_PlayersAndTeamsConfigBox->GetXPos();
	rect(g_FrameMan.GetBackBuffer32(), column->GetXPos() - 11, top + 2, column->GetXPos() + 40, top + 190, c_GUIColorYellow);
	small->Draw(screen, left + 10, top + 177, "Status");
	small->Draw(screen, left + 353, top + 176, "The first player on a team picks its tech.");
	small->Draw(screen, left + 353, top + 190, NetLobby::IsHosting() ? "Click a guest name to remove them." : "Choose a team in your column.");
	for (int team = 0; team < TeamRows::TeamRowCount; ++team) {
		auto* cell = m_PlayerBoxes[local][team];
		if (CanPlace(local, team) && cell->GetDrawType() == GUICollectionBox::Color &&
		    (team == DisabledTeam || m_PlayerBoxes[PlayerCPU][team]->GetDrawType() != GUICollectionBox::Image)) {
			small->DrawAligned(screen, cell->GetXPos() + 15, cell->GetYPos() + 12, team == DisabledTeam ? "Clear" : "Join", GUIFont::Centre, GUIFont::Middle);
		}
	}
}

void ScenarioActivityConfigGUI::Draw() {
	m_GUIControlManager->Draw();

	int rectPosY = m_PlayerBoxes[0][0]->GetRelYPos();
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

	int linePosY = m_PlayerBoxes[0][DisabledTeam]->GetRelYPos();
	for (int i = 0; i < 6; ++i) {
		hline(g_FrameMan.GetBackBuffer32(), m_PlayersAndTeamsConfigBox->GetXPos() + 2, m_PlayersAndTeamsConfigBox->GetYPos() + linePosY, m_PlayersAndTeamsConfigBox->GetXPos() + m_PlayersAndTeamsConfigBox->GetWidth() - 2, c_GUIColorLightBlue);
		linePosY += 25;
	}

	if (m_LANLook == 1 || m_LANLook == 2) {
		DrawLobbyGrid();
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
