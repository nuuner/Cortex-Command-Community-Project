#pragma once

#include "Activity.h"
#include "NetLobby.h"

#include <array>

namespace RTE {

	class GameActivity;
	class AllegroBitmap;
	class GUIControlManager;
	class GUICollectionBox;
	class GUIComboBox;
	class GUICheckbox;
	class GUIButton;
	class GUILabel;
	class GUISlider;
	class GUITextBox;
	class GUIEvent;

	/// Handling for the scenario Activity configuration screen composition and interaction.
	class ScenarioActivityConfigGUI {

	public:
#pragma region Creation
		/// Constructor method used to instantiate a ScenarioActivityConfigGUI object in system memory and make it ready for use.
		/// @param parentControlManager Pointer to the parent GUIControlManager which owns all the GUIControls of this ScenarioActivityConfigGUI. Ownership is NOT transferred!
		explicit ScenarioActivityConfigGUI(GUIControlManager* parentControlManager);
#pragma endregion

#pragma region Getters and Setters
		/// Gets whether this ScenarioActivityConfigGUI is currently visible and enabled.
		/// @return Whether this ScenarioActivityConfigGUI is currently visible and enabled.
		bool IsEnabled() const;

		/// Enables or disables the ScenarioActivityConfigGUI.
		/// @param enable Show and enable or hide and disable the ScenarioActivityConfigGUI.
		/// @param selectedActivity Pointer to the Activity this ScenarioActivityConfigGUI will be configuring for.
		/// @param selectedScene Pointer to the Scene the passed in Activity will be using.
		void SetEnabled(bool enable, const Activity* selectedActivity = nullptr, const Scene* selectedScene = nullptr, const std::vector<Scene*>& scenes = {});

		/// Gets whether a game of an Activity can be hosted for another machine to join.
		static bool CanBeHosted(const Activity& activity);
		static void ShowScenePreview(GUICollectionBox* box, const Scene* scene);
#pragma endregion

#pragma region Concrete Methods
		/// Updates the ScenarioActivityConfigGUI state.
		/// @param mouseX Mouse X position.
		/// @param mouseY Mouse Y position.
		/// @return Whether the player started a new game through the ScenarioActivityConfigGUI.
		bool Update(int mouseX, int mouseY);

		/// Draws the ScenarioActivityConfigGUI to the screen.
		void Draw();

		/// Starts hosting a game from this screen, once the player has a name if it is online.
		/// @param reach Who can join it.
		/// @param nameConfirmed Whether the player accepted the suggested online name.
		/// @return Whether that worked.
		bool StartHostingGame(NetLobby::Reach reach, bool nameConfirmed = false);

		/// Sets the screen up the way a game was hosted from it, and hosts it again, for the players to get back to after their game. The screen has to be enabled for the game's Activity and Scene.
		/// @param setup How the game was set up.
		/// @param reach Who could join it.
		void RestoreHostedGame(const NetLobby::Setup& setup, NetLobby::Reach reach);
#pragma endregion

	private:
		/// Enumeration for all the player columns in the player setup box. "Extends" the Players enumeration by adding an entry for the CPU player.
		enum PlayerColumns {
			PlayerCPU = Players::MaxPlayerCount,
			PlayerColumnCount
		};

		/// Enumeration for all the team rows in the player setup box. "Extends" the Teams enumeration by adding an entry for unused (disabled) Team.
		enum TeamRows {
			DisabledTeam = Activity::Teams::MaxTeamCount,
			TeamRowCount
		};

		GUIControlManager* m_GUIControlManager; //!< The GUIControlManager which holds all the GUIControls of this menu. Not owned by this.

		const GameActivity* m_SelectedActivity {}; //!< The Activity this ScenarioActivityConfigGUI is configuring.
		const GameActivity* m_PreviouslySelectedActivity {}; //!< The Activity this ScenarioActivityConfigGUI was configuring last, before it got was disabled.
		const Scene* m_SelectedScene {}; //!< The Scene the selected Activity will be using.

		/// What a LAN game adds. The machine that hosts one uses this screen as ever, and the machine that joined shows the same screen filled in with the host's setup, where its player can only pick their own team and that team's tech.
		GUILabel* m_TitleLabel; //!< The title of the screen, which says who the LAN game is with.
		std::string m_DefaultTitle; //!< What the title says when there is no LAN game.
		GUILabel* m_LANSwitchesLabel; //!< Says how the checkboxes are set to the player who joined, who can't change them.
		int m_LANLook { -1 }; //!< What the screen is laid out for: 0 for no LAN game, 1 for hosting one, 2 for having joined one, 3 for asking for a name to host online.
		bool m_CanHost {}; //!< Whether the selected preset admits a legal network game.
		bool m_LANHadPeer {}; //!< Whether the other machine was there on the last update, when hosting.
		bool m_LANCouldStart {}; //!< Whether the game could be started on the last update, when hosting.
		bool m_LANWasReady {}; //!< Whether this machine's player was ready on the last update, when joined.
		bool m_LANGuestsWereReady {}; //!< Whether all guests were ready on the last update, when hosting.
		bool m_LANPeerLeft {}; //!< Whether the player who joined has left since.
		std::string m_LANPeerName; //!< The guest name to display when the last guest leaves.
		std::array<GUIButton*, 4> m_KickButtons{};
		uint64_t m_ConfirmKick = 0; //!< Guest session, so a replacement in the same slot cannot be kicked by mistake.
		Timer m_KickTimer;
		std::string m_HostError;
		int m_ConfirmReach = -2; //!< -1 is Off, 0 to 2 are the hosting modes.
		uint64_t m_ReachRevision = 0;
		Timer m_ReachTimer;
		Timer m_LANPeerLeftTimer; //!< How long ago they left.
		std::array<GUILabel*, 4> m_RosterLabels{};
		std::array<GUILabel*, 4> m_StatusLabels{};
		GUILabel* m_SessionLabel;
		GUIButton* m_CopyButton;
		Timer m_CopyTimer;
		bool m_Copied = false;
		GUIButton* m_SendButton;
		GUILabel* m_ChatLabel;
		GUITextBox* m_ChatInput;
		size_t m_ChatBottom = 0; //!< Last visible message number, or zero to follow incoming chat.
		float m_ChatWheelRemainder = 0;
		GUICollectionBox* m_LobbyPreview;
		const Scene* m_PreviewScene = nullptr;
		void LayoutLobby(bool lobby, bool askingForName);
		void UpdateLobbyDetails();
		void DrawLobbyGrid();
		std::array<int, 4> m_LANShownDevices{-1, -1, -1, -1};
		NetLobby::Setup m_AppliedSetup; //!< The host's setup that the screen was last filled in with, when joined.
		bool m_SetupApplied {}; //!< Whether it was filled in with one at all.
		std::string m_RequestedTech; //!< The tech that the host was last asked for, until it shows in its setup.
		Timer m_RequestTimer; //!< How long ago that was.
		int m_LockedCPUTeam { Activity::Teams::NoTeam }; //!< Which team the CPU is locked to, if any.

		bool m_StartingGoldAdjustedManually {}; //!< Whether the player adjusted the starting gold, meaning it should stop automatically adjusting to the difficulty setting default starting gold where applicable.

		Timer m_StartGameButtonBlinkTimer; //!< Timer for blinking the start game button.

		bool m_TechListFetched {}; //!< Whether the tech list was fetched and each team's ComboBox was populated with it, even if no valid tech modules were added.

		/// GUI elements that compose the Activity setup box.
		GUICollectionBox* m_ActivityConfigBox;
		GUILabel* m_StartErrorLabel;
		GUIButton* m_StartGameButton;
		GUIButton* m_CancelConfigButton;
		GUILabel* m_ActivityDifficultyLabel;
		GUISlider* m_ActivityDifficultySlider;
		GUILabel* m_StartingGoldLabel;
		GUISlider* m_StartingGoldSlider;
		GUICheckbox* m_RequireClearPathToOrbitCheckbox;
		GUICheckbox* m_FogOfWarCheckbox;
		GUICheckbox* m_DeployUnitsCheckbox;
		GUILabel* m_MultiplayerLabel;
		GUIComboBox* m_MultiplayerComboBox; //!< Off, or who can join the game: each entry's extra index is -1 or a NetLobby::Reach.
		int m_PickedReach { -1 }; //!< What was last picked from the Multiplayer list, see GetPickedReach.
		GUILabel* m_PlayerNameLabel;
		GUITextBox* m_PlayerNameTextBox; //!< Where the player sets their name, when they pick an online game without one.
		std::vector<Scene*> m_CompatibleScenes;
		GUIButton* m_LANSceneButton;
		GUIButton* m_LANControlsButton; //!< Changes what the host plays a LAN game with.
		GUILabel* m_CPULockLabel;
		GUICollectionBox* m_PlayersAndTeamsConfigBox;
		std::array<GUICollectionBox*, TeamRows::TeamRowCount> m_TeamIconBoxes;
		std::array<GUILabel*, TeamRows::TeamRowCount> m_TeamNameLabels;
		std::array<std::array<GUICollectionBox*, TeamRows::TeamRowCount>, PlayerColumns::PlayerColumnCount> m_PlayerBoxes;
		std::array<GUIComboBox*, Activity::Teams::MaxTeamCount> m_TeamTechComboBoxes;
		std::array<GUILabel*, Activity::Teams::MaxTeamCount> m_TeamAISkillLabels;
		std::array<GUISlider*, Activity::Teams::MaxTeamCount> m_TeamAISkillSliders;

#pragma region Activity Configuration Screen Handling
		/// Fills each team's Tech ComboBox with all valid Tech DataModules.
		void PopulateTechComboBoxes();

		/// Helper function for multimouse support. Creates a list of human controlled players.
		std::vector<int> GetHumanPlayers();

		/// Resets the configuration screen to the selected Activity's default settings and enables/disables attribute settings accordingly, making the configuration screen ready for interaction.
		void ResetActivityConfigBox();

		/// Sets up and starts the currently selected Activity with the configured settings.
		void StartGame();

		/// Gets how the game is set up, as the other machine of a LAN game needs to know it to start the same one.
		/// @param pickRandomTechs Whether to settle which tech the teams that are set to a random one get, which is for when the game starts.
		/// @return The setup.
		NetLobby::Setup GetLANGameSetup(bool pickRandomTechs);

		/// Gets how the LAN game that is being hosted is coming along, to show to the player.
		/// @param canStart Gets set to whether the game can be started.
		/// @return What to show.
		std::string GetLANGameStatus(bool& canStart);

		/// Sets the player columns up for the game that is hosted: each guest starts on no team.
		void PlaceHostedPlayers();

		/// Gets who can join, as picked from the Multiplayer list.
		/// @return The NetLobby::Reach, or -1 for Off.
		int GetPickedReach();

		/// Gets whether an online game was picked and waits for the player to set their name.
		bool IsAskingForName() { return GetPickedReach() > static_cast<int>(NetLobby::Reach::LAN) && !NetLobby::IsHosting(); }

		/// Lays the screen out for hosting a LAN game, for having joined one, or for neither.
		void UpdateLANLook();

		/// Keeps the LAN game that is being hosted going: lets the other machine know of the setup, and does what its player asks for.
		/// @param status What is wrong with how the players are put on teams, which gets set to what to show to the player.
		/// @param canStart Gets set to whether the game can be started.
		/// @return Whether the game has started.
		bool UpdateAsHost(std::string& status, bool& canStart);

		/// Updates the screen on the machine that joined a LAN game.
		/// @return Whether the game has started, which it never has from here.
		bool UpdateAsJoiner(int mouseX, int mouseY);

		/// Fills the screen in with a setup that the host sent.
		void ApplySetup(const NetLobby::Setup& setup);

		/// Selects a tech for a team by its module name, or by "-All-" or "-Random-".
		/// @return Whether the team can have it.
		bool SelectTech(int team, const std::string& tech);

		/// Gets the icon to show a player with, which is of the device that they play with.
		const Icon* GetPlayerIcon(int player) const;

		/// Puts a player or the CPU on one row of its column, and takes it off all others.
		/// @param row The row, or -1 to leave the whole column empty.
		void PlaceInColumn(int player, int row);

		/// Shows all players of a network game with the devices that they play with now.
		void RefreshLANIcons();

		/// Gets whether the rules of the Activity let a player or the CPU be on a row.
		bool CanPlace(int player, int row) const;

		/// Updates the starting gold slider to the Activity difficulty setting (when applicable) and updates the value in the label according to the value in the slider.
		/// @return
		void UpdateStartingGoldSliderAndLabel();

		/// Updates the currently hovered cell in the players and teams config box to apply the hovered visual and removes the hovered visual from any other cells. Also handles clicking on cells.
		/// @param mouseX Mouse X position.
		/// @param mouseY Mouse Y position.
		void UpdatePlayerTeamSetupCell(int mouseX, int mouseY);

		/// Handles the player interaction with a cell in the players and teams config box.
		/// @param clickedPlayer The player box that was clicked.
		/// @param clickedTeam The team box that was clicked.
		void HandleClickOnPlayerTeamSetupCell(int clickedPlayer, int clickedTeam);

		/// Handles the player interaction with the ScenarioActivityConfigGUI GUI elements.
		/// @return Whether the player started a new game through the ScenarioActivityConfigGUI.
		bool HandleInputEvents();
#pragma endregion

		// Disallow the use of some implicit methods.
		ScenarioActivityConfigGUI(const ScenarioActivityConfigGUI& reference) = delete;
		ScenarioActivityConfigGUI& operator=(const ScenarioActivityConfigGUI& rhs) = delete;
	};
} // namespace RTE
