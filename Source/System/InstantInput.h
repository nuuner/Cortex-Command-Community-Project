#pragma once

#include "Activity.h"
#include "Controller.h"
#include "PendingInput.h"
#include "Vector.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace RTE {

	class Actor;
	class GameActivity;
	class PieMenu;
	class PieSlice;

	/// How the local player's view starts out, before the input the simulation hasn't applied yet.
	struct SwitchStart {
		bool MouseControlled = false; //!< Whether the player uses a mouse, whose left and right buttons are read directly.
		bool NextIgnored = false; //!< Whether the next release of Next Body is ignored, after the brain shortcut.
		bool PrevIgnored = false; //!< Whether the next release of Prev. Body is ignored, after the brain shortcut.
		bool BuyMenuVisible = false; //!< Whether the buy menu is open, which stops actor switching.
		bool LuaLocked = false; //!< Whether a script has locked the player's actor.
		bool PreGame = false; //!< Whether the activity is still in its pre-game, where the landing zone can't be cancelled.
		bool TeamHasActors = true; //!< Whether the team has an actor to go back to once a delivery is ordered.
		Activity::ViewState ViewState = Activity::ViewState::Normal; //!< The simulation's view state.
		double SelectHeldMS = 0; //!< How long the actor switch buttons have been held, as GameActivity's actor select timer has it.
		double ReleaseMS = 1000; //!< How long ago the actor switch buttons were let go, as Controller's release timer has it. The face button and up and down only count 250 ms after.
		bool OrderTooExpensive = false; //!< Whether the team can't pay for the order, which ends the landing zone selection even when ordering more than one.
	};

	/// What Controller makes of one pending update's input, as far as the scene cursors and the landing zone go.
	struct PredictedControls {
		Vector MouseMovement; //!< The mouse's motion, for a mouse player.
		bool HoldLeft = false; //!< Controller's HOLD_LEFT.
		bool HoldRight = false; //!< Controller's HOLD_RIGHT.
		bool HoldUp = false; //!< Controller's HOLD_UP.
		bool HoldDown = false; //!< Controller's HOLD_DOWN.
		bool ResetKeyAccel = false; //!< Whether Controller restarts its key acceleration timer.
		bool MoveLeft = false; //!< Controller's MOVE_LEFT, which moves the landing zone.
		bool MoveRight = false; //!< Controller's MOVE_RIGHT, which moves the landing zone.
	};

	/// What the local player's view will be once the simulation has applied the pending input.
	struct PredictedView {
		/// A change of controlled actor, or of what the view looks at.
		enum class Switch { None, Next, Prev, Brain, Marked, Cancel };

		Activity::ViewState ViewState = Activity::ViewState::Normal; //!< The view state after all of the pending updates.
		int FromUpdate = -1; //!< The pending update of the last change, or -1 for none.
		Switch SwitchTo = Switch::None; //!< The last switch.
		std::vector<Switch> Switches; //!< Every switch, in order, as more than one tap can be pending.
		int CursorFrom = -1; //!< The pending update a cursor state starts in, if it starts in one. 0 when it was already in one.
		bool CursorEntered = false; //!< Whether the cursor state is entered in the pending updates, at CursorFrom, rather than kept from the simulation's.
		int CursorUntil = -1; //!< The pending update a cursor state is left in, or -1 if it isn't.
		std::vector<PredictedControls> Controls; //!< What Controller makes of each pending update.
	};

	/// A slice's sub-menu, laid out as PieMenu::PreparePieSliceSubPieMenuForUse leaves it.
	struct PieSubMenuLayout {
		bool Exists = false; //!< Whether the slice has a sub-menu.
		bool SliceEnabled = true; //!< Whether the slice is enabled, which a press needs to open its sub-menu.
		std::vector<std::pair<float, int>> Slices; //!< Each of the sub-menu's slices' start angle and slot count, in its order.
		float RotAngle = 0; //!< The sub-menu's rotation.
		Directions Direction = Directions::None; //!< The quadrant of the parent it opens out of.
		int MiddleSlice = -1; //!< The slice it hovers on opening, the middle one of that quadrant, or -1 for none.
	};

	/// How the local player's actor's pie menu is before the pending input.
	struct PieMenuStart {
		bool Open = false; //!< Whether the menu is open: enabling or enabled, in its normal animation mode.
		long long OpenUpdate = -1; //!< The simulation update an open menu opened in, or -1 when it isn't known.
		long long FirstUpdate = 0; //!< The simulation update the first pending update will be.
		bool MouseControlled = false; //!< Whether the player aims with a mouse.
		Vector MouseAim; //!< The mouse's analog aim in pixels, as UInputMan has it before the first pending update.
		float MouseTrapRadius = 350; //!< UInputMan's mouse trap radius, which caps the mouse's analog aim.
		bool MouseAngleInDegrees = false; //!< Whether UInputMan::SetMouseValueAngle takes its radians as degrees, as it does with more than one mouse.
		std::vector<Vector> StickAims; //!< For a gamepad, its aim stick in each pending update.
		std::vector<std::pair<float, int>> Slices; //!< Each slice's start angle and slot count, in the menu's order.
		float RotAngle = 0; //!< The menu's rotation.
		int HoveredSlice = -1; //!< The hovered slice's index, or -1 for none.
		bool CursorVisible = false; //!< Whether the menu's cursor is shown.
		float CursorAngle = 0; //!< Where the menu's cursor is.
		std::vector<PieSubMenuLayout> SubMenus; //!< Each slice's sub-menu, by slice index. Slices past its end have none.
		double SubMenuHoverOpenDelayMS = 1000; //!< How long a slice with a sub-menu is hovered before it opens.
		double SubMenuHoverOpenElapsedMS = 0; //!< How long the hovered slice has been hovered towards that.
		int SubMenuOf = -1; //!< The slice whose sub-menu is open, or -1 for none.
		int SubHoveredSlice = -1; //!< The open sub-menu's hovered slice, or -1 for none.
		bool SubCursorVisible = false; //!< Whether the open sub-menu's cursor is shown.
		float SubCursorAngle = 0; //!< Where the open sub-menu's cursor is.
		double SubHoverLimitMS = 2000; //!< The open sub-menu's hover timer limit, past which it closes without input.
		double SubHoverElapsedMS = 0; //!< How long that timer has run.
		bool CarouselOpen = false; //!< Whether GameActivity has the inventory carousel open for the menu.
		long long CarouselUpdate = -1; //!< The simulation update the carousel last opened or closed in, or -1 when that isn't known.
	};

	/// What a press in a direction does to a digitally controlled pie menu, by slice index, as PieMenu::GetDigitalStep has it.
	struct PieDigitalStep {
		int HoveredSlice = -1; //!< The slice hovered after the press.
		bool MoveCursorToSlice = false; //!< Whether the cursor moves to a newly hovered slice.
		bool CursorToEmptyQuadrant = false; //!< Whether the cursor moves to an empty quadrant, at CursorAngle.
		float CursorAngle = 0; //!< Where the cursor moves to in an empty quadrant.
		bool Disable = false; //!< Whether the press closes the menu, which opens again as the button is still held.
		bool Ignored = false; //!< Whether the press changes nothing.
	};

	/// The local player's actor's pie menu once the simulation has applied the pending input.
	struct PredictedPieMenu {
		bool Open = false; //!< Whether it is open after the last pending update.
		long long OpenUpdate = -1; //!< The simulation update it last opened in, or -1 when that isn't known.
		long long CloseUpdate = -1; //!< The simulation update it closes in, or -1 when it doesn't.
		int HoveredSlice = -1; //!< The hovered slice's index, or -1 for none.
		bool CursorVisible = false; //!< Whether its cursor is shown.
		float CursorAngle = 0; //!< Where its cursor is.
		int SubMenuOf = -1; //!< The slice whose sub-menu is open, or -1 for none. Its slice is hovered then, and the cursor hidden.
		int SubHoveredSlice = -1; //!< The open sub-menu's hovered slice, or -1 for none.
		bool SubCursorVisible = false; //!< Whether the open sub-menu's cursor is shown.
		float SubCursorAngle = 0; //!< Where the open sub-menu's cursor is.
		bool CarouselOpen = false; //!< Whether the inventory carousel is open.
		long long CarouselUpdate = -1; //!< The simulation update the carousel last opened or closed in, or -1 when that isn't known.
	};

	/// Shows the local player what their input does without the input delay of a lockstep game: switching actors, where cursors are, and what the camera looks at.
	/// It works things out from the simulation's state and the input it hasn't applied yet, and keeps only numbers and unique IDs. Only drawing code reads it.
	class InstantInput {

	public:
		/// Works out the local player's view once the pending input has been applied, the way Controller and GameActivity::Update would.
		/// @param updates The pending input, one entry per pending update.
		/// @param start How the view is before the first of them.
		/// @param msPerUpdate How much real time passes in a simulation update, which in lockstep only moves with the simulation.
		/// @return The view after all of them.
		static PredictedView PredictView(const std::vector<PendingInputUpdate>& updates, const SwitchStart& start, double msPerUpdate);

		/// Moves a scene cursor through pending updates the way GameActivity::Update does with Controller::RelativeCursorMovement.
		/// @param view The predicted view, whose Controls are used.
		/// @param fromUpdate The first pending update that moves the cursor.
		/// @param untilUpdate The last pending update that moves the cursor, or -1 for all of them.
		/// @param start Where the cursor is before fromUpdate.
		/// @param keyAccelSeconds How long Controller's key acceleration timer has run before the first pending update.
		/// @param moveScale The scale the simulation moves this cursor with.
		/// @param msPerUpdate How much real time passes in a simulation update.
		/// @param settle What the simulation does to the cursor after each move, such as keeping it in the scene.
		/// @return Where the cursor will be.
		static Vector PredictCursor(const PredictedView& view, int fromUpdate, int untilUpdate, const Vector& start, double keyAccelSeconds, float moveScale, double msPerUpdate, const std::function<void(Vector&)>& settle);

		/// Works out the local player's actor's pie menu once the pending input has been applied, the way Controller and PieMenu::Update would.
		/// Also follows its sub-menus, and the inventory carousel GameActivity opens with it.
		/// @param updates The pending input, one entry per pending update.
		/// @param start How the menu is before the first of them.
		/// @param msPerUpdate How much real time passes in a simulation update.
		/// @param digitalStep What a press in a direction does, given the slice whose sub-menu it is in (-1 for the menu itself) and the hovered slice's index there.
		/// @return The menu after all of them.
		static PredictedPieMenu PredictPieMenu(const std::vector<PendingInputUpdate>& updates, const PieMenuStart& start, double msPerUpdate, const std::function<PieDigitalStep(int subMenuOf, int hoveredSlice, Directions pressed)>& digitalStep);

		/// Where the local player's menu cursor will be, as GUIInputWrapper::Update reads the mouse, once the simulation has applied the pending input.
		/// @param updates The pending updates, oldest first.
		/// @param mouseResMultiplier UInputMan's mouse resolution multiplier.
		/// @return The cursor in the menu's pixels, or nothing when the mouse doesn't move.
		static std::optional<Vector> PredictGUIMouse(const std::vector<PendingInputUpdate>& updates, float mouseResMultiplier);

		/// Gets whether a pie menu follows the local player's pending input. It doesn't while its actor's controller is disabled or the AI has it, as with a Lua lock or the buy menu open.
		/// @param inputMode The input mode of the menu's actor's controller.
		/// @param disabled Whether that controller is disabled.
		/// @return Whether the pending input opens and works the menu.
		static bool PieMenuTakesInput(Controller::InputMode inputMode, bool disabled);

		/// Forgets what is kept from frame to frame, so that nothing of a game is carried into the next one, whose actors can have the same unique IDs.
		static void ForgetGame();

		/// Works out what to draw ahead for the local player. Can be called more than once a frame, and each call starts over.
		static void Prepare();

		/// Gets how far a screen's camera is shifted to look where the pending input will have it look.
		/// @param screenId The screen being drawn.
		/// @return The shift for the local player's screen in a lockstep game, else zero.
		static Vector GetCameraShift(int screenId);

		/// Gets whether an actor switch is pending, during which the old actor's aim isn't drawn ahead.
		/// @return Whether one is, in a lockstep game.
		static bool IsPredictingSwitch();

		/// Gets the view state to draw a player's screen in.
		/// @param player The player whose screen is drawn.
		/// @param simViewState The simulation's view state for them.
		/// @return The predicted view state for the local player in a lockstep game, else simViewState.
		static Activity::ViewState GetDrawnViewState(int player, Activity::ViewState simViewState);

		/// Gets where to draw a player's scene cursor.
		/// @param player The player whose cursor is drawn.
		/// @param simCursor The simulation's cursor.
		/// @return Where the cursor will be for the local player in a lockstep game, else simCursor.
		static Vector GetDrawnCursor(int player, const Vector& simCursor);

		/// Gets where to draw a player's menu cursor, in the buy and inventory menus.
		/// @param player The player whose cursor is drawn.
		/// @param position Set to where the cursor will be, in the menu's pixels before its mouse offset, when this returns true.
		/// @return Whether this is the local player in a lockstep game and the pending input moves the mouse.
		static bool GetDrawnGUIMouse(int player, Vector& position);

		/// Gets where to draw a player's landing zone.
		/// @param player The player whose landing zone is drawn.
		/// @param simLandingZone The simulation's landing zone.
		/// @return Where it will be for the local player in a lockstep game, else simLandingZone.
		static Vector GetDrawnLandingZone(int player, const Vector& simLandingZone);

		/// Gets the actor the drawn actor select cursor marks.
		/// @param player The player picking an actor.
		/// @return The actor for the local player in a lockstep game, else nullptr.
		static const Actor* GetDrawnMarkedActor(int player);

		/// Gets the screen text to draw for a player instead of FrameMan's, when the predicted view state has its own.
		/// @param player The player whose screen is drawn.
		/// @return The text, empty for none, or nullptr to draw FrameMan's.
		static const char* GetDrawnScreenText(int player);

		/// Gets the pie menu to draw on an actor. For the local player's actor it can be a copy posed the way the pending input will leave the actor's own, and while picking an actor, the marked actor's ring follows the drawn cursor.
		/// @param actor The actor being drawn.
		/// @param screen The screen it is drawn on.
		/// @return The menu to draw: the actor's own to draw it as usual, another one in its place, or nullptr to draw none.
		static const PieMenu* GetDrawnPieMenu(const Actor* actor, int screen);

		/// Gets how to draw a screen's inventory carousel, which opens and closes with the pie menu drawn ahead.
		/// @param screen The screen being drawn.
		/// @param simCarouselOpen Whether the simulation's carousel is fully open. It is drawn once both are, for its animations, as its opening would play again.
		/// @return How far open to draw the carousel ahead instead of the simulation's, or nothing to draw the simulation's as usual.
		static std::optional<float> GetCarouselAhead(int screen, bool simCarouselOpen);

		/// Gets whether the local player's actor's pie menu is drawn open ahead of the simulation, which then doesn't aim.
		/// @return Whether it is, in a lockstep game.
		static bool IsPieMenuDrawnOpen();

		/// Gets the local player's view as it will be once the pending input has been applied.
		/// @return The predicted view, or the simulation's when lockstep isn't active.
		static const PredictedView& GetPredictedView();

		/// Checks PredictView against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool Check();

	private:
		static int s_Player; //!< The local player the prediction is for, or -1 when there is none.
		static Activity::ViewState s_SimViewState; //!< The simulation's view state for the local player.
		static PredictedView s_View; //!< The local player's predicted view.
		static bool s_HasCursor; //!< Whether there is a drawn scene cursor.
		static Vector s_Cursor; //!< The drawn scene cursor: the actor cursor, or the observation target while observing.
		static std::optional<Vector> s_GUIMouse; //!< The drawn menu cursor, when the pending input moves the mouse.
		static bool s_HasLandingZone; //!< Whether there is a drawn landing zone.
		static Vector s_LandingZone; //!< The drawn landing zone.
		static Vector s_CameraShift; //!< How far the local player's camera is shifted.
		static int s_CameraScreen; //!< The screen the camera shift is for, or -1 when there is none.
		static int s_Screen; //!< The local player's screen, or -1 when there is no prediction.

		static int64_t s_PieActorID; //!< The unique ID of the actor whose pie menu is drawn ahead, or 0 for none.
		static long long s_PieOpenUpdate; //!< The simulation update that actor's menu opened or will open in, as last predicted, or -1.
		static long long s_PieCloseUpdate; //!< The simulation update that actor's menu closed or will close in, as last predicted, or -1. Its closing isn't drawn again once the simulation gets there.
		static PieMenu* s_PieCopy; //!< The drawing copy of that actor's menu, owned here.
		static std::vector<std::tuple<const PieSlice*, bool, std::string>> s_PieCopySource; //!< Each slice of the menu the copy was made from, with whether it was enabled and its description, to tell when to make it again.
		static bool s_PieOverride; //!< Whether s_PieDrawn is drawn in place of that actor's own menu.
		static const PieMenu* s_PieDrawn; //!< What is drawn in place of that actor's own menu: the copy, or nullptr once its predicted closing has played.
		static bool s_PieDrawnOpen; //!< Whether the copy is drawn open.
		static long long s_CarouselUpdate; //!< The simulation update the carousel opened or closed in, or will, as last predicted, or -1.
		static bool s_CarouselDrawnOpen; //!< Whether the carousel is predicted open.
		static float s_CarouselProgress; //!< How far open the carousel is drawn ahead.

		static int64_t s_DrawnMarkedID; //!< The unique ID of the actor the drawn actor select cursor marks, or 0 for none.
		static bool s_HideSimRings; //!< Whether rings the simulation draws for its own marked actor are hidden.
		static PieMenu* s_RingCopy; //!< A drawing copy of the drawn marked actor's menu, frozen as a ring, until the simulation marks that actor. Owned here.
		static int64_t s_RingCopyActorID; //!< The unique ID of the actor s_RingCopy was made from, or 0.

		/// Works out the local player's actor's pie menu and the marked actor's ring, for GetDrawnPieMenu.
		/// @param activity The activity.
		/// @param player The local player.
		/// @param controlledActor The local player's actor, or nullptr.
		/// @param updates The pending input.
		/// @param msPerUpdate How much real time passes in a simulation update.
		static void PreparePieMenus(const GameActivity* activity, int player, const Actor* controlledActor, const std::vector<PendingInputUpdate>& updates, double msPerUpdate);

		/// Drops the drawing copy of the local player's actor's menu and what is known about that menu.
		static void ForgetPieMenu();

		/// Drops the marked actor's ring copy.
		static void ForgetRing();
	};
} // namespace RTE
