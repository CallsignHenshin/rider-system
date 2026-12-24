#include "anim/AttackGate.h"

#include "anim/AnimPlayer.h"
#include "core/Log.h"

#include <utility>

namespace rcats::anim
{
	AttackGate::AttackGate(EventBus& a_bus, std::function<bool()> a_canReplace, double a_maxHoldSecs) :
		_canReplace(std::move(a_canReplace)),
		_maxHoldSecs(a_maxHoldSecs),
		_bus(a_bus)
	{
		_subscriptions.push_back(_bus.Subscribe<input::ActionEvent>([this](const input::ActionEvent&) {
			const std::scoped_lock lock{ _lock };
			_recognised = true;
		}));
		_subscriptions.push_back(_bus.Subscribe<ReplacementStarted>([this](const ReplacementStarted& a_event) {
			const std::scoped_lock lock{ _lock };
			if (_phase == Phase::kPending && a_event.slot != Slot::kBlock) {
				_phase = Phase::kReplaced;
				log::Debug("Anim: vanilla attack replaced");
			}
		}));
		_subscriptions.push_back(_bus.Subscribe<AttackClaimed>([this](const AttackClaimed& a_event) {
			const std::scoped_lock lock{ _lock };
			// Input sees a press before the game's handler does, so usually it isn't pending yet. The
			// other way round happens on a slow trigger pull, which the game counts sooner.
			if (_phase == Phase::kPending) _phase = Phase::kReplaced;
			else _claimedAt = a_event.time;
		}));
	}

	AttackGate::~AttackGate()
	{
		for (const auto token : _subscriptions) {
			_bus.Unsubscribe(token);
		}
	}

	AttackGate::Verdict AttackGate::OnAttackSample(bool a_down, bool a_newPress, double a_now)
	{
		const std::scoped_lock lock{ _lock };

		if (a_down && (!_down || a_newPress)) {
			_down = true;
			_recognised = false;
			_pressedAt = a_now;
			// Both come from the same frame; the time limit is for a press the game never got.
			constexpr double kSamePress = 0.25;
			const double claimedAt = std::exchange(_claimedAt, -1.0);
			if (claimedAt >= 0.0 && a_now - claimedAt <= kSamePress) {
				_phase = Phase::kReplaced;
				return Verdict::kSwallow;
			}
			_phase = _canReplace && _canReplace() ? Phase::kPending : Phase::kOpen;
			if (_phase == Phase::kOpen) {
				return Verdict::kPass;
			}
			log::Debug("Anim: attack press held back");
			return Verdict::kSwallow;
		}

		const auto phase = _phase;
		if (!a_down) {
			_down = false;
			_phase = Phase::kOpen;
		}
		switch (phase) {
		case Phase::kOpen:
			return Verdict::kPass;
		case Phase::kReplaced:
			return Verdict::kSwallow;
		case Phase::kPending:
			// Recognised but still pending means no clip took it, so it's vanilla's attack.
			if (!a_down || _recognised || a_now - _pressedAt >= _maxHoldSecs) {
				_phase = Phase::kOpen;
				log::Debug("Anim: attack handed to the game after {:.0f} ms (no clip took it)", (a_now - _pressedAt) * 1000.0);
				return Verdict::kReplayPress;
			}
			return Verdict::kSwallow;
		}
		return Verdict::kPass;
	}
}
