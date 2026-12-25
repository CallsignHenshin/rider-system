#pragma once

namespace rcats::plugin
{
	// While the guard is up nothing can hurt the player or break their animation:
	//  - hits on them are dropped whole (damage, limb damage, hit reactions, stagger);
	//  - staggers and knockdowns from anything else are dropped (explosions, effects, scripts);
	//  - the game's god mode covers damage that isn't a hit (falls, poison, radiation, fire);
	//  - their own new button presses are held back, since an attack would break it just as well.
	//
	// Nothing here is saved. God mode is a flag in the game's memory that only its console
	// command's setter writes; if the player already had it on, it is left on.
	void InstallPlayerGuard();

	// The hook on every hit, shared with SuitBuff. False if this runtime doesn't have it.
	bool InstallHitHook();

	void SetPlayerGuard(bool a_up);
	[[nodiscard]] bool PlayerGuarded() noexcept;

	// True if the guard hides this event. Ask about every event, guard up or not. The two are
	// separate because each receiver sees every event once.
	[[nodiscard]] bool GuardHidesFromControls(const RE::InputEvent& a_event);
	[[nodiscard]] bool GuardHidesFromFavorites(const RE::InputEvent& a_event);
}
