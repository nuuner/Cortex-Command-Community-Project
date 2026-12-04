#include "InstantInput.h"

#include "ActivityMan.h"
#include "Actor.h"
#include "BuyMenuGUI.h"
#include "CameraMan.h"
#include "GameActivity.h"
#include "MovableMan.h"
#include "NetLockstep.h"
#include "SceneMan.h"
#include "TimerMan.h"

#include <format>
#include <iostream>
#include <string>

using namespace RTE;

PredictedView InstantInput::s_View;
Vector InstantInput::s_CameraShift;
int InstantInput::s_CameraScreen = -1;

PredictedView InstantInput::PredictView(const std::vector<PendingInputUpdate>& updates, const SwitchStart& start, double msPerUpdate) {
	using ViewState = Activity::ViewState;
	using Switch = PredictedView::Switch;
	auto isCursorState = [](ViewState viewState) { return viewState == ViewState::ActorSelect || viewState == ViewState::AIGoToPoint || viewState == ViewState::UnitSelectCircle || viewState == ViewState::LandingZoneSelect; };
	// Controller's m_ReleaseDelay and the hold GameActivity waits for before ActorSelect.
	const double releaseDelayMS = 250;
	const double selectHoldMS = 250;

	PredictedView view;
	view.ViewState = start.ViewState;
	view.CursorFrom = isCursorState(start.ViewState) ? 0 : -1;
	bool nextIgnored = start.NextIgnored;
	bool prevIgnored = start.PrevIgnored;
	double selectMS = start.SelectHeldMS;
	double releaseMS = start.ReleaseMS;

	for (int updateIndex = 0; updateIndex < static_cast<int>(updates.size()); ++updateIndex) {
		const PendingInputUpdate& update = updates[updateIndex];
		auto change = [&view, updateIndex](ViewState viewState, Switch switchTo) {
			view.ViewState = viewState;
			view.FromUpdate = updateIndex;
			if (switchTo != Switch::None) {
				view.SwitchTo = switchTo;
				view.Switches.push_back(switchTo);
			}
		};
		bool wasInCursorState = isCursorState(view.ViewState);
		// Real time only moves with the simulation in lockstep, before each update.
		selectMS += msPerUpdate;
		releaseMS += msPerUpdate;

		// Controller::UpdatePlayerInput, UpdatePlayerPieMenuInput and UpdatePlayerAnalogInput.
		bool nextHeld = update.Held[InputElements::INPUT_NEXT];
		bool prevHeld = update.Held[InputElements::INPUT_PREV];
		bool actorBrain = (nextHeld && update.Pressed[InputElements::INPUT_PREV]) || (update.Pressed[InputElements::INPUT_NEXT] && prevHeld);
		bool actorNext = false;
		bool actorPrev = false;
		if (actorBrain) {
			nextIgnored = prevIgnored = true;
		} else if (update.Released[InputElements::INPUT_NEXT]) {
			actorNext = !nextIgnored;
			nextIgnored = false;
		} else if (update.Released[InputElements::INPUT_PREV]) {
			actorPrev = !prevIgnored;
			prevIgnored = false;
		}
		bool actorPrep = nextHeld || prevHeld;
		bool actionsAllowed = !actorPrep && releaseMS > releaseDelayMS;
		if (actorPrep) {
			releaseMS = 0;
		}
		bool pressPrimary = start.MouseControlled ? update.MousePressed[MouseButtons::MOUSE_LEFT] : update.Pressed[InputElements::INPUT_FIRE];
		bool pressSecondary = start.MouseControlled ? update.MousePressed[MouseButtons::MOUSE_RIGHT] : update.Pressed[InputElements::INPUT_PIEMENU_DIGITAL];
		bool pressFaceButton = actionsAllowed && (update.Pressed[InputElements::INPUT_FIRE] || update.Pressed[InputElements::INPUT_AIM]);
		bool moveUpOrDown = actionsAllowed && (update.Held[InputElements::INPUT_L_UP] || update.Held[InputElements::INPUT_AIM_UP] || update.Held[InputElements::INPUT_L_DOWN] || update.Held[InputElements::INPUT_AIM_DOWN]);

		// GameActivity::Update's player-commanded actor switching.
		if (view.ViewState != ViewState::Observe) {
			bool selecting = view.ViewState == ViewState::ActorSelect;
			if (actorBrain && !selecting) {
				change(ViewState::Normal, Switch::Brain);
			} else if (actorNext && !selecting && !start.BuyMenuVisible && !start.LuaLocked) {
				change(ViewState::Normal, Switch::Next);
			} else if (actorPrev && !selecting && !start.BuyMenuVisible) {
				change(ViewState::Normal, Switch::Prev);
			} else if (!selecting && !start.BuyMenuVisible && !start.LuaLocked && actorPrep) {
				if (selectMS > selectHoldMS) {
					change(ViewState::ActorSelect, Switch::None);
				}
			} else {
				selectMS = 0;
			}
		}

		// Then the view state's own exits.
		switch (view.ViewState) {
			case ViewState::ActorSelect:
				if (pressSecondary) {
					change(ViewState::Normal, Switch::Cancel);
				} else if (actorNext || actorPrev || pressFaceButton || pressPrimary) {
					change(ViewState::Normal, Switch::Marked);
				}
				break;
			case ViewState::AIGoToPoint:
			case ViewState::UnitSelectCircle:
				if (pressSecondary || actorPrep || (view.ViewState == ViewState::UnitSelectCircle && (pressFaceButton || pressPrimary))) {
					change(ViewState::Normal, Switch::None);
				}
				break;
			case ViewState::LandingZoneSelect:
				if (pressSecondary && !start.PreGame) {
					change(ViewState::Normal, Switch::None);
				} else if ((pressFaceButton || pressPrimary) && (!moveUpOrDown || start.OrderTooExpensive)) {
					change(start.TeamHasActors ? ViewState::Normal : ViewState::Observe, Switch::None);
				}
				break;
			default:
				break;
		}

		bool inCursorState = isCursorState(view.ViewState);
		if (inCursorState && !wasInCursorState) {
			view.CursorFrom = updateIndex;
			view.CursorUntil = -1;
		} else if (!inCursorState && wasInCursorState) {
			view.CursorUntil = updateIndex;
		}
	}
	return view;
}

void InstantInput::Prepare() {
	s_View = PredictedView();
	s_CameraShift.Reset();
	s_CameraScreen = -1;
	GameActivity* activity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
	if (!NetLockstep::IsActive() || !activity) {
		return;
	}
	int player = NetLockstep::GetLocalPlayer();
	int team = activity->GetTeamOfPlayer(player);
	const Controller* controller = activity->GetPlayerController(player);
	// GameActivity::Update leaves the view alone while editing.
	if (!controller || team == Activity::Teams::NoTeam || activity->GetActivityState() == Activity::ActivityState::Editing) {
		return;
	}

	SwitchStart start;
	start.MouseControlled = controller->IsMouseControlled();
	start.NextIgnored = controller->IsNextIgnored();
	start.PrevIgnored = controller->IsPrevIgnored();
	start.BuyMenuVisible = activity->IsBuyGUIVisible(player);
	start.LuaLocked = activity->IsActorLuaLocked(player);
	start.PreGame = activity->GetActivityState() == Activity::ActivityState::PreGame;
	start.TeamHasActors = !g_MovableMan.GetTeamRoster(team)->empty();
	start.ViewState = activity->GetViewState(player);
	start.SelectHeldMS = activity->GetActorSelectHeldMS(player);
	start.ReleaseMS = controller->GetReleaseTimerMS();
	const BuyMenuGUI* buyGUI = activity->GetBuyGUI(player);
	start.OrderTooExpensive = buyGUI && buyGUI->GetTotalOrderCost() > activity->GetTeamFunds(team);
	s_View = PredictView(PendingInput::ReadLocal(), start, g_TimerMan.GetDeltaTimeMS());

	// Follow the switches to the actor the view will be on.
	const Actor* viewedActor = activity->GetControlledActor(player);
	for (PredictedView::Switch switchTo: s_View.Switches) {
		switch (switchTo) {
			case PredictedView::Switch::Next:
			case PredictedView::Switch::Prev: {
				bool tryBrain = false;
				viewedActor = activity->FindPrevOrNextActor(switchTo == PredictedView::Switch::Next, player, team, viewedActor, nullptr, tryBrain);
				break;
			}
			case PredictedView::Switch::Brain:
				if (const Actor* brain = activity->GetPlayerBrain(player)) {
					viewedActor = brain;
				}
				break;
			case PredictedView::Switch::Marked: {
				// shortcut: the simulation's cursor, until the cursor is drawn ahead too.
				Vector markedDistance;
				if (const Actor* marked = g_MovableMan.GetClosestTeamActor(team, player, activity->GetActorSelectCursor(player), g_SceneMan.GetSceneWidth(), markedDistance, true)) {
					viewedActor = marked;
				}
				break;
			}
			default:
				break;
		}
	}
	// A switch, or a cursor view left for the actor's, which the view follows outside the pre-game as GameActivity::Update has it.
	// The simulation's pointers can outlive their actors for a while, so only one still in MovableMan is looked at.
	if (s_View.FromUpdate >= 0 && s_View.ViewState == Activity::ViewState::Normal && !start.PreGame && viewedActor && g_MovableMan.IsActor(viewedActor)) {
		s_CameraScreen = activity->ScreenOfPlayer(player);
		s_CameraShift = g_SceneMan.ShortestDistance(g_CameraMan.GetScrollTarget(s_CameraScreen), viewedActor->GetViewPoint(), g_SceneMan.SceneWrapsX() || g_SceneMan.SceneWrapsY());
	}
}

Vector InstantInput::GetCameraShift(int screenId) {
	return NetLockstep::IsActive() && screenId == s_CameraScreen ? s_CameraShift : Vector();
}

bool InstantInput::IsPredictingSwitch() {
	return NetLockstep::IsActive() && !s_View.Switches.empty();
}

const PredictedView& InstantInput::GetPredictedView() {
	static const PredictedView none;
	return NetLockstep::IsActive() ? s_View : none;
}

bool InstantInput::Check() {
	bool allPassed = true;
	using Switch = PredictedView::Switch;
	using ViewState = Activity::ViewState;
	auto expect = [&allPassed](const std::string& name, const PredictedView& view, ViewState viewState, int fromUpdate, Switch switchTo, int cursorFrom = -1, int cursorUntil = -1) {
		if (view.ViewState != viewState || view.FromUpdate != fromUpdate || view.SwitchTo != switchTo || view.CursorFrom != cursorFrom || view.CursorUntil != cursorUntil) {
			std::cerr << std::format("Instant input case {}: expected view state {}, from update {}, switch {}, cursor {} to {}; got {}, {}, {}, {} to {}.", name,
			    static_cast<int>(viewState), fromUpdate, static_cast<int>(switchTo), cursorFrom, cursorUntil,
			    static_cast<int>(view.ViewState), view.FromUpdate, static_cast<int>(view.SwitchTo), view.CursorFrom, view.CursorUntil) << std::endl;
			allPassed = false;
		}
	};
	const double msPerUpdate = 1000.0 / 60.0;
	auto updatesOf = [](int count) { return std::vector<PendingInputUpdate>(count); };

	std::vector<PendingInputUpdate> updates = updatesOf(3);
	updates[0].Pressed[InputElements::INPUT_PREV] = updates[0].Held[InputElements::INPUT_PREV] = updates[1].Held[InputElements::INPUT_PREV] = true;
	updates[2].Released[InputElements::INPUT_PREV] = true;
	expect("switch-tap", PredictView(updates, SwitchStart(), msPerUpdate), ViewState::Normal, 2, Switch::Prev);

	updates = updatesOf(2);
	updates[0].Held[InputElements::INPUT_NEXT] = updates[1].Held[InputElements::INPUT_NEXT] = true;
	updates[1].Pressed[InputElements::INPUT_PREV] = updates[1].Held[InputElements::INPUT_PREV] = true;
	expect("switch-brain", PredictView(updates, SwitchStart(), msPerUpdate), ViewState::Normal, 1, Switch::Brain);

	SwitchStart prevIgnored;
	prevIgnored.PrevIgnored = true;
	updates = updatesOf(1);
	updates[0].Released[InputElements::INPUT_PREV] = true;
	expect("switch-after-brain", PredictView(updates, prevIgnored, msPerUpdate), ViewState::Normal, -1, Switch::None);

	SwitchStart buyMenuOpen;
	buyMenuOpen.BuyMenuVisible = true;
	updates = updatesOf(2);
	updates[0].Pressed[InputElements::INPUT_NEXT] = updates[0].Held[InputElements::INPUT_NEXT] = true;
	updates[1].Released[InputElements::INPUT_NEXT] = true;
	expect("switch-buy-menu-open", PredictView(updates, buyMenuOpen, msPerUpdate), ViewState::Normal, -1, Switch::None);

	// GameActivity's timer has to be past 250 ms, and real time moves by an update before each one is run.
	SwitchStart heldForAWhile;
	heldForAWhile.SelectHeldMS = 195;
	updates = updatesOf(5);
	for (PendingInputUpdate& update: updates) {
		update.Held[InputElements::INPUT_NEXT] = true;
	}
	expect("select-hold", PredictView(updates, heldForAWhile, msPerUpdate), ViewState::ActorSelect, 3, Switch::None, 3);

	SwitchStart selecting;
	selecting.ViewState = ViewState::ActorSelect;
	selecting.MouseControlled = true;
	updates = updatesOf(2);
	updates[1].MousePressed[MouseButtons::MOUSE_LEFT] = true;
	expect("select-finish", PredictView(updates, selecting, msPerUpdate), ViewState::Normal, 1, Switch::Marked, 0, 1);

	updates = updatesOf(2);
	updates[1].MousePressed[MouseButtons::MOUSE_RIGHT] = true;
	expect("select-cancel-mouse", PredictView(updates, selecting, msPerUpdate), ViewState::Normal, 1, Switch::Cancel, 0, 1);

	selecting.MouseControlled = false;
	updates = updatesOf(1);
	updates[0].Pressed[InputElements::INPUT_PIEMENU_DIGITAL] = true;
	expect("select-cancel", PredictView(updates, selecting, msPerUpdate), ViewState::Normal, 0, Switch::Cancel, 0, 0);

	SwitchStart goingTo;
	goingTo.ViewState = ViewState::AIGoToPoint;
	updates = updatesOf(1);
	updates[0].Pressed[InputElements::INPUT_PIEMENU_DIGITAL] = true;
	expect("goto-exit", PredictView(updates, goingTo, msPerUpdate), ViewState::Normal, 0, Switch::None, 0, 0);

	return allPassed;
}
