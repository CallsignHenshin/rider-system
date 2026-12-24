#include "effects/EffectsLayer.h"

#include "core/Log.h"

#include <algorithm>
#include <limits>

namespace rcats::effects
{
	namespace
	{
		constexpr double kNever = -std::numeric_limits<double>::infinity();
	}

	EffectsLayer::EffectsLayer(std::vector<EffectRule> a_rules, EventBus& a_bus, Engine a_engine) :
		_bus(a_bus),
		_engine(std::move(a_engine)),
		_rules(std::move(a_rules)),
		_lastRun(_rules.size(), kNever)
	{
		_subscriptions.push_back(_bus.Subscribe<anim::ReplacementStarted>([this](const anim::ReplacementStarted& a_event) { OnClip(a_event); }));
		_subscriptions.push_back(_bus.Subscribe<input::FrameEvent>([this](const input::FrameEvent& a_event) { OnFrame(a_event.time); }));
		_subscriptions.push_back(_bus.Subscribe<input::BlockEvent>([this](const input::BlockEvent& a_event) {
			const std::scoped_lock lock{ _lock };
			if (!a_event.active && _slot == anim::Slot::kBlock) Cancel();
		}));
		// A power attack without a clip of ours is vanilla's, and cuts ours off. With one, that clip
		// may already have started, from this same press.
		_subscriptions.push_back(_bus.Subscribe<input::ActionEvent>([this](const input::ActionEvent& a_event) {
			const std::scoped_lock lock{ _lock };
			if (a_event.action == input::Action::kPowerAttack && _startedBy != a_event.time) Cancel();
		}));
	}

	EffectsLayer::~EffectsLayer()
	{
		for (const auto token : _subscriptions) {
			_bus.Unsubscribe(token);
		}
	}

	void EffectsLayer::SetRules(std::vector<EffectRule> a_rules)
	{
		const std::scoped_lock lock{ _lock };
		Cancel();
		_clips.clear();
		_rules = std::move(a_rules);
		_lastRun.assign(_rules.size(), kNever);
	}

	void EffectsLayer::Cancel()
	{
		_cues.clear();
		_next = 0;
	}

	const std::vector<EffectsLayer::Cue>& EffectsLayer::CuesFor(std::string_view a_clip)
	{
		auto [it, isNew] = _clips.try_emplace(std::string(a_clip));
		if (!isNew) return it->second;
		const auto events = _engine.loadClip(a_clip);
		// A clip we can't look inside can still have effects at fixed times.
		for (const auto& event : events ? *events : std::vector<ClipEvent>{}) {
			for (std::size_t i = 0; i < _rules.size(); ++i) {
				if (!AppliesTo(_rules[i], a_clip)) continue;
				auto actions = Apply(_rules[i], event.name, event.time);
				if (!actions) continue;
				for (auto& action : *actions) it->second.push_back({ event.time, i, std::move(action) });
				break;
			}
		}
		for (std::size_t i = 0; i < _rules.size(); ++i) {
			if (_rules[i].at.empty() || !AppliesTo(_rules[i], a_clip)) continue;
			for (const auto time : _rules[i].at) {
				for (const auto& text : _rules[i].actions) {
					if (auto action = ParseAction(text)) it->second.push_back({ time, i, std::move(*action) });
				}
			}
		}
		std::ranges::stable_sort(it->second, {}, &Cue::time);
		log::Debug("Effects: {}: {} marker(s), {} effect(s)", a_clip, events ? events->size() : 0, it->second.size());
		return it->second;
	}

	void EffectsLayer::OnClip(const anim::ReplacementStarted& a_event)
	{
		const std::scoped_lock lock{ _lock };
		Cancel();
		_slot = a_event.slot;
		_startedBy = a_event.time;
		_elapsed = 0.0;
		if (!_rules.empty()) _cues = CuesFor(a_event.clip);
	}

	void EffectsLayer::OnFrame(double a_now)
	{
		std::vector<Action> due;
		{
			const std::scoped_lock lock{ _lock };
			// A long gap is a hitch or a menu, during which the clip didn't move either.
			const double passed = _lastFrame < 0.0 ? 0.0 : std::clamp(a_now - _lastFrame, 0.0, 0.1);
			_lastFrame = a_now;
			if (_engine.paused()) return;
			_clock += passed;
			if (_next >= _cues.size()) return;
			if (_engine.interrupted()) {
				log::Debug("Effects: interrupted, {} left out", _cues.size() - _next);
				Cancel();
				return;
			}
			_elapsed += passed;
			while (_next < _cues.size() && _cues[_next].time <= _elapsed) {
				// One marker can have several actions; "again" only holds back its next occurrence.
				const auto rule = _cues[_next].rule;
				const auto time = _cues[_next].time;
				const bool run = _clock - _lastRun[rule] >= _rules[rule].again;
				for (; _next < _cues.size() && _cues[_next].rule == rule && _cues[_next].time == time; ++_next) {
					if (run) due.push_back(_cues[_next].action);
				}
				if (run) _lastRun[rule] = _clock;
			}
		}
		for (const auto& action : due) _engine.run(action);
	}
}
