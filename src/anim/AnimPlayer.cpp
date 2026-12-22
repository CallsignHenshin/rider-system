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
		if (_backend->Play(request)) {
			_playing = a_request.slot;
			if (_backend->ReplacesVanilla()) {
				_bus.Publish(ReplacementStarted{ a_request.slot });
			}
		} else {
			// The backend couldn't start it, so whatever vanilla does is what the player sees.
			_playing.reset();
			log::Warn("Anim: {} backend could not play [{}] {}; vanilla plays", _backend->Name(), request.ruleName, request.clip);
		}
	}

	void AnimPlayer::OnBlockEnd()
	{
		// Attack clips end on their own; a block clip lasts as long as the button is held.
		if (_playing == Slot::kBlock) {
			_backend->Stop();
			_playing.reset();
		}
	}
}
