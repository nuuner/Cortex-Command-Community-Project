#pragma once

#include "Singleton.h"

#include <algorithm>
#include <deque>
#include <chrono>
#include <string>

#define g_TimerMan TimerMan::Instance()

namespace RTE {

	/// Tallies where a stretch of the game's time went, for a line in the log: how many sim updates there were and how long they took apart from waiting for another machine, and how long frames took to draw and to show.
	class SpeedStats {

	public:
		/// Notes a sim update.
		/// @param workMS How long it took apart from waiting for another machine's input, in milliseconds.
		void NoteSimUpdate(double workMS);

		/// Notes a drawn frame.
		/// @param drawMS How long drawing it took, in milliseconds.
		/// @param showMS How long putting it on the screen took, which includes waiting for the display, in milliseconds.
		void NoteFrame(double drawMS, double showMS);

		/// Forgets everything noted, and starts the stretch over.
		/// @param nowMS The time now, in milliseconds on a steady clock.
		void Restart(double nowMS);

		/// Describes the stretch since the last Take or Restart, and starts a new one.
		/// @param nowMS The time now, in milliseconds on the clock Restart was given.
		/// @param deltaTimeMS How much simulation time a sim update is, in milliseconds.
		/// @param catchUpCostMS The update cost that the clock limits catching up by, in milliseconds.
		/// @return The description, as "Speed: 60 updates in 1000 ms (100% of real time), …".
		std::string Take(double nowMS, double deltaTimeMS, double catchUpCostMS);

		/// Checks the description against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool Check();

	private:
		double m_StartMS = 0.0; //!< When the stretch started.
		int m_Updates = 0; //!< How many sim updates there were in the stretch.
		double m_WorkMS = 0.0; //!< How long they took in all, apart from waiting.
		double m_MostWorkMS = 0.0; //!< How long the longest of them took, apart from waiting.
		int m_Frames = 0; //!< How many frames were drawn in the stretch.
		double m_DrawMS = 0.0; //!< How long drawing them took in all.
		double m_ShowMS = 0.0; //!< How long showing them took in all.
	};

	/// The centralized singleton manager of all Timers and overall timekeeping in RTE.
	/// Uses QueryPerformanceCounter for sub-ms resolution timers and the model described in http://www.gaffer.org/game-physics/fix-your-timestep.
	class TimerMan : public Singleton<TimerMan> {

	public:
#pragma region Creation
		/// Constructor method used to instantiate a TimerMan object in system memory. Initialize() should be called before using this object.
		TimerMan() {
			Clear();
			Initialize();
		};

		/// Makes the TimerMan object ready for use.
		void Initialize();
#pragma endregion

#pragma region Destruction
		/// Destroys and resets (through Clear()) the TimerMan object.
		void Destroy() { Clear(); }
#pragma endregion

#pragma region Getters and Setters
		/// Gets the current time stamp in microseconds unrelated to TimerMan updates. Can be used to measure time intervals during a single frame update.
		/// @return Current time stamp in microseconds.
		long long GetAbsoluteTime() const;

		/// Sets the sim to be paused, ie no real time ticks will be transferred to the sim accumulator while this is set to true.
		/// This also clears the accumulator, to avoid the case where the sim may update while paused when behind schedule.
		/// @param pause Whether the sim should be paused or not.
		void PauseSim(bool pause = false) {
			m_SimPaused = pause;
			if (pause)
				m_SimAccumulator = 0.0F;
		}

		/// Tells whether there is enough sim time accumulated to do at least one physics update.
		/// @return Whether there is enough sim time to do a physics update.
		bool TimeForSimUpdate() const { return m_SimAccumulator >= m_DeltaTime; }

		/// Tells whether the current simulation update will be drawn in a frame. Use this to check if it is necessary to draw purely graphical things during the sim update.
		/// @return Whether this is the last sim update before a frame with its results will appear.
		bool DrawnSimUpdate() const { return m_DrawnSimUpdate; }

		/// Tells how many sim updates have been performed since the last one that ended up being a drawn frame.
		/// If negative, it means no sim updates have happened, and a same frame will be drawn again.
		/// @return The number of pure sim updates that have happened since the last drawn.
		int SimUpdatesSinceDrawn() const { return m_SimUpdatesSinceDrawn; }

		/// Gets the simulation speed over real time.
		/// @return The value of the simulation speed over real time.
		float GetSimSpeed() const { return m_SimSpeed; }

		/// Gets a time scale factor which will be used to speed up or slow down the progress of the simulation time in relation to the real world time.
		/// @return A factor between the real world time, and the simulation time.
		float GetTimeScale() const { return m_TimeScale; }

		/// Sets a time scale factor which will be used to speed up or slow down the progress of the simulation time in relation to the real world time.
		/// @param timeScale A factor between the real world time, and the simulation time. A value of 2.0 means simulation runs twice as fast as normal.
		void SetTimeScale(float timeScale = 1.0F) { m_TimeScale = timeScale; }

		/// Gets the cap of the amount of seconds which can be transferred from the real time to the simulated time in one update.
		/// @return A float describing the current cap in seconds.
		float GetRealToSimCap() const;

		/// Gets the number of ticks per second (the resolution of the timer).
		/// @return The number of ticks per second.
		long long GetTicksPerSecond() const { return m_TicksPerSecond; }

		/// Gets a current global real time measured in ticks from the start of the simulation up to the last Update of this TimerMan. Use TickFrequency to determine how many ticks go in a second.
		/// @return The number of ticks passed since the simulation started.
		long long GetRealTickCount() const { return m_RealTimeTicks; }

		/// Gets a current global simulation time measured in ticks from the start of the simulation up to the last Update of this TimerMan. Use TickFrequency to determine how many ticks go in a second.
		/// @return The number of ticks passed since the simulation started.
		long long GetSimTickCount() const { return m_SimTimeTicks; }

		/// Gets a current global simulation time, measured in sim updates, from the start of the simulation up to the last Update of this TimerMan.
		/// @return The number of simulation updates that have occurred since the simulation started.
		long long GetSimUpdateCount() const { return m_SimUpdateCount; }

		/// Gets a current global simulation time measured in ms ticks from the start of the simulation up to the last UpdateSim of this TimerMan.
		/// @return The number of ms passed since the simulation started.
		long long GetSimTimeMS() const { return static_cast<long long>((static_cast<float>(m_SimTimeTicks) / static_cast<float>(m_TicksPerSecond)) * 0.001F); }

		/// Gets the current number of ticks that the simulation should be updating with.
		/// @return The current fixed delta time that the simulation should be updating with, in ticks.
		long long GetDeltaTimeTicks() const { return m_DeltaTime; }

		/// Sets the number of ticks that a simulation update delta time should take.
		/// @param newDelta The new delta time in ticks.
		void SetDeltaTimeTicks(int newDelta) {
			m_DeltaTime = newDelta;
			m_DeltaTimeS = static_cast<float>(m_DeltaTime) / static_cast<float>(m_TicksPerSecond);
		}

		/// Gets the current fixed delta time of the simulation updates, in ms.
		/// @return The current fixed delta time that the simulation should be updating with, in ms.
		float GetDeltaTimeMS() const { return m_DeltaTimeS * 1000; }

		/// Gets the current fixed delta time of the simulation updates, in seconds.
		/// @return The current fixed delta time that the simulation should be updating with, in seconds.
		float GetDeltaTimeSecs() const { return m_DeltaTimeS; }

		/// Gets the current fixed delta time of AI updates, in seconds.
		/// @return The current fixed delta time of AI updates, in seconds.
		float GetAIDeltaTimeSecs() const;

		/// Gets the current fixed delta time of AI updates, in ms.
		/// @return The current fixed delta time of AI updates, in ms.
		float GetAIDeltaTimeMS() const { return GetAIDeltaTimeSecs() * 1000; };

		/// Sets the number of seconds that a simulation update delta time should take.
		/// @param newDelta The new delta time in seconds.
		void SetDeltaTimeSecs(float newDelta) {
			m_DeltaTimeS = newDelta;
			m_DeltaTime = static_cast<long long>(m_DeltaTimeS * static_cast<float>(m_TicksPerSecond));
		}
#pragma endregion

#pragma region Concrete Methods
		/// Resets the measured real and simulation times to 0.
		void ResetTime();

		/// Notes how long a simulation update took apart from waiting for another machine's input, which says whether a lockstep game has the time to make up a long frame.
		/// @param workMS How long the update took, in milliseconds.
		void NoteSimUpdateWork(double workMS) {
			m_SimUpdateWorkMS += 0.1 * (std::clamp(workMS, 0.0, 2.0 * GetDeltaTimeMS()) - m_SimUpdateWorkMS);
			m_SpeedStats.NoteSimUpdate(workMS);
		}

		/// Gets the tally of where the game's time went since the last speed line, for noting frames in.
		/// @return The tally.
		SpeedStats& GetSpeedStats() { return m_SpeedStats; }

		/// Describes where the game's time went since the last speed line, or since the game started, and starts the tally over.
		/// @return The description, as SpeedStats::Take gives it.
		std::string TakeSpeedStats();

		/// Updates the simulation time to represent the current amount of simulation time passed from the start of the simulation up to the last update.
		void UpdateSim();

		/// Lets the time of a simulation update pass without the simulation time moving on, for when the simulation stands still while its updates are still being counted off.
		void SkipSimUpdate() {
			if (TimeForSimUpdate()) {
				m_SimAccumulator -= m_DeltaTime;
			}
			m_DrawnSimUpdate = !TimeForSimUpdate();
		}

		/// Updates the real time ticks based on the actual clock time and adds it to the accumulator which the simulation ticks will draw from in whole DeltaTime-sized chunks.
		void Update();
#pragma endregion

#pragma region Network Handling
		/// Gets the duration the thread should be put to sleep. This is used when ServerSimSleepWhenIdle is true to put the thread to sleep if the sim frame is finished faster than it usually should.
		/// @return The duration the thread should be put to sleep.
		long long GetTimeToSleep() const { return (m_DeltaTime - m_SimAccumulator) / 2; };
#pragma endregion

	protected:
		std::chrono::steady_clock::time_point m_StartTime; //!< The point in real time when the simulation (re)started.
		long long m_TicksPerSecond; //!< The frequency of ticks each second, ie the resolution of the timer.
		long long m_RealTimeTicks; //!< The number of microseconds of real time counted so far, as the Timers see it. This is the wall time, except while input is recorded or played back, when it moves with the simulation instead.
		long long m_WallTimeTicks; //!< The number of actual microseconds counted so far, which paces the simulation.
		long long m_SimTimeTicks; //!< The number of simulation time ticks counted so far.
		long long m_SimUpdateCount; //!< The number of whole simulation updates have been made since reset.
		SpeedStats m_SpeedStats; //!< Where the game's time went since the last speed line.
		double m_SimUpdateWorkMS; //!< A running average of how long simulation updates take apart from waiting for another machine's input, in milliseconds.
		long long m_SimAccumulator; //!< Simulation time accumulator keeps track of how much actual time has passed and is chunked into whole DeltaTime:s upon UpdateSim.

		long long m_DeltaTime; //!< The fixed delta time chunk of the simulation update.
		float m_DeltaTimeS; //!< The simulation update step size, in seconds.
		std::deque<float> m_DeltaBuffer; //!< Buffer for measuring the most recent real time differences, used for averaging out the readings.

		int m_SimUpdatesSinceDrawn; //!< How many sim updates have been done since the last drawn one.
		bool m_DrawnSimUpdate; //!< Tells whether the current simulation update will be drawn in a frame.

		float m_SimSpeed; //!< The simulation speed over real time.
		float m_TimeScale; //!< The relationship between the real world actual time and the simulation time. A value of 2.0 means simulation runs twice as fast as normal, as perceived by a player.

		bool m_SimPaused; //!< Simulation paused; no real time ticks will go to the sim accumulator.

	private:
		/// Clears all the member variables of this TimerMan, effectively resetting the members of this abstraction level only.
		void Clear();

		/// Gets the time now for the speed tally, in milliseconds on a steady clock.
		static double GetSpeedStatsNowMS();

		// Disallow the use of some implicit methods.
		TimerMan(const TimerMan& reference) = delete;
		TimerMan& operator=(const TimerMan& rhs) = delete;
	};
} // namespace RTE
