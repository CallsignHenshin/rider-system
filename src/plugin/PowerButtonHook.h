#pragma once

#include "anim/AnimReplacer.h"
#include "core/EventBus.h"

namespace rcats::plugin
{
	// Catches the moment the game itself decides its melee button (default Left Alt / RB) means
	// a power attack, and reports it to InputLayer. If a clip takes over, the vanilla power
	// attack doesn't start. Working from the game's decision rather than from the key keeps
	// grenade throws (button held), gun bashes, finishers and the player's own rebinds as they are.
	//
	// a_holdBackVanilla: false lets the vanilla attack start even when a clip plays.
	// Returns false (and logs why) if the call sites can't be found; nothing is patched then.
	bool InstallPowerButtonHook(EventBus& a_bus, bool a_holdBackVanilla);
}
