#pragma once

#include "Vector.h"

#include <array>
#include <cstdint>
#include <vector>

namespace RTE {

	class ACrab;
	class AHuman;
	class Arm;
	class MovableObject;

	/// In a lockstep game this machine's input is held back for a few updates, so the simulation's aim trails the mouse.
	/// This works out how far the local player's aim still has to turn, so that the drawing code can show their arms and gun at the aim they have given.
	/// Nothing here is read by the simulation, and the turn is only worked out on drawn updates, which headless runs never have.
	class InstantAim {

	private:
		/// A part a Scope has turned, and about what: an arm, or a gun on a turret.
		struct TurnedPart {
			const MovableObject* part = nullptr; //!< The part, compared with and never dereferenced.
			Vector pivot; //!< What the part and everything attached to it turn about.
			float turn = 0; //!< How far they turn.
			Vector handPivot; //!< What an arm's hand turns about. A back hand that holds up the front arm's gun goes with the gun.
			float handTurn = 0; //!< How far an arm's hand turns.
		};

		// shortcut: a turret's guns past the first four are drawn at the simulation's aim; no turret in Data has more than two.
		using TurnedParts = std::array<TurnedPart, 4>; //!< Two arms, or a turret's guns, with room to spare.

	public:
		/// Works out how far an AHuman's aim still has to turn to reach the aim the player has given, the way AHuman::Update turns analog aim into its aim angle.
		/// @param simAimAngle The simulation's aim angle, not adjusted for flipping.
		/// @param instantAim The analog aim the player has given, with y pointing down.
		/// @param hFlipped Whether the actor faces left.
		/// @param aimRange How far the actor's aim can go up or down.
		/// @param lookTurn Set to the turn for the head, which looks along the aim. That is the gun's, except while the actor is still to turn around, when it is the one the head will have once it has.
		/// @return The turn in radians on screen, counter-clockwise being positive as with Vector::RadRotate. 0 when the instant aim is inside the dead zone.
		static float GetTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float aimRange, float* lookTurn = nullptr);

		/// Works out how far an ACrab's aim still has to turn, the way ACrab::PreControllerUpdate turns analog aim into its aim angle: like an AHuman's, but within limits that turn with its body.
		/// @param simAimAngle The simulation's aim angle, not adjusted for flipping.
		/// @param instantAim The analog aim the player has given, with y pointing down.
		/// @param hFlipped Whether the actor faces left.
		/// @param rotAngle The actor's body rotation in radians.
		/// @param aimRangeUpperLimit How far the actor's aim can go up.
		/// @param aimRangeLowerLimit How far the actor's aim can go down, positive.
		/// @return The turn in radians on screen, as GetTurn's.
		static float GetCrabTurn(float simAimAngle, const Vector& instantAim, bool hFlipped, float rotAngle, float aimRangeUpperLimit, float aimRangeLowerLimit);

		/// Works out the analog aim the simulation is headed for. Like AHuman::Update, it keeps the last aim outside the dead zone, so that letting go of a stick doesn't take the drawn aim back.
		/// @param simAim The analog aim the simulation has now.
		/// @param pendingAims The analog aim after each simulation update that is yet to apply some of this machine's input, in order.
		/// @return The last of the pending aims outside the dead zone, or the simulation's when there is none.
		static Vector GetHeadedAim(const Vector& simAim, const std::vector<Vector>& pendingAims);

		/// Checks GetTurn and GetHeadedAim against cases worked out by hand, for -check-instant-aim.
		/// @return Whether all of them passed. Each failing one is printed to stderr.
		static bool CheckTurns();

		/// Works out and keeps the local player's turn, for this drawn update's drawing and every frame's until the next one.
		static void Prepare();

		/// Gets the kept turn for an actor.
		/// @param uniqueID The unique ID of the actor being drawn.
		/// @return The kept turn if it is the actor it was worked out for and lockstep is on, else 0.
		static float GetKeptTurn(int64_t uniqueID);

		/// Gets how far a screen's view is shifted to look ahead along the aim the player has given, rather than the simulation's.
		/// @param screenId The screen being drawn.
		/// @return The shift for the local player's screen in a lockstep game, else zero.
		static Vector GetCameraShift(int screenId);

		/// Gets the largest turn kept since the last call, for the log.
		/// @return The largest absolute turn in radians.
		static float TakeLargestTurn();

		/// While one of these is around, this thread draws an AHuman's arms or an ACrab's turret guns, and everything attached to them, turned by its kept turn.
		/// It is per thread, so that the hit layer, drawn on another thread at the same time, stays as the simulation has it.
		class Scope {

		public:
			/// Turns the actor's arms for this thread's drawing, if active and the actor has a kept turn.
			/// @param actor The actor about to be drawn.
			/// @param active Whether to turn anything. Only colour drawing is turned, so that nothing turned ends up in the terrain or the hit layer.
			Scope(const AHuman& actor, bool active);

			/// Turns the actor's turret guns for this thread's drawing, if active and the actor has a kept turn.
			/// @param actor The actor about to be drawn.
			/// @param active Whether to turn anything, as for an AHuman.
			Scope(const ACrab& actor, bool active);

			/// Puts back the parts this thread turned before.
			~Scope();

			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;

		private:
			bool m_Set; //!< Whether this one turned any parts, and has to put back the ones before.
			TurnedParts m_Previous; //!< The parts this thread turned before this one.
		};

		/// Turns a point and rotation that an object is drawn at, if a Scope has turned the part it is, or is attached below.
		/// @param object The object being drawn.
		/// @param point A position in the scene to turn.
		/// @param rotation A rotation in radians to add the turn to, if any.
		static void Turn(const MovableObject* object, Vector& point, float* rotation = nullptr);

		/// Turns where an arm's hand is drawn, if a Scope has turned that arm.
		/// @param arm The arm whose hand is being drawn.
		/// @param handPos The hand's position in the scene to turn.
		static void TurnHand(const Arm* arm, Vector& handPos);

	private:
		static thread_local TurnedParts t_TurnedParts; //!< The parts this thread draws turned, while a Scope is around.

		static int64_t s_KeptUniqueID; //!< The unique ID of the actor the kept turn was worked out for. Only the ID is kept, as the actor can be gone by the next frame.
		static float s_KeptTurn; //!< The turn worked out on the last drawn update.
		static float s_KeptLookTurn; //!< The head's turn worked out with it, for the same actor.
		static Vector s_CameraShift; //!< How far the local player's view is shifted, worked out with the kept turn.
		static int s_CameraScreen; //!< The screen the camera shift is for, or -1 when there is none.
		static float s_LargestTurn; //!< The largest absolute turn kept since TakeLargestTurn was last called.
	};
} // namespace RTE
