#pragma once

#include <chrono>
#include <optional>

namespace rcats::anim
{
	// How long after a held clip starts before its loop flag is believed. The clip may still be
	// loading or blending in before that, so the flag can be off with nothing else playing.
	inline constexpr std::chrono::milliseconds kHeldClipSettle{ 500 };

	// On release: has something else already replaced our held clip? If so, stopping would cut
	// that off instead. a_loopFlag is what the behavior graph says (nullopt = couldn't be read).
	// When in doubt the answer is no: a clipped idle is better than being stuck in the loop.
	[[nodiscard]] constexpr bool HeldClipReplaced(std::optional<bool> a_loopFlag, std::chrono::milliseconds a_held) noexcept
	{
		return a_loopFlag.has_value() && !*a_loopFlag && a_held >= kHeldClipSettle;
	}
}
