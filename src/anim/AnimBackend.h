#pragma once

#include "anim/AnimRules.h"

#include <string>
#include <string_view>

namespace rcats::anim
{
	// What a backend is asked to play. Owns its strings, because an engine backend has to
	// queue the request as a game task and play it later.
	struct PlayRequest
	{
		Slot slot{ Slot::kIdle };
		Direction direction{ Direction::kNeutral };
		std::string clip;      // .hkx path relative to Data\Meshes
		std::string ruleName;  // for logs
		double time{ 0.0 };
	};

	// Plays clips for the player. One implementation per way of getting an animation into
	// the engine: log-only (testing), dynamic idles (Phase 2), clip-generator swap (later).
	//
	// Threading: Play and Stop are called from whatever thread produced the input event (the
	// game delivers input on several job threads), one call at a time. They must not block;
	// an engine backend queues the work as an F4SE task instead of touching the game.
	class AnimBackend
	{
	public:
		virtual ~AnimBackend() = default;

		[[nodiscard]] virtual std::string_view Name() const noexcept = 0;

		// Whether an accepted Play really shows a clip, so the vanilla attack may be held back.
		[[nodiscard]] virtual bool ReplacesVanilla() const noexcept = 0;

		// Start the clip, replacing anything this backend is playing. Returns false if it
		// can't (the caller then treats the slot as vanilla). Accepted means queued, not
		// necessarily visible yet.
		virtual bool Play(const PlayRequest& a_request) = 0;

		// End what this backend is playing and hand control back to the vanilla graph.
		// A no-op when nothing is playing.
		virtual void Stop() = 0;

		// The game is about to load a save or start over: forget everything about what is
		// playing, without touching the player, who is being torn down.
		virtual void Reset() = 0;
	};

	// Plays nothing and logs what it would have played: lets the whole decision path run
	// in-game before an engine backend exists, and isolates problems when one does.
	class LogBackend final : public AnimBackend
	{
	public:
		[[nodiscard]] std::string_view Name() const noexcept override { return "log"; }
		[[nodiscard]] bool ReplacesVanilla() const noexcept override { return false; }
		bool Play(const PlayRequest& a_request) override;
		void Stop() override;
		void Reset() override { _playing = false; }

	private:
		bool _playing{ false };
	};
}
