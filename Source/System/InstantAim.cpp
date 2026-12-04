#include "InstantAim.h"

#include "ActivityMan.h"
#include "ACrab.h"
#include "AHuman.h"
#include "Arm.h"
#include "ThrownDevice.h"
#include "Turret.h"
#include "UInputMan.h"

#include "Constants.h"
#include "NetLockstep.h"
#include "InstantInput.h"
#include "SceneMan.h"
#include "RTETools.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>

using namespace RTE;

// The same as AHuman::Update's, inside which the aim is left as it was.
static constexpr float c_AimDeadZone = 0.1F;

int64_t InstantAim::s_KeptUniqueID = 0;
float InstantAim::s_KeptTurn = 0;
float InstantAim::s_KeptLookTurn = 0;
float InstantAim::s_LargestTurn = 0;
Vector InstantAim::s_CameraShift;
int InstantAim::s_CameraScreen = -1;
thread_local InstantAim::TurnedParts InstantAim::t_TurnedParts;

/// GetTurn's turns, with the aim angle kept between two limits.
static float GetTurnWithin(float simAimAngle, const Vector& instantAim, bool hFlipped, float upperLimit, float lowerLimit, float* lookTurn = nullptr) {
	if (lookTurn) {
		*lookTurn = 0;
	}
	if (!instantAim.MagnitudeIsGreaterThan(c_AimDeadZone)) {
		return 0;
	}
	float flipFactor = hFlipped ? -1.0F : 1.0F;
	Vector aim = instantAim;
	// The same nudge as AHuman::Update's, which keeps GetAbsRadAngle from mangling an aim straight up or down.
	if (aim.m_X == 0) {
		aim.m_X += 0.01F * flipFactor;
	}
	// AHuman::Update turns the actor around when the aim is behind it. Drawing can't, so an aim behind is worked out as it will be once the simulation has, mirrored to the front. Unlike stopping at an edge of the range, that doesn't flip between the top and the bottom when the aim is straight behind.
	bool turnsAround = aim.m_X * flipFactor < 0;
	if (turnsAround) {
		aim.m_X = -aim.m_X;
	}
	float aimAngle = (hFlipped ? c_PI : 0) + aim.GetAbsRadAngle() * flipFactor;
	Clamp(aimAngle, upperLimit, lowerLimit);
	float turn = (aimAngle - simAimAngle) * flipFactor;
	if (lookTurn) {
		*lookTurn = turn;
	}
	if (turnsAround) {
		// The gun is mirrored back, reaching behind from the side the actor still faces, so that it points the way it will once the actor has turned around. Drawn mirrored to the front, it would swing against the aim until then.
		float simScreenAngle = hFlipped ? c_PI - simAimAngle : simAimAngle;
		turn = NormalizeAngleBetweenNegativePIAndPI(c_PI - 2 * simScreenAngle - turn);
	}
	return turn;
}

float InstantAim::GetTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float aimRange, float* lookTurn) {
	return GetTurnWithin(simAimAngle, instantAim, hFlipped, aimRange, -aimRange, lookTurn);
}

float InstantAim::GetCrabTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float rotAngle, float aimRangeUpperLimit, float aimRangeLowerLimit) {
	float upperLimit = hFlipped ? aimRangeUpperLimit - rotAngle : aimRangeUpperLimit + rotAngle;
	float lowerLimit = hFlipped ? -aimRangeLowerLimit - rotAngle : -aimRangeLowerLimit + rotAngle;
	return GetTurnWithin(simAimAngle, instantAim, hFlipped, upperLimit, lowerLimit);
}

Vector InstantAim::GetHeadedAim(const Vector& simAim, const std::vector<Vector>& pendingAims) {
	for (auto pendingAim = pendingAims.rbegin(); pendingAim != pendingAims.rend(); ++pendingAim) {
		if (pendingAim->MagnitudeIsGreaterThan(c_AimDeadZone)) {
			return *pendingAim;
		}
	}
	return simAim;
}

bool InstantAim::CheckTurns() {
	struct Case {
		char name;
		bool hFlipped;
		float simAimAngle;
		Vector instantAim;
		float expected;
		float expectedLook;
	};
	const Case cases[] = {
	    {'a', false, 0, Vector(1, -1), c_PI / 4, c_PI / 4},
	    {'b', true, 0, Vector(-1, -1), -c_PI / 4, -c_PI / 4},
	    {'c', false, 0.5F, Vector(1, 0), -0.5F, -0.5F},
	    // Behind the actor, the gun is drawn reaching back to where it will point once the simulation turns the actor around, and the head looks as it will then, mirrored to the front.
	    {'d', false, 0, Vector(-1, 1), -3 * c_PI / 4, -c_PI / 4},
	    {'e', false, 0, Vector(-1, -1), 3 * c_PI / 4, c_PI / 4},
	    {'f', true, 0, Vector(1, 1), 3 * c_PI / 4, c_PI / 4},
	    {'u', false, 0.5F, Vector(-1, -1), 3 * c_PI / 4 - 0.5F, c_PI / 4 - 0.5F},
	    // Within the range it will have facing the other way.
	    {'v', false, 0, Vector(-0.1F, -1), c_PI - 1.4F, 1.4F},
	    {'g', false, 0, Vector(0.05F, 0), 0, 0},
	    {'h', false, 0, Vector(0, -1), 1.4F, 1.4F},
	    // A hand shaking about straight behind turns the gun half a turn one way or the other, which draws it the same, and keeps the head from flipping between looking up and down.
	    {'i', false, 0, Vector(-1, 0.01F), 0.01F - c_PI, -0.01F},
	    {'j', false, 0, Vector(-1, -0.01F), c_PI - 0.01F, 0.01F},
	};
	bool allPassed = true;
	for (const Case& check: cases) {
		float look = 0;
		float turn = GetTurn(check.simAimAngle, check.instantAim, check.hFlipped, 1.4F, &look);
		if (std::abs(turn - check.expected) > 1e-4F || std::abs(look - check.expectedLook) > 1e-4F) {
			std::cerr << std::format("Instant aim case {}: expected {:.4f} looking {:.4f}, got {:.4f} looking {:.4f}.", check.name, check.expected, check.expectedLook, turn, look) << std::endl;
			allPassed = false;
		}
	}
	struct CrabCase {
		char name;
		bool hFlipped;
		float rotAngle;
		Vector instantAim;
		float expected;
	};
	// Limits of 0.5 up and 0.3 down, from an aim straight ahead.
	const CrabCase crabCases[] = {
	    {'p', false, 0, Vector(1, -1), 0.5F},
	    // The body tilted up takes the lower limit up with it.
	    {'q', false, 0.2F, Vector(1, 1), -0.1F},
	    // Facing left, a body tilted the same way lowers the upper limit.
	    {'r', true, 0.2F, Vector(-1, -1), -0.3F},
	    {'s', false, 0.2F, Vector(1, -0.2F), std::atan(0.2F)},
	    // Behind, within the limits it has before turning around, which ACrab::PreControllerUpdate keeps for that update.
	    {'t', false, 0.2F, Vector(-1, -1), c_PI - 0.7F},
	};
	for (const CrabCase& check: crabCases) {
		float turn = GetCrabTurn(0, check.instantAim, check.hFlipped, check.rotAngle, 0.5F, 0.3F);
		if (std::abs(turn - check.expected) > 1e-4F) {
			std::cerr << std::format("Instant aim case {}: expected {:.4f}, got {:.4f}.", check.name, check.expected, turn) << std::endl;
			allPassed = false;
		}
	}
	struct HeadedCase {
		char name;
		std::vector<Vector> pendingAims;
		Vector expected;
	};
	const HeadedCase headedCases[] = {
	    {'k', {Vector(0, -1), Vector(0, 0)}, Vector(0, -1)},
	    {'l', {Vector(0, -1), Vector(0.05F, 0)}, Vector(0, -1)},
	    {'m', {}, Vector(1, 0)},
	    {'n', {Vector(0, -1), Vector(-1, 0)}, Vector(-1, 0)},
	    {'o', {Vector(0, 0)}, Vector(1, 0)},
	};
	for (const HeadedCase& check: headedCases) {
		Vector aim = GetHeadedAim(Vector(1, 0), check.pendingAims);
		if (!(aim - check.expected).MagnitudeIsLessThan(1e-4F)) {
			std::cerr << std::format("Instant aim case {}: expected {:.2f} {:.2f}, got {:.2f} {:.2f}.", check.name, check.expected.m_X, check.expected.m_Y, aim.m_X, aim.m_Y) << std::endl;
			allPassed = false;
		}
	}
	return allPassed;
}

void InstantAim::Prepare() {
	s_KeptUniqueID = 0;
	s_KeptTurn = 0;
	s_KeptLookTurn = 0;
	s_CameraShift.Reset();
	s_CameraScreen = -1;
	InstantInput::Prepare();
	Activity* activity = g_ActivityMan.GetActivity();
	// While a switch or a cursor view is pending, the view isn't on this actor's aim, and while its pie menu is drawn open, the menu has the aim input.
	if (!NetLockstep::IsActive() || !activity || InstantInput::IsPredictingSwitch() || InstantInput::GetPredictedView().ViewState != Activity::ViewState::Normal || InstantInput::IsPieMenuDrawnOpen()) {
		return;
	}
	int player = NetLockstep::GetLocalPlayer();
	Actor* actor = activity->GetControlledActor(player);
	const AHuman* human = dynamic_cast<AHuman*>(actor);
	const ACrab* crab = dynamic_cast<ACrab*>(actor);
	if (!human && !crab) {
		return;
	}
	const Controller* controller = actor->GetController();
	if (!controller->IsPlayerControlled() || controller->GetPlayer() != player || !(controller->IsMouseControlled() || controller->IsGamepadControlled()) || controller->IsState(PIE_MENU_ACTIVE) || actor->GetStatus() == Actor::INACTIVE) {
		return;
	}
	Vector instantAim = g_UInputMan.InstantAnalogAimValues(player);
	if (human) {
		const HeldDevice* heldDevice = human->GetFGArm() ? human->GetFGArm()->GetHeldDevice() : nullptr;
		// Only an aimed gun is drawn ahead. Throwing, the pie menu and reloading draw the arms in their own ways, which the simulation's aim goes with. Throwing is ruled out with the ThrownDevice, as only those are thrown.
		if (!heldDevice || dynamic_cast<const ThrownDevice*>(heldDevice) || heldDevice->IsReloading()) {
			return;
		}
		s_KeptTurn = GetTurn(human->GetAimAngle(false), instantAim, human->IsHFlipped(), human->GetAimRange(), &s_KeptLookTurn);
	} else {
		// A turret's guns follow its aim whatever they do, reloading included.
		if (!crab->GetTurret() || !crab->GetTurret()->IsAttached() || !crab->GetTurret()->HasMountedDevice()) {
			return;
		}
		s_KeptTurn = GetCrabTurn(crab->GetAimAngle(false), instantAim, crab->IsHFlipped(), crab->GetRotAngle(), crab->GetAimRangeUpperLimit(), crab->GetAimRangeLowerLimit());
	}
	s_KeptUniqueID = actor->GetUniqueID();
	s_LargestTurn = std::max(s_LargestTurn, std::abs(s_KeptTurn));
	// The view looks ahead along the aim, so it turns with it. Not while the player is picking an actor or the like, when the view is elsewhere.
	if (s_KeptTurn != 0 && activity->GetViewState(player) == Activity::ViewState::Normal) {
		const Vector& aimSight = human ? human->GetAimSight() : crab->GetAimSight();
		s_CameraShift = aimSight.GetRadRotatedCopy(s_KeptTurn) - aimSight;
		s_CameraScreen = activity->ScreenOfPlayer(player);
	}
}

Vector InstantAim::GetCameraShift(int screenId) {
	return NetLockstep::IsActive() && screenId == s_CameraScreen ? s_CameraShift : Vector();
}

float InstantAim::GetKeptTurn(int64_t uniqueID) {
	return NetLockstep::IsActive() && uniqueID == s_KeptUniqueID ? s_KeptTurn : 0;
}

float InstantAim::TakeLargestTurn() {
	float largestTurn = s_LargestTurn;
	s_LargestTurn = 0;
	return largestTurn;
}

InstantAim::Scope::Scope(const AHuman& actor, bool active) :
    m_Set(false), m_Previous(t_TurnedParts) {
	float turn = active ? GetKeptTurn(actor.GetUniqueID()) : 0;
	if (turn == 0) {
		return;
	}
	m_Set = true;
	t_TurnedParts = {};
	const Arm* fgArm = actor.GetFGArm();
	if (fgArm) {
		t_TurnedParts[0] = {fgArm, fgArm->GetJointPos(), turn, fgArm->GetJointPos(), turn};
	}
	if (const Arm* bgArm = actor.GetBGArm()) {
		if (bgArm->GetHeldDevice()) {
			t_TurnedParts[1] = {bgArm, bgArm->GetJointPos(), turn, bgArm->GetJointPos(), turn};
		} else if (fgArm && fgArm->GetHeldDevice() && bgArm->GetHeldDeviceThisArmIsTryingToSupport() == fgArm->GetHeldDevice()) {
			// The back hand stays on the gun as it turns about the front shoulder, and the back arm points at where the hand went.
			Vector handOffset = g_SceneMan.ShortestDistance(fgArm->GetJointPos(), bgArm->GetHandPos(), g_SceneMan.SceneWrapsX());
			Vector fromBGJoint = g_SceneMan.ShortestDistance(bgArm->GetJointPos(), bgArm->GetHandPos(), g_SceneMan.SceneWrapsX());
			Vector turnedFromBGJoint = fromBGJoint + handOffset.GetRadRotatedCopy(turn) - handOffset;
			float armTurn = NormalizeAngleBetweenNegativePIAndPI(turnedFromBGJoint.GetAbsRadAngle() - fromBGJoint.GetAbsRadAngle());
			t_TurnedParts[1] = {bgArm, bgArm->GetJointPos(), armTurn, fgArm->GetJointPos(), turn};
		}
	}
	// The head looks along part of the aim, as AHuman::Update turns it, only while the actor stands upright.
	if (const Attachable* head = actor.GetHead(); head && actor.GetStatus() == Actor::STABLE && std::abs(actor.GetRotAngle()) < c_HalfPI + c_QuarterPI) {
		t_TurnedParts[2] = {head, head->GetJointPos(), s_KeptLookTurn * actor.GetLookToAimRatio()};
	}
}

InstantAim::Scope::Scope(const ACrab& actor, bool active) :
    m_Set(false), m_Previous(t_TurnedParts) {
	float turn = active ? GetKeptTurn(actor.GetUniqueID()) : 0;
	const Turret* turret = actor.GetTurret();
	if (turn == 0 || !turret || !turret->IsAttached()) {
		return;
	}
	m_Set = true;
	t_TurnedParts = {};
	// Each gun turns about where it is mounted, as the turret aims it.
	const std::vector<HeldDevice*>& mountedDevices = turret->GetMountedDevices();
	for (size_t i = 0; i < std::min(mountedDevices.size(), t_TurnedParts.size()); ++i) {
		t_TurnedParts[i] = {mountedDevices[i], mountedDevices[i]->GetJointPos(), turn};
	}
}

InstantAim::Scope::~Scope() {
	if (m_Set) {
		t_TurnedParts = m_Previous;
	}
}

void InstantAim::Turn(const MovableObject* object, Vector& point, float* rotation) {
	if (std::none_of(t_TurnedParts.begin(), t_TurnedParts.end(), [](const TurnedPart& turnedPart) { return turnedPart.part; })) {
		return;
	}
	for (const MovableObject* part = object; part; part = part->GetParent()) {
		for (const TurnedPart& turnedPart: t_TurnedParts) {
			if (turnedPart.part && part == turnedPart.part) {
				// Moved by how much the offset from the pivot turns, so that the point stays on its own side of a wrapping scene's seam.
				Vector offset = g_SceneMan.ShortestDistance(turnedPart.pivot, point, g_SceneMan.SceneWrapsX());
				point += offset.GetRadRotatedCopy(turnedPart.turn) - offset;
				if (rotation) {
					*rotation += turnedPart.turn;
				}
				return;
			}
		}
	}
}

void InstantAim::TurnHand(const Arm* arm, Vector& handPos) {
	for (const TurnedPart& turnedPart: t_TurnedParts) {
		if (turnedPart.part && arm == turnedPart.part) {
			Vector offset = g_SceneMan.ShortestDistance(turnedPart.handPivot, handPos, g_SceneMan.SceneWrapsX());
			handPos += offset.GetRadRotatedCopy(turnedPart.handTurn) - offset;
			return;
		}
	}
}
