#pragma once

#include <memory>
#include <string>

#include "ScenarioActivityConfigGUI.h"

namespace RTE {

	class AllegroScreen;
	class GUIInputWrapper;
	class GUIControlManager;
	class GUICollectionBox;
	class GUILabel;
	class GUIButton;
	class GUIListBox;
	class GUITextBox;

	/// The menu screen that lists the games being hosted on the local network and online, joins one by its code, and shows the lobby of the one that was joined. Hosting is done from the scenario menu, see ScenarioActivityConfigGUI.
	class LANGamesGUI {

	public:
		/// What came of updating the screen.
		enum class UpdateResult {
			NoEvent,
			BackToMain,
			HostGame,
			GameStarted
		};

#pragma region Creation
		/// Constructor method used to instantiate a LANGamesGUI object in system memory and make it ready for use.
		/// @param guiScreen Pointer to a GUIScreen interface that will be used by this LANGamesGUI's GUIControlManager. Ownership is NOT transferred!
		/// @param guiInput Pointer to a GUIInput interface that will be used by this LANGamesGUI's GUIControlManager. Ownership is NOT transferred!
		LANGamesGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput);
#pragma endregion

#pragma region Concrete Methods
		/// Handles the player interaction with the screen, and keeps up with the games on the network and the lobby.
		/// @return What came of it, see the UpdateResult enumeration.
		UpdateResult Update();

		/// Draws the screen.
		void Draw() const;
#pragma endregion

	private:
		std::unique_ptr<GUIControlManager> m_GUIControlManager; //!< The GUIControlManager which holds all the GUIControls of the LANGamesGUI.
		std::unique_ptr<GUIControlManager> m_LobbyControlManager; //!< The GUIControlManager which holds the GUIControls of the lobby, which are those of the scenario menu.
		std::unique_ptr<ScenarioActivityConfigGUI> m_Lobby; //!< The screen that shows the joined game as its host has set it up, which is the one that the host sets it up on.
		std::string m_LobbyShown; //!< The Activity and Scene that the lobby is showing.

		std::string m_ListedGames; //!< The games that the list was last filled with, for telling when it has to be filled again.
		std::string m_SelectedGame; //!< The address or code of the game that is selected in the list, which stays selected when the list is filled again.
		bool m_NameHadFocus {}; //!< Whether the name box had focus on the last update, for saving the name once it loses it.
		bool m_AskingForName {}; //!< Whether the player tried to join an online game without a name.

		enum class Filter { All, Online, LAN };
		Filter m_Filter = Filter::All;
		GUIButton* m_HostButton;
		GUIButton* m_ControlsButton;
		GUIButton* m_AllButton;
		GUIButton* m_OnlineButton;
		GUIButton* m_LANButton;
		GUIButton* m_RefreshButton;
		GUILabel* m_SceneLabel;
		GUILabel* m_GameInfo;
		GUICollectionBox* m_Preview;
		std::string m_PreviewScene;

		int SelectedGameIndex() const;
		GUICollectionBox* m_GamesBox;
		GUIListBox* m_GamesListBox;
		GUIButton* m_JoinGameButton;
		GUITextBox* m_PlayerNameTextBox;
		GUITextBox* m_GameCodeTextBox;
		GUIButton* m_JoinByCodeButton;
		GUILabel* m_GamesStatusLabel;
		GUIButton* m_BackToMainButton;

		/// Fills the list with the games on the network, when they have changed.
		void UpdateGamesList();

		// Disallow the use of some implicit methods.
		LANGamesGUI(const LANGamesGUI& reference) = delete;
		LANGamesGUI& operator=(const LANGamesGUI& rhs) = delete;
	};
} // namespace RTE
