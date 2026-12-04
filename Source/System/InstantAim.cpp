#include "InstantAim.h"

#include "ActivityMan.h"
#include "AHuman.h"
#include "Arm.h"
#include "ThrownDevice.h"
#include "UInputMan.h"

#include "Constants.h"
#include "NetLockstep.h"
#include "SceneMan.h"
#include "RTETools.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>

using namespace RTE;

int64_t InstantAim::s_KeptUniqueID = 0;
float InstantAim::s_KeptTurn = 0;
float InstantAim::s_LargestTurn = 0;
Vector InstantAim::s_CameraShift;
int InstantAim::s_CameraScreen = -1;
thread_local std::array<InstantAim::TurnedArm, 2> InstantAim::t_TurnedArms;

float InstantAim::GetTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float aimRange) {
	if (!instantAim.MagnitudeIsGreaterThan(0.1F)) {
		return 0;
	}
	float flipFactor = hFlipped ? -1.0F : 1.0F;
	Vector aim = instantAim;
	// The same nudge as AHuman::Update's, which keeps GetAbsRadAngle from mangling an aim straight up or down.
	if (aim.m_X == 0) {
		aim.m_X += 0.01F * flipFactor;
	}
	// AHuman::Update turns the actor around when the aim is behind it. Drawing can't, so the aim stops at the edge of the range until the simulation does.
	float aimAngle = NormalizeAngleBetweenNegativePIAndPI((hFlipped ? c_PI : 0) + aim.GetAbsRadAngle() * flipFactor);
	Clamp(aimAngle, aimRange, -aimRange);
	return (aimAngle - simAimAngle) * flipFactor;
}

bool InstantAim::CheckTurns() {
	struct Case {
		char name;
		bool hFlipped;
		float simAimAngle;
		Vector instantAim;
		float expected;
	};
	const Case cases[] = {
	    {'a', false, 0, Vector(1, -1), c_PI / 4},
	    {'b', true, 0, Vector(-1, -1), -c_PI / 4},
	    {'c', false, 0.5F, Vector(1, 0), -0.5F},
	    {'d', false, 0, Vector(-1, 1), -1.4F},
	    {'e', false, 0, Vector(-1, -1), 1.4F},
	    {'f', true, 0, Vector(1, 1), 1.4F},
	    {'g', false, 0, Vector(0.05F, 0), 0},
	    {'h', false, 0, Vector(0, -1), 1.4F},
	};
	bool allPassed = true;
	for (const Case& check: cases) {
		float turn = GetTurn(check.simAimAngle, check.instantAim, check.hFlipped, 1.4F);
		if (std::abs(turn - check.expected) > 1e-4F) {
			std::cerr << std::format("Instant aim case {}: expected {:.4f}, got {:.4f}.", check.name, check.expected, turn) << std::endl;
			allPassed = false;
		}
	}
	return allPassed;
}

void InstantAim::Prepare() {
	s_KeptUniqueID = 0;
	s_KeptTurn = 0;
	s_CameraShift.Reset();
	s_CameraScreen = -1;
	Activity* activity = g_ActivityMan.GetActivity();
	if (!NetLockstep::IsActive() || !activity) {
		return;
	}
	int player = NetLockstep::GetLocalPlayer();
	AHuman* actor = dynamic_cast<AHuman*>(activity->GetControlledActor(player));
	if (!actor) {
		return;
	}
	const Controller* controller = actor->GetController();
	const HeldDevice* heldDevice = actor->GetFGArm() ? actor->GetFGArm()->GetHeldDevice() : nullptr;
	// Only an aimed gun is drawn ahead. Throwing, the pie menu and reloading draw the arms in their own ways, which the simulation's aim goes with. Throwing is ruled out with the ThrownDevice, as only those are thrown.
	if (!controller->IsPlayerControlled() || controller->GetPlayer() != player || !(controller->IsMouseControlled() || controller->IsGamepadControlled()) || controller->IsState(PIE_MENU_ACTIVE) ||
	    actor->GetStatus() == Actor::INACTIVE || !heldDevice || dynamic_cast<const ThrownDevice*>(heldDevice) || heldDevice->IsReloading()) {
		return;
	}
	s_KeptUniqueID = actor->GetUniqueID();
	s_KeptTurn = GetTurn(actor->GetAimAngle(false), g_UInputMan.InstantAnalogAimValues(player), actor->IsHFlipped(), actor->GetAimRange());
	s_LargestTurn = std::max(s_LargestTurn, std::abs(s_KeptTurn));
	// The view looks ahead along the aim, so it turns with it. Not while the player is picking an actor or the like, when the view is elsewhere.
	if (s_KeptTurn != 0 && activity->GetViewState(player) == Activity::ViewState::Normal) {
		s_CameraShift = actor->GetAimSight().GetRadRotatedCopy(s_KeptTurn) - actor->GetAimSight();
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
    m_Set(false), m_Previous(t_TurnedArms) {
	float turn = active ? GetKeptTurn(actor.GetUniqueID()) : 0;
	if (turn == 0) {
		return;
	}
	m_Set = true;
	t_TurnedArms = {};
	const Arm* fgArm = actor.GetFGArm();
	if (fgArm) {
		t_TurnedArms[0] = {fgArm, fgArm->GetJointPos(), turn, fgArm->GetJointPos(), turn};
	}
	if (const Arm* bgArm = actor.GetBGArm()) {
		if (bgArm->GetHeldDevice()) {
			t_TurnedArms[1] = {bgArm, bgArm->GetJointPos(), turn, bgArm->GetJointPos(), turn};
		} else if (fgArm && fgArm->GetHeldDevice() && bgArm->GetHeldDeviceThisArmIsTryingToSupport() == fgArm->GetHeldDevice()) {
			// The back hand stays on the gun as it turns about the front shoulder, and the back arm points at where the hand went.
			Vector handOffset = g_SceneMan.ShortestDistance(fgArm->GetJointPos(), bgArm->GetHandPos(), g_SceneMan.SceneWrapsX());
			Vector fromBGJoint = g_SceneMan.ShortestDistance(bgArm->GetJointPos(), bgArm->GetHandPos(), g_SceneMan.SceneWrapsX());
			Vector turnedFromBGJoint = fromBGJoint + handOffset.GetRadRotatedCopy(turn) - handOffset;
			float armTurn = NormalizeAngleBetweenNegativePIAndPI(turnedFromBGJoint.GetAbsRadAngle() - fromBGJoint.GetAbsRadAngle());
			t_TurnedArms[1] = {bgArm, bgArm->GetJointPos(), armTurn, fgArm->GetJointPos(), turn};
		}
	}
}

InstantAim::Scope::~Scope() {
	if (m_Set) {
		t_TurnedArms = m_Previous;
	}
}

void InstantAim::Turn(const MovableObject* object, Vector& point, float* rotation) {
	if (!t_TurnedArms[0].arm && !t_TurnedArms[1].arm) {
		return;
	}
	for (const MovableObject* part = object; part; part = part->GetParent()) {
		for (const TurnedArm& turnedArm: t_TurnedArms) {
			if (turnedArm.arm && part == turnedArm.arm) {
				// Moved by how much the offset from the pivot turns, so that the point stays on its own side of a wrapping scene's seam.
				Vector offset = g_SceneMan.ShortestDistance(turnedArm.pivot, point, g_SceneMan.SceneWrapsX());
				point += offset.GetRadRotatedCopy(turnedArm.turn) - offset;
				if (rotation) {
					*rotation += turnedArm.turn;
				}
				return;
			}
		}
	}
}

void InstantAim::TurnHand(const Arm* arm, Vector& handPos) {
	for (const TurnedArm& turnedArm: t_TurnedArms) {
		if (turnedArm.arm && arm == turnedArm.arm) {
			Vector offset = g_SceneMan.ShortestDistance(turnedArm.handPivot, handPos, g_SceneMan.SceneWrapsX());
			handPos += offset.GetRadRotatedCopy(turnedArm.handTurn) - offset;
			return;
		}
	}
}
