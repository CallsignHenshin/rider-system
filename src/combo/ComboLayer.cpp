#include "combo/ComboLayer.h"

#include "core/Log.h"

#include <algorithm>

namespace rcats::combo
{
	using anim::Slot;

	ComboLayer::ComboLayer(std::vector<anim::AnimRule> a_combos, EventBus& a_bus, anim::AnimReplacer::ContextProvider a_provider,
		std::function<bool()> a_paused, bool a_onPress) :
		_bus(a_bus),
		_provider(std::move(a_provider)),
		_paused(std::move(a_paused)),
		_onPress(a_onPress),
		_combos(std::move(a_combos))
	{
		_subscriptions.push_back(_bus.Subscribe<input::FrameEvent>([this](const input::FrameEvent& a_event) { OnFrame(a_event.time); }));
		_subscriptions.push_back(_bus.Subscribe<input::AttackButtonEvent>([this](const input::AttackButtonEvent& a_event) { OnButton(a_event); }));
		_subscriptions.push_back(_bus.Subscribe<anim::ReplacementStarted>([this](const anim::ReplacementStarted&) {
			const std::scoped_lock lock{ _lock };
			_started = true;
		}));
		// Anything else that starts playing, or a vanilla power attack, cuts our clip off.
		_subscriptions.push_back(_bus.Subscribe<anim::AnimRequest>([this](const anim::AnimRequest& a_request) {
			if (!a_request.fromCombo) {
				const std::scoped_lock lock{ _lock };
				End("another clip");
			}
		}));
		_subscriptions.push_back(_bus.Subscribe<input::ActionEvent>([this](const input::ActionEvent& a_event) {
			if (a_event.action == input::Action::kPowerAttack) {
				const std::scoped_lock lock{ _lock };
				End("power attack");
			}
		}));
	}

	ComboLayer::~ComboLayer()
	{
		for (const auto token : _subscriptions) {
			_bus.Unsubscribe(token);
		}
	}

	anim::AnimContext ComboLayer::Context() const
	{
		auto context = _provider ? _provider() : anim::AnimContext{};
		context.slot = Slot::kLightAttack;
		return context;
	}

	const anim::AnimRule* ComboLayer::Find(const anim::AnimContext& a_context) const
	{
		return a_context.canPlay ? anim::Resolve(_combos, a_context) : nullptr;
	}

	bool ComboLayer::StillFits(const anim::AnimContext& a_context) const
	{
		// Direction only picks the string; steering during it must not end it.
		auto context = a_context;
		if (!_current->directions.empty()) context.direction = _current->directions.front();
		return context.canPlay && _current->Matches(context);
	}

	ComboLayer::Hit ComboLayer::Begin(std::size_t a_hit, input::Direction a_direction)
	{
		_hit = a_hit;
		_elapsed = 0.0;
		_queued.reset();
		_started = false;
		log::Debug("Combo: [{}] hit {} of {}", _current->name, a_hit + 1, _current->hits.size());
		return { _current->hits[a_hit].clip, _current->name, a_direction };
	}

	void ComboLayer::End(std::string_view a_why)
	{
		if (!_current) return;
		log::Debug("Combo: [{}] ended after hit {} ({})", _current->name, _hit + 1, a_why);
		_current = nullptr;
		_queued.reset();
	}

	bool ComboLayer::Play(const Hit& a_hit, double a_time)
	{
		anim::AnimRequest request{ Slot::kLightAttack, a_hit.direction, a_hit.clip, a_hit.name, a_time };
		request.fromCombo = true;
		_bus.Publish(request);
		const std::scoped_lock lock{ _lock };
		if (_started) return true;
		End("the clip could not play");
		return false;
	}

	void ComboLayer::OnButton(const input::AttackButtonEvent& a_event)
	{
		if (!_onPress) return;
		const bool taken = a_event.down && Press(a_event.direction, a_event.time);
		const std::scoped_lock lock{ _lock };
		if (a_event.down) _pressTaken = taken;
		_held = taken ? std::optional{ a_event.direction } : std::nullopt;
	}

	bool ComboLayer::Claim(const input::ActionEvent& a_event)
	{
		if (!_onPress) return Press(a_event.direction, a_event.time);
		// The press was already used, or refused, when the button went down.
		const std::scoped_lock lock{ _lock };
		return _pressTaken;
	}

	bool ComboLayer::Press(input::Direction a_direction, double a_time)
	{
		auto context = Context();
		context.direction = a_direction;
		std::optional<Hit> hit;
		{
			const std::scoped_lock lock{ _lock };
			if (_current && !StillFits(context)) End("interrupted");
			if (_current) {
				const double wait = _current->hits[_hit].from - _elapsed;
				if (wait > 0.0) {
					if (!_queued) log::Debug("Combo: press kept for the next hit, in {:.0f} ms", wait * 1000.0);
					_queued = a_direction;
				} else if (HasNext()) {
					hit = Begin(_hit + 1, a_direction);
				} else {
					End("finished");
				}
			}
			if (!_current) {
				_current = Find(context);
				if (!_current) return false;
				hit = Begin(0, a_direction);
			}
		}
		if (hit && !Play(*hit, a_time)) return false;
		_bus.Publish(anim::AttackClaimed{ a_time });
		return true;
	}

	bool ComboLayer::CouldClaim() const
	{
		auto context = Context();
		const std::scoped_lock lock{ _lock };
		if (_current && StillFits(context)) return true;
		if (!context.canPlay) return false;
		// The direction isn't final yet at the start of a press, so any will do.
		return std::ranges::any_of(_combos, [&](const anim::AnimRule& a_combo) {
			context.direction = a_combo.directions.empty() ? input::Direction::kNeutral : a_combo.directions.front();
			return a_combo.Matches(context);
		});
	}

	std::size_t ComboLayer::CurrentHit() const
	{
		const std::scoped_lock lock{ _lock };
		return _current ? _hit + 1 : 0;
	}

	void ComboLayer::OnFrame(double a_now)
	{
		{
			const std::scoped_lock lock{ _lock };
			// A long gap is a hitch or a menu, during which the clip didn't move either.
			const double passed = _lastFrame < 0.0 ? 0.0 : std::clamp(a_now - _lastFrame, 0.0, 0.1);
			_lastFrame = a_now;
			if (!_current || (_paused && _paused())) return;
			_elapsed += passed;
		}

		const auto context = Context();
		std::optional<Hit> hit;
		{
			const std::scoped_lock lock{ _lock };
			if (!_current) return;
			const auto& window = _current->hits[_hit];
			if (!StillFits(context)) {
				End("interrupted");
			} else if ((_queued || _held) && _elapsed >= window.from) {
				const auto direction = _queued ? *_queued : *_held;
				if (HasNext()) {
					hit = Begin(_hit + 1, direction);
				} else {
					auto next = context;
					next.direction = direction;
					End("finished");
					_current = Find(next);
					if (_current) hit = Begin(0, direction);
				}
			} else if (_elapsed >= window.until) {
				End("no press in time");
			}
		}
		if (hit) Play(*hit, a_now);
	}

	void ComboLayer::Reset()
	{
		const std::scoped_lock lock{ _lock };
		End("reset");
	}

	void ComboLayer::SetCombos(std::vector<anim::AnimRule> a_combos)
	{
		const std::scoped_lock lock{ _lock };
		End("reload");
		_combos = std::move(a_combos);
	}
}
