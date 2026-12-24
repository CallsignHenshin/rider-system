#pragma once

#include "anim/AnimReplacer.h"
#include "core/EventBus.h"
#include "input/InputLayer.h"

#include <functional>
#include <mutex>
#include <vector>

namespace rcats::anim
{
	// Decides, sample by sample, whether the game gets to see the attack button.
	//
	// Why the press itself has to be held back: vanilla starts a light attack the moment the
	// button goes down and only upgrades it to a power attack once it has been held for
	// fInitialPowerAttackDelay (read from AttackBlockHandler's code on AE, 2026-12-21). By the
	// time we recognise a power attack, a vanilla swing is already playing under our clip.
	//
	// This only concerns the Attack button (light attacks, and power attacks with
	// HoldForPowerAttack on). The game's power attack button is handled by PowerButtonHook.
	//
	// So while a replacement is possible, the press is kept from the game until Input has
	// recognised the action. If a clip took over, the game never hears about the press. If
	// not, the game gets the press late and carries on as usual; the cost is that a vanilla
	// light attack then starts on release instead of on press.
	class AttackGate
	{
	public:
		enum class Verdict : std::uint8_t
		{
			kPass,        // give the sample to the game unchanged
			kSwallow,     // the game must not see it
			kReplayPress  // give the game a fresh press first, then this sample
		};

		// a_canReplace: could a clip take over an attack pressed right now?
		// a_maxHoldSecs: longest an undecided press is kept back, as a safety net.
		AttackGate(EventBus& a_bus, std::function<bool()> a_canReplace, double a_maxHoldSecs);
		~AttackGate();

		AttackGate(const AttackGate&) = delete;
		AttackGate& operator=(const AttackGate&) = delete;

		// One attack-button sample, after InputLayer has seen the same one. a_newPress: the
		// engine reports zero hold time, which also recovers from a lost release.
		Verdict OnAttackSample(bool a_down, bool a_newPress, double a_now);

	private:
		enum class Phase : std::uint8_t
		{
			kOpen,      // samples go straight to the game
			kPending,   // press kept back, waiting for Input to recognise the action
			kReplaced   // a clip took over; swallow the rest of this hold
		};

		std::function<bool()> _canReplace;
		double _maxHoldSecs;
		EventBus& _bus;
		std::vector<EventBus::Token> _subscriptions;

		std::mutex _lock;
		Phase _phase{ Phase::kOpen };
		bool _down{ false };
		bool _recognised{ false };  // Input reported an action during this hold
		double _pressedAt{ 0.0 };
		double _claimedAt{ -1.0 };  // a string took a press we haven't been shown yet
	};
}
