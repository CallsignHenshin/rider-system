#pragma once

#include "anim/AnimPlayer.h"
#include "core/EventBus.h"
#include "effects/ClipEvents.h"
#include "effects/EffectRules.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rcats::effects
{
	// Plays the effects a clip asks for: when one of our clips starts, its markers are looked up in
	// R-CATS_Effects.ini and each match runs at its time. The next clip replaces what's left of the
	// last one's, and so does being knocked out of it.
	//
	// Threads: clips start and frames tick on different ones. Nothing is run while _lock is held.
	class EffectsLayer
	{
	public:
		struct Engine
		{
			std::function<std::optional<std::vector<ClipEvent>>(std::string_view)> loadClip;
			std::function<void(const Action&)> run;
			std::function<bool()> paused;       // clips stand still
			std::function<bool()> interrupted;  // staggered or down: our clip isn't playing any more
		};

		EffectsLayer(std::vector<EffectRule> a_rules, EventBus& a_bus, Engine a_engine);
		~EffectsLayer();

		EffectsLayer(const EffectsLayer&) = delete;
		EffectsLayer& operator=(const EffectsLayer&) = delete;

		// Drops everything pending and rereads clips from now on.
		void SetRules(std::vector<EffectRule> a_rules);

	private:
		struct Cue
		{
			double time;
			std::size_t rule;
			Action action;
		};

		const std::vector<Cue>& CuesFor(std::string_view a_clip);  // needs _lock
		void OnClip(const anim::ReplacementStarted& a_event);
		void OnFrame(double a_now);
		void Cancel();

		EventBus& _bus;
		Engine _engine;
		std::vector<EventBus::Token> _subscriptions;

		std::mutex _lock;
		std::vector<EffectRule> _rules;
		std::vector<double> _lastRun;  // per rule, on _clock
		std::unordered_map<std::string, std::vector<Cue>> _clips;
		std::vector<Cue> _cues;  // of the playing clip
		std::size_t _next{ 0 };
		double _elapsed{ 0.0 };
		double _clock{ 0.0 };  // play time overall
		double _lastFrame{ -1.0 };
		double _startedBy{ 0.0 };  // time of the press that started the clip
		anim::Slot _slot{ anim::Slot::kIdle };
	};
}
