#pragma once

#include "anim/AnimRules.h"
#include "core/EventBus.h"

#include <functional>
#include <vector>

namespace rcats::anim
{
	// Published when a rule picks a replacement clip. A playback backend (dynamic idles now,
	// a clip-generator swap later) subscribes and plays it; AnimReplacer itself never
	// touches the engine, which keeps the decision logic unit-testable.
	struct AnimRequest
	{
		Slot slot;
		Direction direction;
		std::string_view clip;      // points into the rule; valid while the AnimReplacer lives
		std::string_view ruleName;
		double time;
		bool fromCombo{ false };  // a hit of an attack string, not one of our rules
	};

	// Published when an attack string used a press, whether or not it started a clip: vanilla must
	// not see it.
	struct AttackClaimed
	{
		double time;
	};

	// Decides which animation plays. It listens for Input's action and block events, asks the
	// engine side for the rest of the situation (weapon, states, tags) through a callback,
	// and resolves that against the loaded rules. No match means vanilla plays untouched.
	class AnimReplacer
	{
	public:
		// Supplies what Input doesn't know (weapon, stance, form, states). slot and direction
		// are filled in by AnimReplacer from the triggering event.
		using ContextProvider = std::function<AnimContext()>;

		AnimReplacer(std::vector<AnimRule> a_rules, EventBus& a_bus, ContextProvider a_provider);
		~AnimReplacer();

		AnimReplacer(const AnimReplacer&) = delete;
		AnimReplacer& operator=(const AnimReplacer&) = delete;

		// Asked about every light attack first; if it returns true, no rule is looked for.
		using Claim = std::function<bool(const input::ActionEvent&)>;
		void SetClaim(Claim a_claim) { _claim = std::move(a_claim); }

		// Resolves and, on a match, publishes an AnimRequest. Returns the rule used, if any.
		const AnimRule* Request(Slot a_slot, Direction a_direction, double a_time);

		// Could some rule replace this slot right now, whatever direction ends up held? Asked
		// at the start of a press, before the direction is final.
		[[nodiscard]] bool CouldReplace(Slot a_slot) const;

		[[nodiscard]] const std::vector<AnimRule>& Rules() const noexcept { return _rules; }

	private:
		std::vector<AnimRule> _rules;
		EventBus& _bus;
		ContextProvider _provider;
		Claim _claim;
		std::vector<EventBus::Token> _subscriptions;
	};
}
