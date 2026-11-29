#include "LANGamesGUI.h"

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

using namespace RTE;

LANGamesGUI::LANGamesGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", "MainMenuSubMenuSkin.ini"), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuSubMenuSkin.ini");
	m_GUIControlManager->Load("Base.rte/GUIs/LANGamesGUI.ini");

	int rootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	GUICollectionBox* rootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"));
	rootBox->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());

	m_GamesBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxGames"));
	m_GamesBox->CenterInParent(true, true);
	m_GamesBox->SetPositionAbs(m_GamesBox->GetXPos(), (rootBox->GetHeight() < 540) ? m_GamesBox->GetYPos() - 15 : 140);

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
	m_GamesStatusLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGamesStatus"));
}

void LANGamesGUI::UpdateGamesList() {
	const std::vector<NetLobby::Game>& games = NetLobby::GetGames();
	std::string listedGames;
	for (const NetLobby::Game& game: games) {
		listedGames += game.Address + ":" + std::to_string(game.Port) + game.HostName + game.Activity + game.Scene + (game.Full ? "1" : "0") + "\n";
	}
	if (listedGames != m_ListedGames) {
		m_ListedGames = listedGames;
		int selectedIndex = m_GamesListBox->GetSelectedIndex();
		m_GamesListBox->ClearList();
		for (size_t i = 0; i < games.size(); ++i) {
			m_GamesListBox->AddItem(games[i].HostName + "  -  " + games[i].Activity + " on " + games[i].Scene, games[i].Full ? "Full" : "Open", nullptr, nullptr, static_cast<int>(i));
		}
		m_GamesListBox->SetSelectedIndex(games.empty() ? -1 : std::clamp(selectedIndex, 0, static_cast<int>(games.size()) - 1));
	}

	// After a game, the host's lobby is joined again as soon as it shows up.
	for (const NetLobby::Game& game: games) {
		if (NetLobby::IsLobbyToRejoin(game)) {
			NetLobby::Game lobbyToRejoin = game;
			NetLobby::Join(lobbyToRejoin);
			return;
		}
	}

	int selectedIndex = m_GamesListBox->GetSelectedIndex();
	m_JoinGameButton->SetEnabled(!NetLobby::IsJoined() && selectedIndex >= 0 && selectedIndex < static_cast<int>(games.size()) && !games[selectedIndex].Full);

	if (NetLobby::IsJoined()) {
		m_GamesStatusLabel->SetText("Connecting to " + NetLobby::GetPeerName() + "...");
	} else if (!NetLobby::GetError().empty()) {
		m_GamesStatusLabel->SetText(NetLobby::GetError());
	} else if (!NetLockstep::GetLastGameEnding().empty()) {
		std::string hostToRejoin = NetLobby::GetHostToRejoin();
		m_GamesStatusLabel->SetText(NetLockstep::GetLastGameEnding() + (hostToRejoin.empty() ? "" : "\nLooking for " + hostToRejoin + "'s lobby..."));
	} else if (games.empty()) {
		m_GamesStatusLabel->SetText("Looking for games...\nTo host one, set up a Scenario Battle and tick Host LAN Game.");
	} else {
		m_GamesStatusLabel->SetText("");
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
		NetLobby::LeaveBecause("You don't have the Activity or Scene of " + NetLobby::GetPeerName() + "'s game.");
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
			NetLobby::Leave();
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

	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_BackToMainButton) {
				NetLobby::Leave();
				return UpdateResult::BackToMain;
			} else if (guiEvent.GetControl() == m_JoinGameButton) {
				int selectedIndex = m_GamesListBox->GetSelectedIndex();
				if (selectedIndex >= 0 && selectedIndex < static_cast<int>(NetLobby::GetGames().size())) {
					g_GUISound.ButtonPressSound()->Play();
					NetLockstep::ClearLastGameEnding();
					// The game is copied, since joining it stops the browsing that the list of games belongs to.
					NetLobby::Game game = NetLobby::GetGames()[selectedIndex];
					NetLobby::Join(game);
				}
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification) {
			if (guiEvent.GetMsg() == GUIButton::Focused && dynamic_cast<GUIButton*>(guiEvent.GetControl())) {
				g_GUISound.SelectionChangeSound()->Play();
			} else if (guiEvent.GetControl() == m_GamesListBox && guiEvent.GetMsg() == GUIListBox::Select) {
				g_GUISound.SelectionChangeSound()->Play();
			}
		}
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
