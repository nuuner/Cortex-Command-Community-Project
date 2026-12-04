#pragma once

#include "Vector.h"

#include <cstdint>

namespace RTE {

	/// In a lockstep game this machine's input is held back for a few updates, so the simulation's aim trails the mouse.
	/// This works out how far the local player's aim still has to turn, so that the drawing code can show their arms and gun at the aim they have given.
	/// Nothing here is read by the simulation, and the turn is only worked out on drawn updates, which headless runs never have.
	class InstantAim {

	public:
		/// Works out how far an AHuman's aim still has to turn to reach the aim the player has given, the way AHuman::Update turns analog aim into its aim angle.
		/// @param simAimAngle The simulation's aim angle, not adjusted for flipping.
		/// @param instantAim The analog aim the player has given, with y pointing down.
		/// @param hFlipped Whether the actor faces left.
		/// @param aimRange How far the actor's aim can go up or down.
		/// @return The turn in radians on screen, counter-clockwise being positive as with Vector::RadRotate. 0 when the instant aim is inside the dead zone.
		static float GetTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float aimRange);

		/// Checks GetTurn against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool CheckTurns();

		/// Works out and keeps the local player's turn, for this drawn update's drawing and every frame's until the next one.
		static void Prepare();

		/// Gets the kept turn for an actor.
		/// @param uniqueID The unique ID of the actor being drawn.
		/// @return The kept turn if it is the actor it was worked out for and lockstep is on, else 0.
		static float GetKeptTurn(int64_t uniqueID);

		/// Gets the largest turn kept since the last call, for the log.
		/// @return The largest absolute turn in radians.
		static float TakeLargestTurn();

	private:
		static int64_t s_KeptUniqueID; //!< The unique ID of the actor the kept turn was worked out for. Only the ID is kept, as the actor can be gone by the next frame.
		static float s_KeptTurn; //!< The turn worked out on the last drawn update.
		static float s_LargestTurn; //!< The largest absolute turn kept since TakeLargestTurn was last called.
	};
} // namespace RTE
