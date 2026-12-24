#pragma once

#include "anim/AnimBackend.h"
#include "anim/AnimReplacer.h"
#include "core/EventBus.h"

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace rcats::anim
{
	// Published when the backend has taken a clip that really replaces the vanilla animation.
	struct ReplacementStarted
	{
		Slot slot;
		std::string_view clip;  // valid during the event
		double time{ 0.0 };     // of the press that asked for it
	};

	// Turns AnimReplacer's decisions into playback: takes each AnimRequest off the bus and
	// hands it to the configured backend, and ends a held clip (block) when its input ends.
	// Keeping this apart from AnimReplacer means rule matching never knows how clips play,
	// and the backend can be swapped from config.
	class AnimPlayer
	{
	public:
		AnimPlayer(std::unique_ptr<AnimBackend> a_backend, EventBus& a_bus);
		~AnimPlayer();

		AnimPlayer(const AnimPlayer&) = delete;
		AnimPlayer& operator=(const AnimPlayer&) = delete;

		[[nodiscard]] const AnimBackend& Backend() const noexcept { return *_backend; }
		// The slot of the clip last accepted by the backend, while it may still be playing.
		[[nodiscard]] std::optional<Slot> Playing() const;

		// Call before a save loads or a new game starts. Safe from any thread.
		void Reset();

	private:
		void OnRequest(const AnimRequest& a_request);
		void OnBlockEnd();

		std::unique_ptr<AnimBackend> _backend;
		EventBus& _bus;
		std::vector<EventBus::Token> _subscriptions;
		mutable std::mutex _lock;  // input arrives on job threads, Reset on the main one
		std::optional<Slot> _playing;
	};
}
