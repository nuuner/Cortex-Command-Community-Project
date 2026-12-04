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

#include <cmath>
#include <format>
#include <iostream>
#include <string>

using namespace RTE;

int InstantInput::s_Player = -1;
Activity::ViewState InstantInput::s_SimViewState = Activity::ViewState::Normal;
PredictedView InstantInput::s_View;
bool InstantInput::s_HasCursor = false;
Vector InstantInput::s_Cursor;
bool InstantInput::s_HasLandingZone = false;
Vector InstantInput::s_LandingZone;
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
		PredictedControls& controls = view.Controls.emplace_back();
		controls.MouseMovement = start.MouseControlled ? update.MouseMotion : Vector();
		controls.HoldLeft = update.Held[InputElements::INPUT_L_LEFT] || update.Held[InputElements::INPUT_AIM_LEFT];
		controls.HoldRight = update.Held[InputElements::INPUT_L_RIGHT] || update.Held[InputElements::INPUT_AIM_RIGHT];
		controls.HoldUp = update.Held[InputElements::INPUT_L_UP] || update.Held[InputElements::INPUT_AIM_UP];
		controls.HoldDown = update.Held[InputElements::INPUT_L_DOWN] || update.Held[InputElements::INPUT_AIM_DOWN];
		bool pressDirection = update.Pressed[InputElements::INPUT_L_LEFT] || update.Pressed[InputElements::INPUT_AIM_LEFT] || update.Pressed[InputElements::INPUT_L_RIGHT] || update.Pressed[InputElements::INPUT_AIM_RIGHT] ||
		    update.Pressed[InputElements::INPUT_L_UP] || update.Pressed[InputElements::INPUT_AIM_UP] || update.Pressed[InputElements::INPUT_L_DOWN] || update.Pressed[InputElements::INPUT_AIM_DOWN];
		controls.ResetKeyAccel = actorNext || actorPrev || pressDirection;
		controls.MoveRight = actionsAllowed && (update.Held[InputElements::INPUT_L_RIGHT] || (!update.Held[InputElements::INPUT_AIM_LEFT] && update.Held[InputElements::INPUT_AIM_RIGHT]));
		controls.MoveLeft = actionsAllowed && ((!update.Held[InputElements::INPUT_L_RIGHT] && update.Held[InputElements::INPUT_L_LEFT]) || update.Held[InputElements::INPUT_AIM_LEFT]);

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

Vector InstantInput::PredictCursor(const PredictedView& view, int fromUpdate, int untilUpdate, const Vector& start, double keyAccelSeconds, float moveScale, double msPerUpdate, const std::function<void(Vector&)>& settle) {
	Vector cursor = start;
	int lastUpdate = untilUpdate >= 0 ? std::min(untilUpdate, static_cast<int>(view.Controls.size()) - 1) : static_cast<int>(view.Controls.size()) - 1;
	for (int updateIndex = 0; updateIndex <= lastUpdate; ++updateIndex) {
		const PredictedControls& controls = view.Controls[updateIndex];
		// Real time moves before each update, and Controller restarts the timer before GameActivity moves the cursor.
		keyAccelSeconds = controls.ResetKeyAccel ? 0 : keyAccelSeconds + msPerUpdate / 1000.0;
		if (updateIndex < fromUpdate) {
			continue;
		}
		// The analog cursor is only filled while the analog pie menu is open, which these views don't have.
		Controller::CursorInput input;
		input.MouseMovement = controls.MouseMovement;
		input.HoldLeft = controls.HoldLeft;
		input.HoldRight = controls.HoldRight;
		input.HoldUp = controls.HoldUp;
		input.HoldDown = controls.HoldDown;
		input.KeyAccelSeconds = keyAccelSeconds;
		Controller::CursorMovement(input, moveScale, cursor);
		settle(cursor);
	}
	return cursor;
}

void InstantInput::Prepare() {
	s_Player = -1;
	s_SimViewState = Activity::ViewState::Normal;
	s_View = PredictedView();
	s_HasCursor = false;
	s_Cursor.Reset();
	s_HasLandingZone = false;
	s_LandingZone.Reset();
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
	double msPerUpdate = g_TimerMan.GetDeltaTimeMS();
	s_View = PredictView(PendingInput::ReadLocal(), start, msPerUpdate);
	s_Player = player;
	s_SimViewState = start.ViewState;
	using ViewState = Activity::ViewState;
	const Actor* controlledActor = activity->GetControlledActor(player);
	if (controlledActor && !g_MovableMan.IsActor(controlledActor)) {
		controlledActor = nullptr;
	}
	bool wraps = g_SceneMan.SceneWrapsX() || g_SceneMan.SceneWrapsY();
	int screen = activity->ScreenOfPlayer(player);

	// The scene cursor, as GameActivity::Update moves it, up to the update that leaves its view.
	std::function<void(Vector&)> settle = [](Vector& cursor) { g_SceneMan.ForceBounds(cursor); };
	int cursorFrom = -1;
	Vector cursorStart = activity->GetActorSelectCursor(player);
	float moveScale = 1.0F;
	if (start.ViewState == ViewState::Observe) {
		cursorFrom = 0;
		cursorStart = activity->GetObservationTarget(player);
		moveScale = 1.2F;
	} else if (s_View.CursorFrom == 0 && start.ViewState != ViewState::LandingZoneSelect) {
		cursorFrom = 0;
		if (start.ViewState == ViewState::UnitSelectCircle && controlledActor) {
			// shortcut: kept within 350 of the actor by the shortest distance, not by GameActivity's own seam rule, which differs only across a wrapping seam.
			Vector actorPos = controlledActor->GetPos();
			settle = [actorPos, wraps](Vector& cursor) {
				cursor = actorPos + g_SceneMan.ShortestDistance(actorPos, cursor, wraps).CapMagnitude(350.0F);
				g_SceneMan.ForceBounds(cursor);
			};
		}
	} else if (s_View.CursorFrom > 0 && controlledActor) {
		// Entering ActorSelect puts the cursor at the actor's head, in the same update that first moves it.
		cursorFrom = s_View.CursorFrom;
		cursorStart = controlledActor->GetCPUPos();
	}
	if (cursorFrom >= 0) {
		s_Cursor = PredictCursor(s_View, cursorFrom, s_View.CursorUntil, cursorStart, controller->GetKeyAccelSeconds(), moveScale, msPerUpdate, settle);
		s_HasCursor = true;
	}

	// The landing zone moves sideways as GameActivity::Update moves it. Its height stays the simulation's, as finding the ground casts a ray, which writes SceneMan's last ray hit that scripts can read.
	if (start.ViewState == ViewState::LandingZoneSelect && s_View.ViewState == ViewState::LandingZoneSelect) {
		s_LandingZone = activity->GetLandingZone(player);
		const Scene::Area& landingZoneArea = activity->GetLZArea(team);
		for (const PredictedControls& controls: s_View.Controls) {
			// shortcut: a gamepad's stick moves it by MOVE_LEFT/RIGHT's 8, as the pending input has no stick values; a stick only part of the way over moves it less in the simulation.
			if (!controls.MouseMovement.IsZero()) {
				s_LandingZone.m_X += controls.MouseMovement.m_X;
			} else if (controls.MoveRight) {
				s_LandingZone.m_X += 8;
			} else if (controls.MoveLeft) {
				s_LandingZone.m_X -= 8;
			}
			if (!landingZoneArea.HasNoArea()) {
				landingZoneArea.MovePointInsideX(s_LandingZone.m_X, 0);
			}
			g_SceneMan.ForceBounds(s_LandingZone);
		}
		s_HasLandingZone = true;
	}

	// Follow the switches to the actor the view will be on.
	const Actor* viewedActor = controlledActor;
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
			case PredictedView::Switch::Marked:
				if (const Actor* marked = GetDrawnMarkedActor(player)) {
					viewedActor = marked;
				}
				break;
			default:
				break;
		}
	}
	// The view goes where GameActivity::Update will scroll it: to the actor after a switch or after leaving a cursor view, outside the pre-game; to the cursor while it leads the view; and along with the landing zone.
	// The simulation's pointers can outlive their actors for a while, so only one still in MovableMan is looked at.
	Vector scrollTarget = g_CameraMan.GetScrollTarget(screen);
	if (s_View.FromUpdate >= 0 && s_View.ViewState == ViewState::Normal && !start.PreGame && viewedActor && g_MovableMan.IsActor(viewedActor)) {
		s_CameraShift = g_SceneMan.ShortestDistance(scrollTarget, viewedActor->GetViewPoint(), wraps);
	} else if (s_HasCursor && (s_View.ViewState == ViewState::Observe || s_View.ViewState == ViewState::ActorSelect || s_View.ViewState == ViewState::AIGoToPoint)) {
		s_CameraShift = g_SceneMan.ShortestDistance(scrollTarget, s_Cursor, wraps);
	} else if (s_HasLandingZone) {
		s_CameraShift = g_SceneMan.ShortestDistance(activity->GetLandingZone(player), s_LandingZone, wraps);
	}
	s_CameraScreen = s_CameraShift.IsZero() ? -1 : screen;
}

Activity::ViewState InstantInput::GetDrawnViewState(int player, Activity::ViewState simViewState) {
	return NetLockstep::IsActive() && player == s_Player ? s_View.ViewState : simViewState;
}

Vector InstantInput::GetDrawnCursor(int player, const Vector& simCursor) {
	return NetLockstep::IsActive() && player == s_Player && s_HasCursor ? s_Cursor : simCursor;
}

Vector InstantInput::GetDrawnLandingZone(int player, const Vector& simLandingZone) {
	return NetLockstep::IsActive() && player == s_Player && s_HasLandingZone ? s_LandingZone : simLandingZone;
}

const Actor* InstantInput::GetDrawnMarkedActor(int player) {
	const Activity* activity = g_ActivityMan.GetActivity();
	if (!NetLockstep::IsActive() || player != s_Player || !s_HasCursor || !activity) {
		return nullptr;
	}
	// The same search as GameActivity::Update's for the marked actor, at the drawn cursor.
	Vector markedDistance;
	return g_MovableMan.GetClosestTeamActor(activity->GetTeamOfPlayer(player), player, s_Cursor, g_SceneMan.GetSceneWidth(), markedDistance, true);
}

const char* InstantInput::GetDrawnScreenText(int player) {
	if (!NetLockstep::IsActive() || player != s_Player || s_View.ViewState == s_SimViewState) {
		return nullptr;
	}
	const char* text = GameActivity::GetViewStateScreenText(s_View.ViewState);
	return text ? text : "";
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

	auto expectCursor = [&allPassed](const std::string& name, const Vector& cursor, const Vector& expected) {
		if (!(cursor - expected).MagnitudeIsLessThan(1e-4F)) {
			std::cerr << std::format("Instant input case {}: expected the cursor at {:.4f} {:.4f}, got {:.4f} {:.4f}.", name, expected.m_X, expected.m_Y, cursor.m_X, cursor.m_Y) << std::endl;
			allPassed = false;
		}
	};
	auto inScene = [](Vector&) {};
	SwitchStart mouseGoingTo = goingTo;
	mouseGoingTo.MouseControlled = true;
	updates = updatesOf(2);
	updates[0].MouseMotion = Vector(3, 4);
	updates[1].MouseMotion = Vector(1, 1);
	PredictedView mouseMoved = PredictView(updates, mouseGoingTo, msPerUpdate);
	expectCursor("cursor-mouse", PredictCursor(mouseMoved, 0, -1, Vector(), 0, 1.0F, msPerUpdate, inScene), Vector(4, 5));
	expectCursor("cursor-observe", PredictCursor(mouseMoved, 0, -1, Vector(), 0, 1.2F, msPerUpdate, inScene), Vector(4.8F, 6));

	// Pressing restarts the key acceleration, which then grows by an update's time: 10 × 0.25, then 10 × (0.25 + 6/60).
	updates = updatesOf(2);
	updates[0].Pressed[InputElements::INPUT_L_RIGHT] = updates[0].Held[InputElements::INPUT_L_RIGHT] = updates[1].Held[InputElements::INPUT_L_RIGHT] = true;
	expectCursor("cursor-digital", PredictCursor(PredictView(updates, goingTo, msPerUpdate), 0, -1, Vector(), 0, 1.0F, msPerUpdate, inScene), Vector(6, 0));

	updates = updatesOf(1);
	updates[0].MouseMotion = Vector(10, 0);
	auto wrapsAt1000 = [](Vector& cursor) { cursor.m_X = std::fmod(cursor.m_X + 1000.0F, 1000.0F); };
	expectCursor("cursor-wrap", PredictCursor(PredictView(updates, mouseGoingTo, msPerUpdate), 0, -1, Vector(995, 0), 0, 1.0F, msPerUpdate, wrapsAt1000), Vector(5, 0));

	return allPassed;
}
