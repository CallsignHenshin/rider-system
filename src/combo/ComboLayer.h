#pragma once

#include "anim/AnimPlayer.h"
#include "anim/AnimReplacer.h"
#include "core/EventBus.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rcats::combo
{
	// Chains light attacks: each press plays the next hit of a string from R-CATS_Combos.ini.
	//
	// Every hit has a window, in seconds into its clip. A press inside it starts the next hit,
	// cutting off the rest of the clip. One at any time before it is remembered (one, however often
	// it's pressed) and used the moment it opens, and so is Attack still being held by then. After
	// the window the string starts over. The last hit's window opening is when a new string may begin.
	//
	// Hits start as the button goes down. Waiting for the release, and dropping early presses, made
	// strings die at random in-game (2026-12-23). Only with HoldForPowerAttack on does a press have
	// to be let go first, since until then it could still become a power attack.
	//
	// Clips are played as AnimRequests, like AnimReplacer's own. AnimReplacer asks Claim first, so a
	// press is used by a string or by a single-clip rule, never by both.
	//
	// Threads: Claim, button and frame events run under the input sink's lock, CouldClaim and Reset don't.
	// Nothing is published while _lock is held.
	class ComboLayer
	{
	public:
		// a_paused: is the game paused, so that clips stand still?
		ComboLayer(std::vector<anim::AnimRule> a_combos, EventBus& a_bus, anim::AnimReplacer::ContextProvider a_provider,
			std::function<bool()> a_paused, bool a_onPress = true);
		~ComboLayer();

		ComboLayer(const ComboLayer&) = delete;
		ComboLayer& operator=(const ComboLayer&) = delete;

		// A light attack was recognised. True if it's ours: it started a hit, or came during one.
		bool Claim(const input::ActionEvent& a_event);
		// Would Claim take a press right now?
		[[nodiscard]] bool CouldClaim() const;

		// The hit being played, counting from 1; 0 when no string is running.
		[[nodiscard]] std::size_t CurrentHit() const;

		void Reset();
		// Replaces the strings, ending the running one.
		void SetCombos(std::vector<anim::AnimRule> a_combos);

	private:
		struct Hit
		{
			std::string clip;
			std::string name;
			input::Direction direction;
		};

		[[nodiscard]] anim::AnimContext Context() const;
		// These need _lock.
		[[nodiscard]] const anim::AnimRule* Find(const anim::AnimContext& a_context) const;
		[[nodiscard]] bool StillFits(const anim::AnimContext& a_context) const;
		[[nodiscard]] bool HasNext() const { return _hit + 1 < _current->hits.size(); }
		Hit Begin(std::size_t a_hit, input::Direction a_direction);
		void End(std::string_view a_why);

		// True if the press was used.
		bool Press(input::Direction a_direction, double a_time);
		void OnButton(const input::AttackButtonEvent& a_event);
		bool Play(const Hit& a_hit, double a_time);
		void OnFrame(double a_now);

		EventBus& _bus;
		anim::AnimReplacer::ContextProvider _provider;
		std::function<bool()> _paused;
		bool _onPress;
		std::vector<EventBus::Token> _subscriptions;

		mutable std::mutex _lock;
		std::vector<anim::AnimRule> _combos;
		const anim::AnimRule* _current{ nullptr };  // into _combos
		std::size_t _hit{ 0 };        // index into its hits
		double _elapsed{ 0.0 };       // play time since this hit started
		double _lastFrame{ -1.0 };
		std::optional<input::Direction> _queued;  // a press waiting for the window
		std::optional<input::Direction> _held;    // Attack is down, and its press was ours
		bool _pressTaken{ false };    // the latest press was ours, so its light attack is too
		bool _started{ false };       // a clip was really taken by the backend
	};
}
