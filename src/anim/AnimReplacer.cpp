#include "anim/AnimReplacer.h"

#include "core/Log.h"

namespace rcats::anim
{
	namespace
	{
		bool IsCombat(Slot a_slot) noexcept { return a_slot != Slot::kIdle; }
	}

	bool AnimReplacer::CouldReplace(Slot a_slot) const
	{
		AnimContext ctx = _provider ? _provider() : AnimContext{};
		if (IsCombat(a_slot) && !ctx.canPlay) {
			return false;
		}
		ctx.slot = a_slot;
		for (const auto& rule : _rules) {
			ctx.direction = rule.directions.empty() ? Direction::kNeutral : rule.directions.front();
			if (rule.enabled && rule.Matches(ctx)) {
				return true;
			}
		}
		return false;
	}

	AnimReplacer::AnimReplacer(std::vector<AnimRule> a_rules, EventBus& a_bus, ContextProvider a_provider) :
		_rules(std::move(a_rules)),
		_bus(a_bus),
		_provider(std::move(a_provider))
	{
		_subscriptions.push_back(_bus.Subscribe<input::ActionEvent>([this](const input::ActionEvent& a_event) {
			if (a_event.action == input::Action::kLightAttack && _claim && _claim(a_event)) return;
			const auto slot = a_event.action == input::Action::kPowerAttack ? Slot::kPowerAttack : Slot::kLightAttack;
			Request(slot, a_event.direction, a_event.time);
		}));
		_subscriptions.push_back(_bus.Subscribe<input::BlockEvent>([this](const input::BlockEvent& a_event) {
			// Only the start of a block picks a clip; ending it hands control back to the graph.
			if (a_event.active) {
				Request(Slot::kBlock, a_event.direction, a_event.time);
			}
		}));
	}

	AnimReplacer::~AnimReplacer()
	{
		for (const auto token : _subscriptions) {
			_bus.Unsubscribe(token);
		}
	}

	const AnimRule* AnimReplacer::Request(Slot a_slot, Direction a_direction, double a_time)
	{
		AnimContext ctx = _provider ? _provider() : AnimContext{};
		ctx.slot = a_slot;
		ctx.direction = a_direction;
		if (IsCombat(a_slot) && !ctx.canPlay) {
			log::Debug("Anim: {} left to vanilla (weapon away, not third person, power armor, or staggered)", ToString(a_slot));
			return nullptr;
		}

		const AnimRule* rule = Resolve(_rules, ctx);
		if (!rule) {
			log::Trace("Anim: {} ({}, {}) -> vanilla (no rule)", ToString(a_slot), input::ToString(a_direction), ToString(ctx.weapon));
			return nullptr;
		}
		log::Debug("Anim: {} ({}, {}) -> [{}] {}", ToString(a_slot), input::ToString(a_direction), ToString(ctx.weapon), rule->name, rule->clip);
		_bus.Publish(AnimRequest{ a_slot, a_direction, rule->clip, rule->name, a_time });
		return rule;
	}
}
