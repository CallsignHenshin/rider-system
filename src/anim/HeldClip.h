#pragma once

#include <chrono>
#include <optional>

namespace rcats::anim
{
	// How long after a held clip starts before its loop flag is believed. The clip may still be
	// loading or blending in before that, so the flag can be off with nothing else playing.
	inline constexpr std::chrono::milliseconds kHeldClipSettle{ 500 };

	// On release, or at the end of a second-state clip: has something else already replaced our clip? If so, stopping would cut
	// that off instead. a_loopFlag is what the behavior graph says (nullopt = couldn't be read).
	// When in doubt the answer is no: a clipped idle is better than being stuck in ours.
	[[nodiscard]] constexpr bool HeldClipReplaced(std::optional<bool> a_loopFlag, std::chrono::milliseconds a_held) noexcept
	{
		return a_loopFlag.has_value() && !*a_loopFlag && a_held >= kHeldClipSettle;
	}

	// The graph ignores an event for the state it's already in: MeleeRootStateMachine, MTRoot_SM and
	// WeaponRootSM all enter dyn_Activation's state by a wildcard transition without Havok's
	// ALLOW_SELF_TRANSITION flag (0x200). So a clip started over another one of ours was accepted but
	// never shown (combo hits 2 to 4, in-game 2026-12-23). dyn_ActivationNoTransition leads to a copy
	// of that state in the same three graphs, so taking turns between them shows every clip.
	// a_animationDriven: bAnimationDriven, on while either state is active; nullopt if unreadable.
	[[nodiscard]] constexpr bool UseSecondState(bool a_lastWasFirst, std::optional<bool> a_animationDriven) noexcept
	{
		return a_lastWasFirst && a_animationDriven.value_or(true);
	}
}
