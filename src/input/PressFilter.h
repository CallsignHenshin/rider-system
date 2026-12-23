#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>

namespace rcats::input
{
	// Decides which button events the game gets while the player's buttons are blocked. Goes press
	// by press: one that started before the block is let through to its end, so nothing stays held
	// down, and one that started during it stays hidden until its release, even after the block.
	class PressFilter
	{
	public:
		// Must see every event, blocked or not. a_key: any ID unique to the button.
		[[nodiscard]] bool Hides(std::uint64_t a_key, bool a_down, bool a_blocking)
		{
			auto& press = _presses[a_key];
			if (a_down && !press.down) press.hidden = a_blocking;
			press.down = a_down;
			// The release goes the way of its press.
			return a_down ? press.hidden : std::exchange(press.hidden, false);
		}

	private:
		struct Press
		{
			bool down{ false };
			bool hidden{ false };
		};
		std::unordered_map<std::uint64_t, Press> _presses;
	};
}
