#include "TimerMan.h"

#include "Constants.h"
#include "PerformanceMan.h"
#include "SettingsMan.h"
#include "System.h"
#include "InputRecorder.h"
#include "NetLockstep.h"

#include <algorithm>
#include <limits>

using namespace RTE;

void TimerMan::Clear() {
	m_StartTime = std::chrono::steady_clock::now();
	m_TicksPerSecond = 1000000;
	m_RealTimeTicks = 0;
	m_WallTimeTicks = 0;
	m_SimTimeTicks = 0;
	m_SimUpdateCount = 0;
	m_SimAccumulator = 0;
	m_SimUpdateWorkMS = 0.0;
	m_DeltaTime = 0;
	m_DeltaTimeS = 0.0F;
	m_DeltaBuffer.clear();
	m_SimUpdatesSinceDrawn = -1;
	m_DrawnSimUpdate = false;
	m_SimSpeed = 1.0F;
	m_TimeScale = 1.0F;
	m_SimPaused = false;
}

void TimerMan::Initialize() {
	// Get the frequency of ticks/s for this machine
	m_TicksPerSecond = 1000000;

	ResetTime();
	if (m_DeltaTimeS <= 0) {
		SetDeltaTimeSecs(c_DefaultDeltaTimeS);
	}
}

long long TimerMan::GetAbsoluteTime() const {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float TimerMan::GetRealToSimCap() const {
	return c_RealToSimCap;
}

float TimerMan::GetAIDeltaTimeSecs() const {
	return m_DeltaTimeS * static_cast<float>(g_SettingsMan.GetAIUpdateInterval());
}

void TimerMan::ResetTime() {
	m_StartTime = std::chrono::steady_clock::now();

	m_RealTimeTicks = 0;
	m_WallTimeTicks = 0;
	m_SimAccumulator = 0;
	m_SimTimeTicks = 0;
	m_SimUpdateCount = 0;
	m_SimUpdatesSinceDrawn = -1;
	m_DrawnSimUpdate = false;
	m_TimeScale = 1.0F;
}

void TimerMan::UpdateSim() {
	if (TimeForSimUpdate()) {
		// Transfer ticks from the accumulator to the sim time ticks.
		m_SimAccumulator -= m_DeltaTime;
		m_SimTimeTicks += m_DeltaTime;

		// The simulation reads real time in places, so real time can't be up to the machine when the simulation has to play out the same on every run.
		if (InputRecorder::IsActive()) {
			m_RealTimeTicks += m_DeltaTime;
		}

		++m_SimUpdateCount;
		++m_SimUpdatesSinceDrawn;

		// If after deducting the DeltaTime from the accumulator, there is not enough time for another DeltaTime, then flag this as the last sim update before the frame is drawn.
		m_DrawnSimUpdate = !TimeForSimUpdate();
	} else {
		m_DrawnSimUpdate = true;
	}
}

void TimerMan::Update() {
	long long prevTime = m_WallTimeTicks;
	if (System::IsInHeadlessMode() && !System::IsInRealTimeMode()) {
		// With nothing being presented there's no point in waiting on real time, so act as if exactly one sim update's worth of it passes between each update.
		m_WallTimeTicks += m_DeltaTime;
	} else {
		m_WallTimeTicks = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - m_StartTime).count();
	}
	// shortcut: real time stands still in the menus while input is recorded or played back, since it only moves with the simulation then. Give the menus the wall time once pausing has to work.
	if (!InputRecorder::IsActive()) {
		m_RealTimeTicks = m_WallTimeTicks;
	}

	long long timeIncrease = m_WallTimeTicks - prevTime;
	RTEAssert(timeIncrease > 0, "It seems your CPU is giving bad timing data to the game, this is known to happen on some multi-core processors. This may be fixed by downloading the latest CPU drivers from AMD or Intel.");
	double lockstepWaitedS = NetLockstep::TakeWaitedSeconds();
	// A machine whose updates take most of a frame can't make up anything, and trying would have it run several updates every frame, at a few frames a second.
	bool makeUpLongFrames = NetLockstep::IsPlaying() && m_SimUpdateWorkMS < 0.5 * GetDeltaTimeMS();
	if (makeUpLongFrames) {
		// A lockstep machine that dropped the time of a long frame would fall behind the other one for good, and the other one would then wait for its input all game. The time spent waiting for the other one's input is what keeps the two in step, so that isn't made up.
		timeIncrease = std::clamp(timeIncrease - static_cast<long long>(lockstepWaitedS * m_TicksPerSecond), 0LL, static_cast<long long>(c_LockstepRealToSimCap * m_TicksPerSecond));
	} else {
		// Cap timeIncrease if too long (as when the app went out of focus), to c_RealToSimCap.
		timeIncrease = std::min(timeIncrease, static_cast<long long>(c_RealToSimCap * m_TicksPerSecond));
	}

	// If not paused, add the new time difference to the sim accumulator
	if (!m_SimPaused) {
		m_SimAccumulator += static_cast<long long>(static_cast<float>(timeIncrease) * m_TimeScale);
	}

	float maxPossibleSimSpeed = GetDeltaTimeMS() / std::max(g_PerformanceMan.GetMSPSUAverage(), std::numeric_limits<float>::epsilon());

	// Make sure we don't get runaway behind schedule
	long long maxAccumulator = m_DeltaTime + static_cast<long long>(m_DeltaTime * maxPossibleSimSpeed);
	if (makeUpLongFrames) {
		// maxPossibleSimSpeed goes by the time between updates, which in real time lets only one update be made up.
		maxAccumulator = std::max(maxAccumulator, static_cast<long long>(c_LockstepRealToSimCap * m_TicksPerSecond));
	}
	m_SimAccumulator = std::min(m_SimAccumulator, maxAccumulator);

	RTEAssert(m_SimAccumulator >= 0, "Negative sim time accumulator?!");

	// Reset the counter since the last drawn update. Set it negative since we're counting full pure sim updates and this will be incremented to 0 on next SimUpdate.
	if (m_DrawnSimUpdate) {
		m_SimUpdatesSinceDrawn = -1;
	}

	m_SimSpeed = std::min(maxPossibleSimSpeed, GetTimeScale());
}
