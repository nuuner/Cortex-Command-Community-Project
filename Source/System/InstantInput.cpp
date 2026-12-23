#include "InstantInput.h"

#include "ActivityMan.h"
#include "Actor.h"
#include "BuyMenuGUI.h"
#include "CameraMan.h"
#include "GameActivity.h"
#include "InventoryMenuGUI.h"
#include "MovableMan.h"
#include "NetLockstep.h"
#include "PieMenu.h"
#include "PieQuadrant.h"
#include "PieSlice.h"
#include "UInputMan.h"
#include "SceneMan.h"
#include "TimerMan.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>
#include <optional>
#include <string>

using namespace RTE;

int InstantInput::s_Player = -1;
Activity::ViewState InstantInput::s_SimViewState = Activity::ViewState::Normal;
PredictedView InstantInput::s_View;
bool InstantInput::s_HasCursor = false;
Vector InstantInput::s_Cursor;
std::optional<Vector> InstantInput::s_GUIMouse;
bool InstantInput::s_HasLandingZone = false;
Vector InstantInput::s_LandingZone;
Vector InstantInput::s_CameraShift;
int InstantInput::s_CameraScreen = -1;
int InstantInput::s_Screen = -1;
int64_t InstantInput::s_PieActorID = 0;
long long InstantInput::s_PieOpenUpdate = -1;
long long InstantInput::s_PieCloseUpdate = -1;
PieMenu* InstantInput::s_PieCopy = nullptr;
std::vector<std::tuple<const PieSlice*, bool, std::string>> InstantInput::s_PieCopySource;
bool InstantInput::s_PieOverride = false;
const PieMenu* InstantInput::s_PieDrawn = nullptr;
bool InstantInput::s_PieDrawnOpen = false;
long long InstantInput::s_CarouselUpdate = -1;
bool InstantInput::s_CarouselDrawnOpen = false;
float InstantInput::s_CarouselProgress = 0;
int64_t InstantInput::s_DrawnMarkedID = 0;
bool InstantInput::s_HideSimRings = false;
PieMenu* InstantInput::s_RingCopy = nullptr;
int64_t InstantInput::s_RingCopyActorID = 0;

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
			view.CursorEntered = true;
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

PredictedPieMenu InstantInput::PredictPieMenu(const std::vector<PendingInputUpdate>& updates, const PieMenuStart& start, double msPerUpdate, const std::function<PieDigitalStep(int subMenuOf, int hoveredSlice, Directions pressed)>& digitalStep) {
	PredictedPieMenu pie;
	pie.Open = start.Open;
	pie.OpenUpdate = start.OpenUpdate;
	pie.HoveredSlice = start.HoveredSlice;
	pie.CursorVisible = start.CursorVisible;
	pie.CursorAngle = start.CursorAngle;
	pie.SubMenuOf = start.SubMenuOf;
	pie.SubHoveredSlice = start.SubHoveredSlice;
	pie.SubCursorVisible = start.SubCursorVisible;
	pie.SubCursorAngle = start.SubCursorAngle;
	pie.CarouselOpen = start.CarouselOpen;
	pie.CarouselUpdate = start.CarouselUpdate;
	Vector mouseAim = start.MouseAim;
	// PieMenu's timers, which only real time moves.
	double hoverLimitMS = start.HoveredSlice >= 0 ? (start.MouseControlled ? 50 : 500) : 100;
	double msSinceHoverInput = 0;
	double msSinceHoverOpenReset = start.SubMenuHoverOpenElapsedMS;
	double subHoverLimitMS = start.SubHoverLimitMS;
	double msSinceSubHoverInput = start.SubHoverElapsedMS;
	// Whether the menu is still opening. Its end restarts the hover-open timer.
	auto isOpening = [&pie, msPerUpdate](long long simUpdate) {
		return pie.Open && !PieMenu::GetAnimationRadius(static_cast<double>(simUpdate - pie.OpenUpdate) * msPerUpdate, false, 1).second;
	};
	bool opening = isOpening(start.FirstUpdate - 1);
	// What GameActivity::Update reads of the last update: the actor's controller, and whether the menu had a sub-menu open.
	bool wasActive = start.Open;
	bool wasSubMenuOpen = start.Open && start.SubMenuOf >= 0;

	auto midAngle = [](const std::vector<std::pair<float, int>>& slices, float rotAngle, int slice) {
		return rotAngle + slices[slice].first + static_cast<float>(slices[slice].second) * PieQuadrant::c_PieSliceSlotSize / 2.0F;
	};
	auto subMenuOf = [&start](int slice) {
		return slice >= 0 && slice < static_cast<int>(start.SubMenus.size()) && start.SubMenus[slice].Exists ? &start.SubMenus[slice] : nullptr;
	};
	// The open sub-menu's SetEnabled(false), which also lifts the analog cursor's angle limits.
	auto closeSubMenu = [&pie]() {
		pie.SubMenuOf = -1;
		pie.SubHoveredSlice = -1;
		pie.SubCursorVisible = false;
	};
	// PieMenu::SetHoveredPieSlice, without its sounds. A change closes the sub-menu.
	auto setHovered = [&](int slice, bool moveCursorToSlice) {
		if (slice == pie.HoveredSlice) {
			return;
		}
		closeSubMenu();
		pie.HoveredSlice = slice;
		msSinceHoverOpenReset = 0;
		if (slice < 0) {
			pie.CursorVisible = false;
		} else if (moveCursorToSlice) {
			pie.CursorVisible = true;
			pie.CursorAngle = midAngle(start.Slices, start.RotAngle, slice);
		}
	};
	// The same for the open sub-menu.
	auto setSubHovered = [&](int slice, bool moveCursorToSlice) {
		if (slice == pie.SubHoveredSlice) {
			return;
		}
		pie.SubHoveredSlice = slice;
		if (slice < 0) {
			pie.SubCursorVisible = false;
		} else if (moveCursorToSlice) {
			pie.SubCursorVisible = true;
			pie.SubCursorAngle = midAngle(start.SubMenus[pie.SubMenuOf].Slices, start.SubMenus[pie.SubMenuOf].RotAngle, slice);
		}
	};
	// PieMenu::SetEnabled(false) and PrepareAnalogCursorForEnableOrDisable.
	auto close = [&](long long simUpdate) {
		pie.Open = false;
		pie.CloseUpdate = simUpdate;
		mouseAim.Reset();
		hoverLimitMS = 100;
		msSinceHoverInput = 0;
		setHovered(-1, false);
		closeSubMenu();
	};
	// UpdateSliceActivation's opening of a sub-menu, whose PrepareAnalogCursorForEnableOrDisable points a moved mouse at it.
	auto openSubMenu = [&](int slice, bool analogActive) {
		const PieSubMenuLayout& subMenu = start.SubMenus[slice];
		if (start.MouseControlled && analogActive && !mouseAim.IsZero()) {
			float towards = subMenu.RotAngle + c_DirectionsToRadiansMap.at(subMenu.Direction);
			mouseAim.SetAbsRadAngle(towards);
			mouseAim.SetMagnitude(0.75F * start.MouseTrapRadius);
		}
		pie.SubMenuOf = slice;
		pie.SubHoveredSlice = -1;
		pie.SubCursorVisible = false;
		setSubHovered(subMenu.MiddleSlice, true);
		subHoverLimitMS = 2000;
		msSinceSubHoverInput = 0;
	};
	// Controller::UpdatePlayerAnalogInput's analog cursor, which an open sub-menu keeps within its quadrant.
	auto analogCursor = [&](int updateIndex) {
		Vector cursor = start.MouseControlled ? mouseAim / start.MouseTrapRadius : (updateIndex < static_cast<int>(start.StickAims.size()) ? start.StickAims[updateIndex] : Vector());
		if (const PieSubMenuLayout* subMenu = subMenuOf(pie.SubMenuOf)) {
			float towards = subMenu->RotAngle + c_DirectionsToRadiansMap.at(subMenu->Direction);
			float halfRange = c_QuarterPI - PieQuadrant::c_PieSliceSlotSize / 2.0F;
			cursor.SetAbsRadAngle(ClampAngle(cursor.GetAbsRadAngle(), towards - halfRange, towards + halfRange));
		}
		return cursor;
	};
	auto isPressed = [](const PendingInputUpdate& update, ControlState controlState) {
		switch (controlState) {
			case ControlState::PRESS_UP:
				return update.Pressed[InputElements::INPUT_L_UP] || update.Pressed[InputElements::INPUT_AIM_UP];
			case ControlState::PRESS_DOWN:
				return update.Pressed[InputElements::INPUT_L_DOWN] || update.Pressed[InputElements::INPUT_AIM_DOWN];
			case ControlState::PRESS_LEFT:
				return update.Pressed[InputElements::INPUT_L_LEFT] || update.Pressed[InputElements::INPUT_AIM_LEFT];
			case ControlState::PRESS_RIGHT:
				return update.Pressed[InputElements::INPUT_L_RIGHT] || update.Pressed[InputElements::INPUT_AIM_RIGHT];
			default:
				return false;
		}
	};
	// The first direction pressed, in the order HandleDigitalInput goes through them.
	auto firstPressed = [&isPressed](const PendingInputUpdate& update) {
		for (const auto& [controlState, direction]: PieMenu::c_ControlStateDirections) {
			if (isPressed(update, controlState)) {
				return std::optional<Directions>(direction);
			}
		}
		return std::optional<Directions>();
	};
	auto isDirectionPressed = [&isPressed](const PendingInputUpdate& update, Directions pressed) {
		for (const auto& [controlState, direction]: PieMenu::c_ControlStateDirections) {
			if (direction == pressed && isPressed(update, controlState)) {
				return true;
			}
		}
		return false;
	};

	for (int updateIndex = 0; updateIndex < static_cast<int>(updates.size()); ++updateIndex) {
		const PendingInputUpdate& update = updates[updateIndex];
		long long simUpdate = start.FirstUpdate + updateIndex;
		// UInputMan moves the mouse's analog aim by every update's motion, before anything reads it.
		if (start.MouseControlled) {
			mouseAim += update.MouseMotion * 3;
			mouseAim.CapMagnitude(start.MouseTrapRadius);
		}
		msSinceHoverInput += msPerUpdate;
		msSinceHoverOpenReset += msPerUpdate;
		msSinceSubHoverInput += msPerUpdate;
		bool analogActive = update.Held[InputElements::INPUT_PIEMENU_ANALOG] || update.Released[InputElements::INPUT_PIEMENU_ANALOG];
		bool digitalActive = update.Held[InputElements::INPUT_PIEMENU_DIGITAL] || update.Released[InputElements::INPUT_PIEMENU_DIGITAL];
		bool active = analogActive || digitalActive;
		bool pressPrimary = start.MouseControlled ? update.MousePressed[MouseButtons::MOUSE_LEFT] : update.Pressed[InputElements::INPUT_FIRE];

		// GameActivity::Update runs before the actors. It opens the carousel by the actor's controller and menu as the last update left them, and closes it by the player's controller now.
		if (wasActive || !active) {
			bool carouselOpen = wasActive && !wasSubMenuOpen;
			if (carouselOpen != pie.CarouselOpen) {
				pie.CarouselOpen = carouselOpen;
				pie.CarouselUpdate = simUpdate;
			}
		}

		// PieMenu::Update's input handling, which only an open menu does.
		bool reopen = false;
		if (pie.Open) {
			bool anyInput = false;
			bool skipInput = false;
			if (const PieSubMenuLayout* subMenu = subMenuOf(pie.SubMenuOf)) {
				// The menu holds its hover, with the cursor hidden, while the sub-menu's Update has the input.
				pie.CursorVisible = false;
				pie.CursorAngle = midAngle(start.Slices, start.RotAngle, pie.SubMenuOf);
				msSinceHoverInput = 0;
				bool subMenuCloses = false;
				if (analogActive) {
					Vector cursor = analogCursor(updateIndex);
					if (cursor.MagnitudeIsGreaterThan(0.5F)) {
						pie.SubCursorVisible = true;
						pie.SubCursorAngle = NormalizeAngleBetween0And2PI(cursor.GetAbsRadAngle());
						setSubHovered(PieMenu::FindSliceIndexAtAngle(subMenu->Slices, subMenu->RotAngle, pie.SubCursorAngle), false);
						subHoverLimitMS = start.MouseControlled ? 50 : 500;
						msSinceSubHoverInput = 0;
					} else if (msSinceSubHoverInput > subHoverLimitMS) {
						subMenuCloses = true;
					}
				} else if (digitalActive) {
					if (std::optional<Directions> pressed = firstPressed(update)) {
						PieDigitalStep step = digitalStep(pie.SubMenuOf, pie.SubHoveredSlice, *pressed);
						if (step.Disable) {
							subMenuCloses = true;
						} else if (!step.Ignored) {
							setSubHovered(step.HoveredSlice, step.MoveCursorToSlice);
							if (step.CursorToEmptyQuadrant) {
								pie.SubCursorVisible = true;
								pie.SubCursorAngle = step.CursorAngle;
							}
						}
						subHoverLimitMS = 2000;
						msSinceSubHoverInput = 0;
					}
				}
				if (subMenuCloses) {
					Directions direction = subMenu->Direction;
					closeSubMenu();
					msSinceHoverOpenReset = 0;
					hoverLimitMS = 2000;
					// The analog cursor, or going back out the way it came with the keyboard, leaves the menu's hover too, and the menu skips its input this update.
					if (analogActive || isDirectionPressed(update, PieMenu::c_OppositeDirections.at(direction))) {
						setHovered(-1, false);
						skipInput = true;
					}
				}
			}
			if (pie.SubMenuOf < 0 && !skipInput) {
				if (analogActive) {
					Vector cursor = analogCursor(updateIndex);
					if (cursor.MagnitudeIsGreaterThan(0.5F)) {
						pie.CursorVisible = true;
						pie.CursorAngle = NormalizeAngleBetween0And2PI(cursor.GetAbsRadAngle());
						setHovered(PieMenu::FindSliceIndexAtAngle(start.Slices, start.RotAngle, pie.CursorAngle), false);
						hoverLimitMS = start.MouseControlled ? 50 : 500;
						anyInput = true;
					}
				} else if (digitalActive) {
					if (std::optional<Directions> pressed = firstPressed(update)) {
						PieDigitalStep step = digitalStep(-1, pie.HoveredSlice, *pressed);
						if (step.Disable) {
							// The button is still held, so the end of the update opens it again.
							close(simUpdate);
							reopen = true;
						} else if (!step.Ignored) {
							setHovered(step.HoveredSlice, step.MoveCursorToSlice);
							if (step.CursorToEmptyQuadrant) {
								pie.CursorVisible = true;
								pie.CursorAngle = step.CursorAngle;
							}
						}
						hoverLimitMS = 2000;
						anyInput = true;
					}
				}
			}
			if (anyInput) {
				msSinceHoverInput = 0;
			}

			// PieMenu::UpdateSliceActivation: a press on a slice with a sub-menu opens it, as does hovering it long enough.
			if (pie.Open && pie.HoveredSlice >= 0 && pie.SubMenuOf < 0) {
				if (pressPrimary) {
					msSinceHoverInput = 0;
				}
				const PieSubMenuLayout* hoveredSubMenu = subMenuOf(pie.HoveredSlice);
				if (hoveredSubMenu && ((pressPrimary && hoveredSubMenu->SliceEnabled) || msSinceHoverOpenReset > start.SubMenuHoverOpenDelayMS)) {
					openSubMenu(pie.HoveredSlice, analogActive);
				}
			}
		}

		// The end of PieMenu::Update: SetEnabled with PIE_MENU_ACTIVE, then the hover timer, then the opening animation.
		if (active && (!pie.Open || reopen)) {
			pie.Open = true;
			pie.OpenUpdate = simUpdate;
			pie.CloseUpdate = -1;
			mouseAim.Reset();
			opening = true;
		} else if (!active && pie.Open) {
			close(simUpdate);
		}
		if (msSinceHoverInput > hoverLimitMS) {
			setHovered(-1, false);
		}
		if (opening && !isOpening(simUpdate)) {
			opening = false;
			msSinceHoverOpenReset = 0;
		}
		wasActive = active;
		wasSubMenuOpen = pie.Open && pie.SubMenuOf >= 0;
	}
	return pie;
}

std::optional<Vector> InstantInput::PredictGUIMouse(const std::vector<PendingInputUpdate>& updates, float mouseResMultiplier) {
	for (auto update = updates.rbegin(); update != updates.rend(); ++update) {
		if (update->MousePosition) {
			return Vector(static_cast<float>(static_cast<int>(update->MousePosition->GetX() / mouseResMultiplier)), static_cast<float>(static_cast<int>(update->MousePosition->GetY() / mouseResMultiplier)));
		}
	}
	return std::nullopt;
}

bool InstantInput::PieMenuTakesInput(Controller::InputMode inputMode, bool disabled) {
	return inputMode == Controller::CIM_PLAYER && !disabled;
}

void InstantInput::Prepare() {
	s_Player = -1;
	s_SimViewState = Activity::ViewState::Normal;
	s_View = PredictedView();
	s_HasCursor = false;
	s_Cursor.Reset();
	s_GUIMouse.reset();
	s_HasLandingZone = false;
	s_LandingZone.Reset();
	s_CameraShift.Reset();
	s_CameraScreen = -1;
	s_Screen = -1;
	s_PieOverride = false;
	s_PieDrawn = nullptr;
	s_PieDrawnOpen = false;
	s_CarouselDrawnOpen = false;
	s_CarouselProgress = 0;
	s_DrawnMarkedID = 0;
	s_HideSimRings = false;
	GameActivity* activity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
	if (!NetLockstep::IsParticipating(NetLockstep::GetLocalPlayer()) || !activity) {
		ForgetPieMenu();
		ForgetRing();
		return;
	}
	int player = NetLockstep::GetLocalPlayer();
	int team = activity->GetTeamOfPlayer(player);
	const Controller* controller = activity->GetPlayerController(player);
	// GameActivity::Update leaves the view alone while editing.
	if (!controller || team == Activity::Teams::NoTeam || activity->GetActivityState() == Activity::ActivityState::Editing) {
		ForgetPieMenu();
		ForgetRing();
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
	std::vector<PendingInputUpdate> updates = PendingInput::ReadLocal();
	s_View = PredictView(updates, start, msPerUpdate);
	s_Player = player;
	s_GUIMouse = PredictGUIMouse(updates, g_UInputMan.GetMouseResMultiplier());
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
	} else if (s_View.CursorFrom == 0 && !s_View.CursorEntered && start.ViewState != ViewState::LandingZoneSelect) {
		cursorFrom = 0;
		if (start.ViewState == ViewState::UnitSelectCircle && controlledActor) {
			// shortcut: kept within 350 of the actor by the shortest distance, not by GameActivity's own seam rule, which differs only across a wrapping seam.
			Vector actorPos = controlledActor->GetPos();
			settle = [actorPos, wraps](Vector& cursor) {
				cursor = actorPos + g_SceneMan.ShortestDistance(actorPos, cursor, wraps).CapMagnitude(350.0F);
				g_SceneMan.ForceBounds(cursor);
			};
		}
	} else if (s_View.CursorEntered && controlledActor) {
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
	s_Screen = screen;
	PreparePieMenus(activity, player, controlledActor, updates, msPerUpdate);
}

void InstantInput::PreparePieMenus(const GameActivity* activity, int player, const Actor* controlledActor, const std::vector<PendingInputUpdate>& updates, double msPerUpdate) {
	using ViewState = Activity::ViewState;

	// While picking an actor, the ring goes on the actor under the drawn cursor. The simulation's rings are hidden elsewhere, and until it marks that actor, a copy of its menu frozen as GameActivity::Update freezes it stands in.
	if (s_View.ViewState == ViewState::ActorSelect || s_SimViewState == ViewState::ActorSelect) {
		s_HideSimRings = s_SimViewState == ViewState::ActorSelect;
		const Actor* marked = s_View.ViewState == ViewState::ActorSelect ? GetDrawnMarkedActor(player) : nullptr;
		if (marked && marked->GetPieMenu()) {
			s_DrawnMarkedID = marked->GetUniqueID();
			// shortcut: the stand-in is frozen at 30 even where the simulation would wobble it, far from the cursor; it only shows until the simulation marks the actor.
			if (marked->GetPieMenu()->IsInNormalAnimationMode() && s_RingCopyActorID != s_DrawnMarkedID) {
				ForgetRing();
				PieSlice::DrawingCopyScope copyScope;
				s_RingCopy = dynamic_cast<PieMenu*>(marked->GetPieMenu()->Clone());
				s_RingCopyActorID = s_DrawnMarkedID;
				s_RingCopy->PoseForDrawing(30, false, nullptr, false, 0);
			}
		}
	}
	if (s_DrawnMarkedID == 0) {
		ForgetRing();
	}

	// The local player's actor's own menu. GameActivity::Update only prepares it for opening in a normal view, a switch takes the input elsewhere, and so do a Lua lock and the buy menu.
	// shortcut: the input mode is taken as it is now for all of the pending input; when the buy menu closes within it, the menu opens at the delay.
	PieMenu* menu = controlledActor ? controlledActor->GetPieMenu() : nullptr;
	if (!menu || s_SimViewState != ViewState::Normal || s_View.ViewState != ViewState::Normal || !s_View.Switches.empty() || !menu->IsInNormalAnimationMode() || !PieMenuTakesInput(menu->GetController()->GetInputMode(), menu->GetController()->IsDisabled())) {
		ForgetPieMenu();
		return;
	}
	if (controlledActor->GetUniqueID() != s_PieActorID) {
		ForgetPieMenu();
		s_PieActorID = controlledActor->GetUniqueID();
	}
	bool menuOpen = menu->IsEnabled();
	bool anyPieInput = std::any_of(updates.begin(), updates.end(), [](const PendingInputUpdate& update) {
		return update.Held[InputElements::INPUT_PIEMENU_ANALOG] || update.Released[InputElements::INPUT_PIEMENU_ANALOG] || update.Held[InputElements::INPUT_PIEMENU_DIGITAL] || update.Released[InputElements::INPUT_PIEMENU_DIGITAL];
	});
	if (!menuOpen && !anyPieInput && s_PieCloseUpdate < 0) {
		ForgetPieMenu();
		s_PieActorID = controlledActor->GetUniqueID();
		return;
	}
	// An opening the prediction didn't see is drawn as the simulation has it until it is over.
	if (menuOpen && s_PieOpenUpdate < 0 && menu->IsEnabling()) {
		return;
	}

	// The copy, made again whenever the menu changes, as the listeners keep changing it while it's open. It gets what the activity and the actor add on opening, but scripts' WhilePieMenuOpen functions aren't run on it.
	std::vector<std::tuple<const PieSlice*, bool, std::string>> source;
	for (const PieSlice* pieSlice: menu->GetPieSlices()) {
		source.emplace_back(pieSlice, pieSlice->IsEnabled(), pieSlice->GetDescription());
	}
	if (!s_PieCopy || source != s_PieCopySource) {
		delete s_PieCopy;
		PieSlice::DrawingCopyScope copyScope;
		s_PieCopy = dynamic_cast<PieMenu*>(menu->Clone());
		activity->PreparePieMenuForOpening(player, *s_PieCopy);
		controlledActor->SetPieSlicesForOpenMenu(*s_PieCopy);
		s_PieCopy->PrepareSubPieMenusForDrawing();
		s_PieCopySource = std::move(source);
	}
	// The menu follows its actor every update, and the copy follows the menu.
	s_PieCopy->SetPos(menu->GetPos());
	const std::vector<PieSlice*>& copySlices = s_PieCopy->GetPieSlices();

	PieMenuStart start;
	start.Open = menuOpen;
	start.FirstUpdate = NetLockstep::GetSimUpdate() + 1;
	// Long enough ago to be fully open, for an opening the prediction didn't see.
	start.OpenUpdate = menuOpen ? (s_PieOpenUpdate >= 0 ? s_PieOpenUpdate : start.FirstUpdate - 1000) : -1;
	start.MouseControlled = menu->GetController()->IsMouseControlled();
	start.MouseTrapRadius = g_UInputMan.GetMouseTrapRadius();
	start.MouseAim = g_UInputMan.AnalogAimValues(player) * start.MouseTrapRadius;
	if (!start.MouseControlled) {
		start.StickAims = g_UInputMan.PendingAnalogAimValues(player);
	}
	for (const PieSlice* pieSlice: copySlices) {
		start.Slices.emplace_back(pieSlice->GetStartAngle(), pieSlice->GetSlotCount());
	}
	start.RotAngle = s_PieCopy->GetRotAngle();
	start.SubMenus.resize(copySlices.size());
	for (size_t sliceIndex = 0; sliceIndex < copySlices.size(); ++sliceIndex) {
		const PieMenu* subMenu = copySlices[sliceIndex]->GetSubPieMenu();
		if (!subMenu || subMenu->GetDirectionIfSubPieMenu() == Directions::None) {
			continue;
		}
		PieSubMenuLayout& layout = start.SubMenus[sliceIndex];
		layout.Exists = true;
		layout.SliceEnabled = copySlices[sliceIndex]->IsEnabled();
		const std::vector<PieSlice*>& subSlices = subMenu->GetPieSlices();
		for (const PieSlice* subSlice: subSlices) {
			layout.Slices.emplace_back(subSlice->GetStartAngle(), subSlice->GetSlotCount());
		}
		layout.RotAngle = subMenu->GetRotAngle();
		layout.Direction = subMenu->GetDirectionIfSubPieMenu();
		auto middle = std::find(subSlices.begin(), subSlices.end(), subMenu->GetSubPieMenuMiddleSlice());
		layout.MiddleSlice = middle == subSlices.end() ? -1 : static_cast<int>(middle - subSlices.begin());
	}
	std::tie(start.SubMenuHoverOpenElapsedMS, start.SubMenuHoverOpenDelayMS) = menu->GetSubPieMenuHoverOpenTimes();
	// The carousel is open with the menu, and closed while a sub-menu is.
	start.CarouselOpen = menuOpen && !menu->HasSubPieMenuOpen();
	start.CarouselUpdate = s_CarouselUpdate >= 0 ? s_CarouselUpdate : start.FirstUpdate - 1000;
	if (menuOpen) {
		// The copy of an open menu has the same slices in the same order.
		const std::vector<PieSlice*>& menuSlices = menu->GetPieSlices();
		auto hovered = std::find(menuSlices.begin(), menuSlices.end(), menu->GetHoveredPieSlice());
		start.HoveredSlice = hovered != menuSlices.end() && menuSlices.size() == copySlices.size() ? static_cast<int>(hovered - menuSlices.begin()) : -1;
		start.CursorVisible = menu->IsCursorInVisiblePosition();
		start.CursorAngle = menu->GetCursorAngle();
		// The copy's sub-menus are copies of the menu's, or laid out the same way, so their slices are in the same order too.
		if (const PieMenu* subMenu = menu->GetActiveSubPieMenu(); subMenu && start.HoveredSlice >= 0) {
			start.SubMenuOf = start.HoveredSlice;
			const std::vector<PieSlice*>& subSlices = subMenu->GetPieSlices();
			auto subHovered = std::find(subSlices.begin(), subSlices.end(), subMenu->GetHoveredPieSlice());
			start.SubHoveredSlice = subHovered == subSlices.end() ? -1 : static_cast<int>(subHovered - subSlices.begin());
			start.SubCursorVisible = subMenu->IsCursorInVisiblePosition();
			start.SubCursorAngle = subMenu->GetCursorAngle();
			std::tie(start.SubHoverElapsedMS, start.SubHoverLimitMS) = subMenu->GetHoverTimes();
		}
	}
	auto subMenuOf = [&copySlices](int slice) {
		return slice >= 0 && slice < static_cast<int>(copySlices.size()) ? copySlices[slice]->GetSubPieMenu() : nullptr;
	};
	auto digitalStep = [&subMenuOf](int subMenuSlice, int hoveredSlice, Directions pressed) {
		const PieMenu* stepMenu = subMenuSlice >= 0 ? subMenuOf(subMenuSlice) : s_PieCopy;
		const std::vector<PieSlice*>& stepSlices = stepMenu->GetPieSlices();
		PieMenu::DigitalStep step = stepMenu->GetDigitalStep(hoveredSlice >= 0 && hoveredSlice < static_cast<int>(stepSlices.size()) ? stepSlices[hoveredSlice] : nullptr, pressed);
		auto stepHovered = std::find(stepSlices.begin(), stepSlices.end(), step.HoveredPieSlice);
		PieDigitalStep byIndex;
		byIndex.HoveredSlice = stepHovered == stepSlices.end() ? -1 : static_cast<int>(stepHovered - stepSlices.begin());
		byIndex.MoveCursorToSlice = step.MoveCursorToSlice;
		byIndex.CursorToEmptyQuadrant = step.CursorToEmptyQuadrant;
		byIndex.CursorAngle = step.CursorAngle;
		byIndex.Disable = step.Disable;
		byIndex.Ignored = step.PlayHoverDisabledSound;
		return byIndex;
	};
	PredictedPieMenu pie = PredictPieMenu(updates, start, msPerUpdate, digitalStep);

	// The animations count from their updates up to the newest pending one, which is the input being given now.
	long long now = start.FirstUpdate + static_cast<long long>(updates.size()) - 1;
	s_CarouselUpdate = pie.CarouselUpdate;
	s_CarouselDrawnOpen = pie.CarouselOpen;
	double carouselProgress = std::clamp(static_cast<double>(now - pie.CarouselUpdate) * msPerUpdate / static_cast<double>(InventoryMenuGUI::c_EnableDisableAnimationMS), 0.0, 1.0);
	s_CarouselProgress = static_cast<float>(pie.CarouselOpen ? carouselProgress : 1.0 - carouselProgress);
	if (pie.Open) {
		s_PieOpenUpdate = pie.OpenUpdate;
		s_PieCloseUpdate = -1;
		auto [radius, opened] = PieMenu::GetAnimationRadius(static_cast<double>(std::max(0LL, now - s_PieOpenUpdate)) * msPerUpdate, false, s_PieCopy->GetFullInnerRadius());
		const PieSlice* hovered = pie.HoveredSlice >= 0 && pie.HoveredSlice < static_cast<int>(copySlices.size()) ? copySlices[pie.HoveredSlice] : nullptr;
		s_PieCopy->PoseForDrawing(radius, opened, hovered, pie.CursorVisible, pie.CursorAngle);
		const PieMenu* openSubMenu = subMenuOf(pie.SubMenuOf);
		const std::vector<PieSlice*>* subSlices = openSubMenu ? &openSubMenu->GetPieSlices() : nullptr;
		const PieSlice* subHovered = subSlices && pie.SubHoveredSlice >= 0 && pie.SubHoveredSlice < static_cast<int>(subSlices->size()) ? (*subSlices)[pie.SubHoveredSlice] : nullptr;
		s_PieCopy->PoseSubPieMenuForDrawing(openSubMenu ? copySlices[pie.SubMenuOf] : nullptr, subHovered, pie.SubCursorVisible, pie.SubCursorAngle);
		s_PieOverride = true;
		s_PieDrawn = s_PieCopy;
		s_PieDrawnOpen = true;
		return;
	}
	if (pie.CloseUpdate >= 0) {
		s_PieCloseUpdate = pie.CloseUpdate;
	}
	if (s_PieCloseUpdate < 0) {
		// Nothing of this menu is drawn ahead: a press the simulation didn't open it for, or one still to come.
		ForgetPieMenu();
		s_PieActorID = controlledActor->GetUniqueID();
		return;
	}
	// The predicted closing plays once, and the simulation's own closing isn't drawn after it, nor its carousel's.
	auto [radius, closed] = PieMenu::GetAnimationRadius(static_cast<double>(std::max(0LL, now - s_PieCloseUpdate)) * msPerUpdate, true, s_PieCopy->GetFullInnerRadius());
	s_PieOverride = true;
	bool simCarouselClosed = !pie.CarouselOpen && static_cast<double>(start.FirstUpdate - 1 - pie.CarouselUpdate) * msPerUpdate > static_cast<double>(InventoryMenuGUI::c_EnableDisableAnimationMS);
	if (!closed) {
		s_PieCopy->PoseSubPieMenuForDrawing(nullptr, nullptr, false, 0);
		s_PieCopy->PoseForDrawing(radius, false, nullptr, false, 0);
		s_PieDrawn = s_PieCopy;
	} else if (!menu->IsVisible() && simCarouselClosed) {
		ForgetPieMenu();
		s_PieActorID = controlledActor->GetUniqueID();
		s_PieOverride = false;
	}
}

void InstantInput::ForgetGame() {
	ForgetPieMenu();
	ForgetRing();
}

void InstantInput::ForgetPieMenu() {
	delete s_PieCopy;
	s_PieCopy = nullptr;
	s_PieCopySource.clear();
	s_PieActorID = 0;
	s_PieOpenUpdate = -1;
	s_PieCloseUpdate = -1;
	s_PieOverride = false;
	s_PieDrawn = nullptr;
	s_PieDrawnOpen = false;
	s_CarouselUpdate = -1;
}

void InstantInput::ForgetRing() {
	delete s_RingCopy;
	s_RingCopy = nullptr;
	s_RingCopyActorID = 0;
}

const PieMenu* InstantInput::GetDrawnPieMenu(const Actor* actor, int screen) {
	PieMenu* ownMenu = actor->GetPieMenu();
	if (!NetLockstep::IsActive() || screen != s_Screen) {
		return ownMenu;
	}
	int64_t actorID = actor->GetUniqueID();
	if (s_PieOverride && actorID == s_PieActorID) {
		return s_PieDrawn;
	}
	if (s_DrawnMarkedID != 0 && actorID == s_DrawnMarkedID) {
		return s_RingCopy && s_RingCopyActorID == actorID && ownMenu->IsInNormalAnimationMode() ? s_RingCopy : ownMenu;
	}
	if (s_HideSimRings && !ownMenu->IsInNormalAnimationMode()) {
		return nullptr;
	}
	return ownMenu;
}

std::optional<float> InstantInput::GetCarouselAhead(int screen, bool simCarouselOpen) {
	if (!NetLockstep::IsActive() || screen != s_Screen || !s_PieOverride || (s_CarouselDrawnOpen && simCarouselOpen)) {
		return std::nullopt;
	}
	return s_CarouselProgress;
}

bool InstantInput::IsPieMenuDrawnOpen() {
	return NetLockstep::IsActive() && s_PieDrawnOpen;
}

Activity::ViewState InstantInput::GetDrawnViewState(int player, Activity::ViewState simViewState) {
	return NetLockstep::IsActive() && player == s_Player ? s_View.ViewState : simViewState;
}

Vector InstantInput::GetDrawnCursor(int player, const Vector& simCursor) {
	return NetLockstep::IsActive() && player == s_Player && s_HasCursor ? s_Cursor : simCursor;
}

bool InstantInput::GetDrawnGUIMouse(int player, Vector& position) {
	if (!NetLockstep::IsActive() || player != s_Player || !s_GUIMouse) {
		return false;
	}
	position = *s_GUIMouse;
	return true;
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
	// Entered in the first pending update, the cursor still starts at the actor, not where the simulation's was left.
	heldForAWhile.SelectHeldMS = 240;
	PredictedView enteredAtOnce = PredictView(updates, heldForAWhile, msPerUpdate);
	expect("select-hold-first-update", enteredAtOnce, ViewState::ActorSelect, 0, Switch::None, 0);
	if (!enteredAtOnce.CursorEntered) {
		std::cerr << "Instant input case select-hold-first-update: expected the cursor state to be entered, not kept." << std::endl;
		allPassed = false;
	}

	SwitchStart selecting;
	selecting.ViewState = ViewState::ActorSelect;
	selecting.MouseControlled = true;
	updates = updatesOf(2);
	updates[1].MousePressed[MouseButtons::MOUSE_LEFT] = true;
	expect("select-finish", PredictView(updates, selecting, msPerUpdate), ViewState::Normal, 1, Switch::Marked, 0, 1);
	if (PredictView(updates, selecting, msPerUpdate).CursorEntered) {
		std::cerr << "Instant input case select-finish: expected the cursor state to be kept from the simulation's, not entered." << std::endl;
		allPassed = false;
	}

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

	// Four PieSlices of one slot, starting at each quadrant.
	const float quadrant = PieQuadrant::c_PieSliceSlotSize * static_cast<float>(PieQuadrant::c_PieQuadrantSlotCount);
	const std::vector<std::pair<float, int>> fourSlices = {{0.0F, 1}, {quadrant, 1}, {2.0F * quadrant, 1}, {3.0F * quadrant, 1}};
	auto expectSlice = [&allPassed](const std::string& name, int index, int expected) {
		if (index != expected) {
			std::cerr << std::format("Instant input case {}: expected slice {}, got {}.", name, expected, index) << std::endl;
			allPassed = false;
		}
	};
	expectSlice("pie-slice-at-angle", PieMenu::FindSliceIndexAtAngle(fourSlices, 0.0F, 0.1F), 0);
	expectSlice("pie-slice-at-angle-behind", PieMenu::FindSliceIndexAtAngle(fourSlices, 0.0F, 2.0F * quadrant + 0.1F), 2);
	expectSlice("pie-slice-at-angle-rotated", PieMenu::FindSliceIndexAtAngle(fourSlices, quadrant, 0.1F), 3);
	expectSlice("pie-slice-at-angle-between", PieMenu::FindSliceIndexAtAngle(fourSlices, 0.0F, quadrant - 0.1F), -1);

	auto expectPie = [&allPassed](const std::string& name, const PredictedPieMenu& pie, bool open, long long openUpdate, long long closeUpdate, int hoveredSlice, bool cursorVisible, float cursorAngle = 0) {
		bool angleMatches = !cursorVisible || std::abs(pie.CursorAngle - cursorAngle) < 1e-4F;
		if (pie.Open != open || pie.OpenUpdate != openUpdate || pie.CloseUpdate != closeUpdate || pie.HoveredSlice != hoveredSlice || pie.CursorVisible != cursorVisible || !angleMatches) {
			std::cerr << std::format("Instant input case {}: expected open {}, from {} to {}, slice {}, cursor {} at {:.4f}; got {}, from {} to {}, slice {}, cursor {} at {:.4f}.", name,
			    open, openUpdate, closeUpdate, hoveredSlice, cursorVisible, cursorAngle, pie.Open, pie.OpenUpdate, pie.CloseUpdate, pie.HoveredSlice, pie.CursorVisible, pie.CursorAngle) << std::endl;
			allPassed = false;
		}
	};
	auto noDigitalSteps = [](int, int hoveredSlice, Directions) { PieDigitalStep step; step.HoveredSlice = hoveredSlice; step.Ignored = true; return step; };
	auto holdPieButton = [](std::vector<PendingInputUpdate>& updates, InputElements element, int from, int until) {
		updates[from].Pressed[element] = true;
		for (int updateIndex = from; updateIndex <= until; ++updateIndex) {
			updates[updateIndex].Held[element] = true;
		}
	};
	PieMenuStart mousePie;
	mousePie.FirstUpdate = 100;
	mousePie.MouseControlled = true;
	mousePie.Slices = fourSlices;

	updates = updatesOf(4);
	holdPieButton(updates, InputElements::INPUT_PIEMENU_ANALOG, 1, 3);
	expectPie("pie-open", PredictPieMenu(updates, mousePie, msPerUpdate, noDigitalSteps), true, 101, -1, -1, false);

	// Opening sets the mouse's analog aim to nothing after the press's own motion, so only the next update's (60, -10) × 3 counts: 0.51 of the trap radius, at 0.165 radians.
	updates = updatesOf(2);
	holdPieButton(updates, InputElements::INPUT_PIEMENU_ANALOG, 0, 1);
	updates[0].MouseMotion = Vector(0, -100);
	updates[1].MouseMotion = Vector(60, -10);
	expectPie("pie-hover-mouse", PredictPieMenu(updates, mousePie, msPerUpdate, noDigitalSteps), true, 100, -1, 0, true, std::atan2(10.0F, 60.0F));

	PieMenuStart stickPie = mousePie;
	stickPie.MouseControlled = false;
	stickPie.StickAims = {Vector(), Vector(-0.1F, -0.9F)};
	expectPie("pie-hover-stick", PredictPieMenu(updates, stickPie, msPerUpdate, noDigitalSteps), true, 100, -1, 1, true, std::atan2(0.9F, -0.1F));

	// The release still counts as open in its own update; the menu closes in the next.
	updates = updatesOf(4);
	holdPieButton(updates, InputElements::INPUT_PIEMENU_ANALOG, 0, 1);
	updates[2].Released[InputElements::INPUT_PIEMENU_ANALOG] = true;
	expectPie("pie-close", PredictPieMenu(updates, mousePie, msPerUpdate, noDigitalSteps), false, 100, 103, -1, false);

	PieMenuStart keyboardPie = mousePie;
	keyboardPie.MouseControlled = false;
	auto rightHoversFirst = [](int, int hoveredSlice, Directions pressed) {
		PieDigitalStep step;
		step.HoveredSlice = hoveredSlice;
		if (hoveredSlice < 0 && pressed == Directions::Right) {
			step.HoveredSlice = 0;
			step.MoveCursorToSlice = true;
		}
		return step;
	};
	updates = updatesOf(3);
	holdPieButton(updates, InputElements::INPUT_PIEMENU_DIGITAL, 0, 2);
	updates[2].Pressed[InputElements::INPUT_L_RIGHT] = updates[2].Held[InputElements::INPUT_L_RIGHT] = true;
	expectPie("pie-digital", PredictPieMenu(updates, keyboardPie, msPerUpdate, rightHoversFirst), true, 100, -1, 0, true, PieQuadrant::c_PieSliceSlotSize / 2.0F);

	// Two directions at once: every system has to go for the same one.
	updates[2].Pressed[InputElements::INPUT_L_UP] = updates[2].Held[InputElements::INPUT_L_UP] = true;
	expectPie("pie-hover-diagonal", PredictPieMenu(updates, keyboardPie, msPerUpdate, rightHoversFirst), true, 100, -1, 0, true, PieQuadrant::c_PieSliceSlotSize / 2.0F);

	PieMenuStart openPie = mousePie;
	openPie.Open = true;
	openPie.OpenUpdate = 90;
	openPie.HoveredSlice = 2;
	openPie.CursorVisible = true;
	openPie.CursorAngle = 2.0F * quadrant;
	openPie.MouseAim = Vector(20, 300);
	updates = updatesOf(2);
	updates[0].Held[InputElements::INPUT_PIEMENU_ANALOG] = updates[1].Held[InputElements::INPUT_PIEMENU_ANALOG] = true;
	expectPie("pie-already-open", PredictPieMenu(updates, openPie, msPerUpdate, noDigitalSteps), true, 90, -1, 3, true, NormalizeAngleBetween0And2PI(std::atan2(-300.0F, 20.0F)));

	// The mouse's hover lasts 50 ms without input past half the trap radius: the fourth update is 66 ms on.
	openPie.MouseAim = Vector(100, 0);
	updates = updatesOf(4);
	for (PendingInputUpdate& update: updates) {
		update.Held[InputElements::INPUT_PIEMENU_ANALOG] = true;
	}
	expectPie("pie-hover-timeout", PredictPieMenu(updates, openPie, msPerUpdate, noDigitalSteps), true, 90, -1, -1, false);

	// Slice 0 has a sub-menu of five one-slot slices opening to the right, unrotated, so its middle slice is centred on 0 and its cursor kept within two slots of 0.
	const float slot = PieQuadrant::c_PieSliceSlotSize;
	PieSubMenuLayout rightSubMenu;
	rightSubMenu.Exists = true;
	for (int sliceIndex = 0; sliceIndex < 5; ++sliceIndex) {
		rightSubMenu.Slices.emplace_back(NormalizeAngleBetween0And2PI((static_cast<float>(sliceIndex) - 2.5F) * slot), 1);
	}
	rightSubMenu.Direction = Directions::Right;
	rightSubMenu.MiddleSlice = 2;
	auto expectSub = [&allPassed](const std::string& name, const PredictedPieMenu& pie, int subMenuOf, int subHoveredSlice, int hoveredSlice, std::optional<float> subCursorAngle = std::nullopt) {
		bool angleMatches = !subCursorAngle || std::abs(NormalizeAngleBetween0And2PI(pie.SubCursorAngle - *subCursorAngle + c_PI) - c_PI) < 1e-4F;
		if (pie.SubMenuOf != subMenuOf || pie.SubHoveredSlice != subHoveredSlice || pie.HoveredSlice != hoveredSlice || !angleMatches) {
			std::cerr << std::format("Instant input case {}: expected sub-menu of {}, sub slice {} at {:.4f}, slice {}; got sub-menu of {}, sub slice {} at {:.4f}, slice {}.", name,
			    subMenuOf, subHoveredSlice, subCursorAngle.value_or(0), hoveredSlice, pie.SubMenuOf, pie.SubHoveredSlice, pie.SubCursorAngle, pie.HoveredSlice) << std::endl;
			allPassed = false;
		}
	};
	auto holdAnalog = [](int count) {
		std::vector<PendingInputUpdate> held(count);
		for (PendingInputUpdate& update: held) {
			update.Held[InputElements::INPUT_PIEMENU_ANALOG] = true;
		}
		return held;
	};
	PieMenuStart subPie = openPie;
	subPie.HoveredSlice = 0;
	subPie.CursorAngle = slot / 2.0F;
	subPie.MouseAim = Vector(300, 0);
	subPie.SubMenus = {rightSubMenu};

	// The hover-open timer is strict: 990 ms on, an update of 16.7 ms opens it, and 980 ms on doesn't.
	subPie.SubMenuHoverOpenElapsedMS = 990;
	expectSub("pie-sub-hover-open", PredictPieMenu(holdAnalog(1), subPie, msPerUpdate, noDigitalSteps), 0, 2, 0, 0.0F);
	subPie.SubMenuHoverOpenElapsedMS = 980;
	expectSub("pie-sub-not-yet", PredictPieMenu(holdAnalog(1), subPie, msPerUpdate, noDigitalSteps), -1, -1, 0);
	updates = holdAnalog(1);
	updates[0].MousePressed[MouseButtons::MOUSE_LEFT] = true;
	subPie.SubMenuHoverOpenElapsedMS = 0;
	expectSub("pie-sub-press", PredictPieMenu(updates, subPie, msPerUpdate, noDigitalSteps), 0, 2, 0);

	// Opening puts the mouse's aim at 0.75 of the trap radius towards the sub-menu, (262.5, 0), so the next update's (0, 30) × 3 leaves it at (262.5, 90): slice 1.
	subPie.MouseAim = Vector(300, -60);
	subPie.SubMenuHoverOpenElapsedMS = 990;
	updates = holdAnalog(2);
	updates[1].MouseMotion = Vector(0, 30);
	expectSub("pie-sub-open-aim", PredictPieMenu(updates, subPie, msPerUpdate, noDigitalSteps), 0, 1, 0, std::atan2(-90.0F, 262.5F));

	// With more than one mouse, as in lockstep, a sub-menu rotated by 0.5 points the mouse at 0.5 radians, in slice 2.
	PieMenuStart rotatedSubPie = subPie;
	rotatedSubPie.SubMenus[0].RotAngle = 0.5F;
	expectSub("pie-sub-open-aim-rotated", PredictPieMenu(holdAnalog(2), rotatedSubPie, msPerUpdate, noDigitalSteps), 0, 2, 0, 0.5F);

	PieMenuStart openSubPie = subPie;
	openSubPie.SubMenuOf = 0;
	openSubPie.SubHoveredSlice = 2;
	openSubPie.SubCursorVisible = true;
	openSubPie.SubHoverLimitMS = 50;
	openSubPie.MouseAim = Vector(300, -120);
	expectSub("pie-sub-follows", PredictPieMenu(holdAnalog(1), openSubPie, msPerUpdate, noDigitalSteps), 0, 3, 0, std::atan2(120.0F, 300.0F));
	openSubPie.MouseAim = Vector(0, -300);
	expectSub("pie-sub-clamped", PredictPieMenu(holdAnalog(1), openSubPie, msPerUpdate, noDigitalSteps), 0, 4, 0, 2.0F * slot);

	// The sub-menu closes once its hover timer runs out with the cursor near the middle, and the analog cursor clears the menu's own hover with it.
	openSubPie.MouseAim = Vector();
	openSubPie.SubHoverElapsedMS = 40;
	expectSub("pie-sub-timeout", PredictPieMenu(holdAnalog(1), openSubPie, msPerUpdate, noDigitalSteps), -1, -1, -1);

	// Pressing back the way it opened closes it with the keyboard, clearing the menu's hover too.
	PieMenuStart keyboardSubPie = openSubPie;
	keyboardSubPie.MouseControlled = false;
	auto leftLeavesSubMenu = [](int subMenuOf, int hoveredSlice, Directions pressed) {
		PieDigitalStep step;
		step.HoveredSlice = hoveredSlice;
		step.Disable = subMenuOf == 0 && pressed == Directions::Left;
		step.Ignored = !step.Disable;
		return step;
	};
	updates = updatesOf(1);
	updates[0].Held[InputElements::INPUT_PIEMENU_DIGITAL] = true;
	updates[0].Pressed[InputElements::INPUT_L_LEFT] = updates[0].Held[InputElements::INPUT_L_LEFT] = true;
	expectSub("pie-sub-digital-exit", PredictPieMenu(updates, keyboardSubPie, msPerUpdate, leftLeavesSubMenu), -1, -1, -1);

	// GameActivity::Update runs before the actors, so the carousel follows the menu an update late: it opens after the menu, and closes after a sub-menu opens.
	auto expectCarousel = [&allPassed](const std::string& name, const PredictedPieMenu& pie, bool open, long long update) {
		if (pie.CarouselOpen != open || pie.CarouselUpdate != update) {
			std::cerr << std::format("Instant input case {}: expected the carousel open {} from {}, got {} from {}.", name, open, update, pie.CarouselOpen, pie.CarouselUpdate) << std::endl;
			allPassed = false;
		}
	};
	expectCarousel("pie-carousel-open", PredictPieMenu(holdAnalog(3), mousePie, msPerUpdate, noDigitalSteps), true, 101);
	subPie.CarouselOpen = true;
	subPie.CarouselUpdate = 50;
	expectCarousel("pie-carousel-sub-menu", PredictPieMenu(holdAnalog(3), subPie, msPerUpdate, noDigitalSteps), false, 101);

	auto expectRadius = [&allPassed](const std::string& name, std::pair<int, bool> radius, int expectedRadius, bool expectedDone) {
		if (radius.first != expectedRadius || radius.second != expectedDone) {
			std::cerr << std::format("Instant input case {}: expected radius {} done {}, got {} done {}.", name, expectedRadius, expectedDone, radius.first, radius.second) << std::endl;
			allPassed = false;
		}
	};
	expectRadius("pie-radius-start", PieMenu::GetAnimationRadius(0, false, 60), 0, false);
	expectRadius("pie-radius-half", PieMenu::GetAnimationRadius(25, false, 60), 30, false);
	expectRadius("pie-radius-full-not-past", PieMenu::GetAnimationRadius(50, false, 60), 60, false);
	expectRadius("pie-radius-open", PieMenu::GetAnimationRadius(51, false, 60), 60, true);
	// Lerp gives 29.99 halfway down, which the simulation's cast truncates too.
	expectRadius("pie-radius-closing", PieMenu::GetAnimationRadius(25, true, 60), 29, false);
	expectRadius("pie-radius-closed", PieMenu::GetAnimationRadius(51, true, 60), 0, true);

	// A Controller can't be made this early, as its timers need TimerMan, so the gate takes what it reads from one.
	auto expectTakesInput = [&allPassed](const std::string& name, Controller::InputMode inputMode, bool disabled, bool expected) {
		if (PieMenuTakesInput(inputMode, disabled) != expected) {
			std::cerr << std::format("Instant input case {}: expected the pie menu {}to take the input.", name, expected ? "" : "not ") << std::endl;
			allPassed = false;
		}
	};
	expectTakesInput("pie-player", Controller::CIM_PLAYER, false, true);
	// A Lua lock or the buy menu hands the actor to the AI, which opens no menu from the player's input.
	expectTakesInput("pie-ai", Controller::CIM_AI, false, false);
	expectTakesInput("pie-disabled", Controller::CIM_PLAYER, true, false);

	// A game that ended while a closing or the carousel was still to play leaves nothing for the next one.
	s_PieActorID = 7;
	s_PieOpenUpdate = 90;
	s_PieCloseUpdate = 100;
	s_CarouselUpdate = 100;
	s_RingCopyActorID = 8;
	ForgetGame();
	if (s_PieActorID != 0 || s_PieOpenUpdate != -1 || s_PieCloseUpdate != -1 || s_CarouselUpdate != -1 || s_RingCopyActorID != 0) {
		std::cerr << "Instant input case forget-game: expected nothing kept from the last game." << std::endl;
		allPassed = false;
	}

	updates = updatesOf(3);
	updates[0].MousePosition = Vector(10, 20);
	updates[1].MousePosition = Vector(41, 61);
	std::optional<Vector> guiMouse = PredictGUIMouse(updates, 2.0F);
	expectCursor("gui-mouse-last", guiMouse.value_or(Vector(-1, -1)), Vector(20, 30));
	if (PredictGUIMouse(updatesOf(2), 1.0F)) {
		std::cerr << "Instant input case gui-mouse-unmoved: expected no menu cursor, got one." << std::endl;
		allPassed = false;
	}

	return allPassed;
}
