#pragma once

namespace rcats::plugin
{
	// What the dynamic-idle animation backend needs from the engine, and whether this runtime
	// has it. Anything false means that backend must not be used (fall back to the log one).
	struct AnimEngineSupport
	{
		std::uintptr_t setupSpecialIdle{ 0 };  // checked: ID resolves and the code matches
		std::uintptr_t cancelIdleLoad{ 0 };    // same; 0 = held (block) clips can't be ended, so don't play them
		bool idleFactory{ false };             // checked at game data ready
		bool player{ false };                  // checked at game data ready

		[[nodiscard]] bool CodeReady() const noexcept { return setupSpecialIdle != 0; }
		[[nodiscard]] bool Ready() const noexcept { return CodeReady() && idleFactory && player; }
	};

	// Static checks (addresses resolve, code matches). Safe at plugin load.
	AnimEngineSupport ProbeAnimCode();

	// Checks that need the game's data loaded. Call at kGameDataReady; fills in the rest.
	void ProbeAnimData(AnimEngineSupport& a_support);
}
