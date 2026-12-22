#pragma once

#include "anim/AttackGate.h"

namespace rcats::plugin
{
	// Hooks AttackBlockHandler::OnButtonEvent so a_gate can keep attack presses from the game.
	// a_attackKeys: flat key codes Input treats as Attack. Requires the PlayerControls hook,
	// which feeds InputLayer each sample before the game's handlers see it. Returns false (and
	// logs why) if the vtable isn't in this runtime's Address Library; nothing is patched then.
	bool InstallAttackHook(anim::AttackGate& a_gate, const KeyList& a_attackKeys);
}
