#pragma once

namespace RTE::PortableMathCheck {
	/// Checks that the math functions the game and its scripts use give the very same results as on every other platform. See PortableMath.c.
	/// @return Whether they do. What each function came out as is printed if not.
	bool Check();
} // namespace RTE::PortableMathCheck
