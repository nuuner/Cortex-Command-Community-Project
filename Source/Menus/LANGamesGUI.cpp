#include "LANGamesGUI.h"
#include <format>

#include "GameActivity.h"
#include "NetLobby.h"
#include "NetLockstep.h"
#include "PresetMan.h"
#include "Scene.h"
#include "WindowMan.h"

#include "GUI.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUICollectionBox.h"
#include "GUILabel.h"
#include "GUIButton.h"
#include "GUIListBox.h"
#include "GUITextBox.h"

using namespace RTE;

LANGamesGUI::LANGamesGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", "MainMenuSubMenuSkin.ini"), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuSubMenuSkin.ini");
	m_GUIControlManager->Load("Base.rte/GUIs/LANGamesGUI.ini");

	int rootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	GUICollectionBox* rootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"));
	rootBox->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());

	m_GamesBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxGames"));
	if (NetLobby::GetServerAddressText().empty()) {
		m_GamesBox->Resize(566, 278);
		auto* status = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGamesStatus"));
		status->SetPositionRel(12, 242);
		status->Resize(542, 32);
	}
	m_GamesBox->CenterInParent(true, false);
	m_GamesBox->SetPositionRel(m_GamesBox->GetRelXPos(), std::min(136, rootBox->GetHeight() - m_GamesBox->GetHeight() - 34));
	auto button = [this](const char* name) { return dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl(name)); };
	m_HostButton = button("ButtonHostGame");
	m_ControlsButton = button("ButtonControls");
	m_AllButton = button("ButtonAll");
	m_OnlineButton = button("ButtonOnline");
	m_LANButton = button("ButtonLAN");
	m_RefreshButton = button("ButtonRefresh");
	m_SceneLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGamesHeader"));
	m_GameInfo = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGameInfo"));
	m_Preview = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxGamePreview"));
	m_Preview->SetVisible(false);

	// The lobby is the scenario menu's Activity configuration screen, so that the player who joins sees the game the way the host does. The rest of that menu stays hidden.
	m_LobbyControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_LobbyControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", "MainMenuSubMenuSkin.ini"), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuSubMenuSkin.ini");
	m_LobbyControlManager->Load("Base.rte/GUIs/ScenarioGUI.ini");
	m_LobbyControlManager->GetControl("root")->SetVisible(false);
	m_LobbyControlManager->GetControl("ConfigRoot")->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());
	m_Lobby = std::make_unique<ScenarioActivityConfigGUI>(m_LobbyControlManager.get());

	m_BackToMainButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonBackToMainMenu"));
	m_BackToMainButton->SetPositionAbs((rootBox->GetWidth() - m_BackToMainButton->GetWidth()) / 2, m_GamesBox->GetYPos() + m_GamesBox->GetHeight() + 10);

	m_GamesListBox = dynamic_cast<GUIListBox*>(m_GUIControlManager->GetControl("ListBoxGames"));
	m_GamesListBox->SetMouseScrolling(true);
	m_GamesListBox->SetScrollBarThickness(15);
	m_GamesListBox->SetScrollBarPadding(2);

	m_JoinGameButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonJoinGame"));
	m_PlayerNameTextBox = dynamic_cast<GUITextBox*>(m_GUIControlManager->GetControl("TextBoxPlayerName"));
	m_GameCodeTextBox = dynamic_cast<GUITextBox*>(m_GUIControlManager->GetControl("TextBoxGameCode"));
	m_JoinByCodeButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonJoinByCode"));
	m_GameCodeTextBox->SetMaxTextLength(8);
	// Codes are for online games, so without a server there is nothing to type one for.
	bool hasServer = !NetLobby::GetServerAddressText().empty();
	m_OnlineButton->SetEnabled(hasServer);
	if (hasServer) {
		auto* notice = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelOnlineNotice"));
		notice->SetText(NetLobby::c_OnlineNotice);
		notice->SetVisible(true);
	}
	m_GUIControlManager->GetControl("LabelGameCode")->SetVisible(hasServer);
	m_GameCodeTextBox->SetVisible(hasServer);
	m_JoinByCodeButton->SetVisible(hasServer);
	m_GamesStatusLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGamesStatus"));
	m_GamesStatusLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontSmall.png"));
	m_SceneLabel->SetHorizontalOverflowScroll(true);
	m_SceneLabel->ActivateDeactivateOverflowScroll(true);
}

namespace {
	/// LAN announcements can reuse an address and port under a different host name.
	std::string GetGameKey(const NetLobby::Game& game) {
		return game.Online ? game.Code : std::format("{}:{}:{}", game.Address, game.Port, game.HostName);
	}
} // namespace

int LANGamesGUI::SelectedGameIndex() const {
	const auto* item = m_GamesListBox->GetSelected();
	return item ? item->m_ExtraIndex : -1;
}

void LANGamesGUI::UpdateGamesList() {
	const auto& games = NetLobby::GetGames();
	const bool connecting = NetLobby::IsJoined();
	m_HostButton->SetEnabled(!connecting);
	m_RefreshButton->SetEnabled(!connecting);
	m_ControlsButton->SetText("Controls: " + NetLobby::GetOwnControlsName());
	m_AllButton->SetText(m_Filter == Filter::All ? "> All Games" : "All Games");
	m_OnlineButton->SetText(m_Filter == Filter::Online ? "> Online" : "Online");
	m_LANButton->SetText(m_Filter == Filter::LAN ? "> LAN" : "LAN");
	std::string listedGames = std::to_string(static_cast<int>(m_Filter));
	for (const auto& game: games) {
		listedGames += std::format("{}\t{}\t{}\t{}\t{}/{} v{} full={}\n", GetGameKey(game), game.HostName, game.Activity, game.Scene, game.Occupied, game.Capacity, game.Version, game.Full);
	}
	if (listedGames != m_ListedGames) {
		m_ListedGames = listedGames;
		m_GamesListBox->ClearList();
		int row = 0;
		// Only auto-select on first discovery. A disappearing host must
		// never redirect an in-progress Join click to another game.
		int selected = m_SelectedGame.empty() ? 0 : -1;
		auto* font = m_GUIControlManager->GetSkin()->GetFont("FontLarge.png");
		for (int i = 0; i < static_cast<int>(games.size()); ++i) {
			const auto& game = games[i];
			if ((m_Filter == Filter::Online && !game.Online) || (m_Filter == Filter::LAN && game.Online)) {
				continue;
			}
			const auto count = std::format("{}/{}{}", game.Occupied, game.Capacity, game.Full ? " Full" : "");
			std::string line = (game.Online ? "Online   " : "LAN      ") + game.HostName + "  -  " + game.Activity;
			if (font->CalculateWidth(line + count) > 308) {
				while (!line.empty() && font->CalculateWidth(line + "..." + count) > 308) {
					line.pop_back();
				}
				line += "...";
			}
			m_GamesListBox->AddItem(line, count, nullptr, nullptr, i);
			if (GetGameKey(game) == m_SelectedGame) {
				selected = row;
			}
			++row;
		}
		m_GamesListBox->SetSelectedIndex(row ? selected : -1);
	}

	const int index = SelectedGameIndex();
	const auto* game = index >= 0 && index < static_cast<int>(games.size()) ? &games[index] : nullptr;
	const bool compatible = game && game->Version == NetLobby::c_SimVersion;
	m_JoinGameButton->SetEnabled(!connecting && compatible && !game->Full);
	m_JoinByCodeButton->SetEnabled(!connecting);
	const std::string scene = game ? game->Scene : "";
	if (scene != m_PreviewScene) {
		m_PreviewScene = scene;
		const auto* preset = scene.empty() ? nullptr : dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", scene));
		ScenarioActivityConfigGUI::ShowScenePreview(m_Preview, preset);
	}
	m_SceneLabel->SetText(game ? scene : "Select a game");
	if (game) {
		const int openSlots = game->Capacity - game->Occupied;
		std::string availability = std::format("{} open slot{}", openSlots, openSlots == 1 ? "" : "s");
		if (!compatible) {
			availability = "Different version";
		} else if (game->Full) {
			availability = "Game full";
		}
		m_GameInfo->SetText(game->Activity + "\n" + availability);
	} else {
		m_GameInfo->SetText("");
	}
	const bool noLANGames = m_Filter == Filter::Online || games.empty() || games.front().Online;
	if (NetLobby::IsJoined()) {
		m_GamesStatusLabel->SetText("Connecting to " + NetLobby::GetHostName() + "...");
	} else if (m_AskingForName && !NetLobby::HasPlayerName()) {
		m_GamesStatusLabel->SetText("Set your name first.");
	} else if (!NetLobby::GetError().empty()) {
		m_GamesStatusLabel->SetText(NetLobby::GetError());
	} else if (!NetLockstep::GetLastGameEnding().empty()) {
		m_GamesStatusLabel->SetText(NetLockstep::GetLastGameEnding());
	} else if (m_Filter != Filter::LAN && !NetLobby::GetServerStatus().empty() && noLANGames) {
		m_GamesStatusLabel->SetText(NetLobby::GetServerStatus());
	} else if (!game && !m_GamesListBox->GetItemList()->empty()) {
		m_GamesStatusLabel->SetText("Select a game to join.");
	} else if (!game && m_Filter != Filter::LAN && !NetLobby::GetServerAddressText().empty()) {
		m_GamesStatusLabel->SetText(NetLobby::HasOnlineListing() ? "No online games found. Host a game or join by code." : "Looking for online games...");
	} else if (!game) {
		m_GamesStatusLabel->SetText("Looking for games...");
	} else {
		m_GamesStatusLabel->SetText("Host: " + game->HostName);
	}
}

LANGamesGUI::UpdateResult LANGamesGUI::Update() {
	NetLobby::Update();
	// Leaving a lobby or getting dropped from one leads back to looking for games.
	NetLobby::StartBrowsing();

	// The lobby shows once the host has said how the game is set up, and only if this machine has what it takes to play it.
	const NetLobby::Setup& setup = NetLobby::GetSetup();
	bool inLobby = NetLobby::IsJoined() && NetLobby::HasPeer();
	if (inLobby && !NetLobby::HasContentFor(setup)) {
		NetLobby::LeaveBecause("You don't have the Activity or Scene of " + NetLobby::GetHostName() + "'s game.");
		inLobby = false;
	}
	if (inLobby) {
		std::string lobbyToShow = setup.ActivityClass + "\n" + setup.ActivityPreset + "\n" + setup.ScenePreset;
		if (!m_Lobby->IsEnabled() || lobbyToShow != m_LobbyShown) {
			m_LobbyShown = lobbyToShow;
			m_Lobby->SetEnabled(true, dynamic_cast<const Activity*>(g_PresetMan.GetEntityPreset(setup.ActivityClass, setup.ActivityPreset)), dynamic_cast<const Scene*>(g_PresetMan.GetEntityPreset("Scene", setup.ScenePreset)));
		}
		int mousePosX;
		int mousePosY;
		m_LobbyControlManager->GetManager()->GetInputController()->GetMousePosition(&mousePosX, &mousePosY);
		m_LobbyControlManager->Update();
		m_Lobby->Update(mousePosX, mousePosY);
		if (NetLobby::GameIsToStart()) {
			if (NetLobby::LaunchGame()) {
				m_Lobby->SetEnabled(false);
				g_GUISound.ExitMenuSound()->Play();
				return UpdateResult::GameStarted;
			}
			NetLobby::CancelStart("Could not start this setup.");
		}
		return UpdateResult::NoEvent;
	}
	// Leaving a lobby or getting dropped from one leads back to looking for games.
	if (m_Lobby->IsEnabled()) {
		m_Lobby->SetEnabled(false);
		m_ListedGames = "\n";
	}
	UpdateGamesList();

	m_GUIControlManager->Update();

	// The name is saved once the player is done with the box, and then shows as it was saved, cleaned of what a name can't have.
	bool nameHasFocus = m_PlayerNameTextBox->HasFocus();
	if (m_NameHadFocus && !nameHasFocus) {
		NetLobby::SetPlayerName(m_PlayerNameTextBox->GetText());
	}
	m_NameHadFocus = nameHasFocus;
	if (std::string name = NetLobby::HasPlayerName() ? NetLobby::GetPlayerName() : ""; !nameHasFocus && m_PlayerNameTextBox->GetText() != name) {
		m_PlayerNameTextBox->SetText(name);
	}

	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_BackToMainButton) {
				NetLobby::Leave();
				return UpdateResult::BackToMain;
			} else if (guiEvent.GetControl() == m_HostButton) {
				NetLobby::Leave();
				return UpdateResult::HostGame;
			} else if (guiEvent.GetControl() == m_ControlsButton) {
				NetLobby::CycleOwnControls();
			} else if (guiEvent.GetControl() == m_RefreshButton && !NetLobby::IsJoined()) {
				NetLobby::Leave();
				NetLobby::StartBrowsing();
				break;
			} else if (guiEvent.GetControl() == m_AllButton || guiEvent.GetControl() == m_OnlineButton || guiEvent.GetControl() == m_LANButton) {
				m_Filter = guiEvent.GetControl() == m_AllButton ? Filter::All : guiEvent.GetControl() == m_LANButton ? Filter::LAN : Filter::Online;
			} else if (guiEvent.GetControl() == m_JoinGameButton || guiEvent.GetControl() == m_JoinByCodeButton) {
				int selectedIndex = SelectedGameIndex();
				bool byCode = guiEvent.GetControl() == m_JoinByCodeButton;
				if (byCode || (m_JoinGameButton->GetEnabled() && selectedIndex >= 0 && selectedIndex < static_cast<int>(NetLobby::GetGames().size()))) {
					g_GUISound.ButtonPressSound()->Play();
					// The game is copied, since joining it stops the browsing that the list of games belongs to.
					NetLobby::Game game = byCode ? NetLobby::Game{} : NetLobby::GetGames()[selectedIndex];
					// Online games go by the player's name.
					m_AskingForName = (byCode || game.Online) && !NetLobby::HasPlayerName();
					if (m_AskingForName) {
						m_GUIControlManager->GetManager()->SetFocus(m_PlayerNameTextBox);
						continue;
					}
					NetLockstep::ClearLastGameEnding();
					if (byCode) {
						NetLobby::JoinByCode(m_GameCodeTextBox->GetText());
					} else {
						NetLobby::Join(game);
					}
				}
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification) {
			if (guiEvent.GetMsg() == GUIButton::Focused && dynamic_cast<GUIButton*>(guiEvent.GetControl())) {
				g_GUISound.SelectionChangeSound()->Play();
			} else if (guiEvent.GetControl() == m_GamesListBox && guiEvent.GetMsg() == GUIListBox::Select) {
				g_GUISound.SelectionChangeSound()->Play();
			} else if (guiEvent.GetControl() == m_PlayerNameTextBox && guiEvent.GetMsg() == GUITextBox::Enter) {
				// Letting go of the box saves the name, see above.
				m_GUIControlManager->GetManager()->SetFocus(nullptr);
			}
		}
	}
	// The list is as the games are now, so this is when the selected one is known by its address or code.
	if (int selectedIndex = SelectedGameIndex(); selectedIndex >= 0 && selectedIndex < static_cast<int>(NetLobby::GetGames().size())) {
		m_SelectedGame = GetGameKey(NetLobby::GetGames()[selectedIndex]);
	}
	return UpdateResult::NoEvent;
}

void LANGamesGUI::Draw() const {
	if (m_Lobby->IsEnabled()) {
		m_Lobby->Draw();
		return;
	}
	m_GUIControlManager->Draw();
}
