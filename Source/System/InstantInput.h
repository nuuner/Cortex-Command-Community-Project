#pragma once

#include "Activity.h"
#include "PendingInput.h"
#include "Vector.h"

#include <functional>
#include <vector>

namespace RTE {

	class Actor;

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
		int CursorUntil = -1; //!< The pending update a cursor state is left in, or -1 if it isn't.
		std::vector<PredictedControls> Controls; //!< What Controller makes of each pending update.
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
		static bool s_HasLandingZone; //!< Whether there is a drawn landing zone.
		static Vector s_LandingZone; //!< The drawn landing zone.
		static Vector s_CameraShift; //!< How far the local player's camera is shifted.
		static int s_CameraScreen; //!< The screen the camera shift is for, or -1 when there is none.
	};
} // namespace RTE
