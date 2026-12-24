#pragma once

#include "anim/AnimRules.h"

namespace rcats::plugin
{
	// Checks the engine functions PlayerContext needs and logs what's missing. Call once at load.
	bool ProbePlayerContext();

	// Fills in what the rules want to know about the player: weapon class, sneaking, and
	// whether an attack clip could play at all right now (AnimContext::canPlay).
	// In a menu that stops the game, or on a runtime where that can't be told: false.
	[[nodiscard]] bool GamePaused();

	void ReadPlayerContext(anim::AnimContext& a_ctx);
}
