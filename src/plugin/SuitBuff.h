#pragma once

#include "transform/SuitBuff.h"

namespace rcats::plugin
{
	// Makes the player stronger while the suit is on.
	//
	// Nothing is added to the player, so nothing can end up in a save or be left behind: the game's
	// questions about them are answered differently instead. All its code reads actor values through
	// the player's ActorValueOwner vtable (no direct calls to GetActorValue or GetPermanentActorValue
	// on OG or AE), and every change to damage taken passes the player's virtual function 0x131.
	void InstallSuitBuff();

	void SetSuitBuff(const transform::SuitBuff& a_buff);
	void SetSuitBuffActive(bool a_active);

	// For the hit hook: raises the damage if it's the player's attack.
	void BuffHit(const RE::Actor& a_target, RE::HitData& a_hit);
}
