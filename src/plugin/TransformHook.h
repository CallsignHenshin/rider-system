#pragma once

#include "core/Config.h"
#include "core/EventBus.h"

#include <functional>

namespace rcats::plugin
{
	// Transform prototype: block + a button (D-pad up) while wearing the belt plays the henshin
	// or revert sequence from R-CATS_Transform.ini and puts the suit on or takes it off.
	//
	// The button is claimed by hooking PerformInputProcessing of MenuControls and of
	// FavoritesManager. The second is what opens favorites on D-pad up: it is an input receiver of
	// its own, not a menu control, and it acts when the button is let go.
	// a_isBlocking says whether Block is held.
	//
	// Camera shots: ThirdPersonState::Update is hooked to place the camera after the game has.
	// The camera never leaves its normal state, so when a shot stops, for whatever reason, the
	// game's own camera is back on the next frame.
	bool InstallTransform(EventBus& a_bus, const Config& a_config, std::function<bool()> a_isBlocking);

	// At kGameDataReady: checks that the configured belt, suit and effects exist, and logs it.
	void TransformDataReady();

	// Is the player wearing the suit from R-CATS_Transform.ini? Takes no R-CATS lock.
	bool WearsSuit();

	// Before a save loads or a new game starts: forget the running sequence and stored outfit.
	void ResetTransform();
}
