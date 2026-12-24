#include "anim/AnimPlayer.h"

#include "anim/AnimReplacer.h"
#include "core/Log.h"

namespace rcats::anim
{
	bool LogBackend::Play(const PlayRequest& a_request)
	{
		_playing = true;
		log::Info("Anim[log]: would play [{}] {} for {} ({})", a_request.ruleName, a_request.clip,
			ToString(a_request.slot), input::ToString(a_request.direction));
		return true;
	}

	void LogBackend::Stop()
	{
		if (_playing) {
			_playing = false;
			log::Info("Anim[log]: would stop");
		}
	}

	AnimPlayer::AnimPlayer(std::unique_ptr<AnimBackend> a_backend, EventBus& a_bus) :
		_backend(a_backend ? std::move(a_backend) : std::make_unique<LogBackend>()),
		_bus(a_bus)
	{
		_subscriptions.push_back(_bus.Subscribe<AnimRequest>([this](const AnimRequest& a_request) {
			OnRequest(a_request);
		}));
		_subscriptions.push_back(_bus.Subscribe<input::BlockEvent>([this](const input::BlockEvent& a_event) {
			if (!a_event.active) {
				OnBlockEnd();
			}
		}));
	}

	AnimPlayer::~AnimPlayer()
	{
		for (const auto token : _subscriptions) {
			_bus.Unsubscribe(token);
		}
	}

	void AnimPlayer::OnRequest(const AnimRequest& a_request)
	{
		PlayRequest request{
			a_request.slot,
			a_request.direction,
			std::string(a_request.clip),
			std::string(a_request.ruleName),
			a_request.time
		};
		bool accepted = false;
		{
			const std::scoped_lock lock{ _lock };
			accepted = _backend->Play(request);
			_playing = accepted ? std::optional{ a_request.slot } : std::nullopt;
		}
		if (accepted) {
			if (_backend->ReplacesVanilla()) {
				_bus.Publish(ReplacementStarted{ a_request.slot, a_request.clip, a_request.time });
			}
		} else {
			// The backend couldn't start it, so whatever vanilla does is what the player sees.
			log::Warn("Anim: {} backend could not play [{}] {}; vanilla plays", _backend->Name(), request.ruleName, request.clip);
		}
	}

	void AnimPlayer::OnBlockEnd()
	{
		// Attack clips end on their own; a block clip lasts as long as the button is held.
		const std::scoped_lock lock{ _lock };
		if (_playing == Slot::kBlock) {
			_backend->Stop();
			_playing.reset();
		}
	}

	std::optional<Slot> AnimPlayer::Playing() const
	{
		const std::scoped_lock lock{ _lock };
		return _playing;
	}

	void AnimPlayer::Reset()
	{
		const std::scoped_lock lock{ _lock };
		_backend->Reset();
		_playing.reset();
	}
}
