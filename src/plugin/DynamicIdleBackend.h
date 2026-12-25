#pragma once

#include "EngineProbe.h"

#include "anim/AnimBackend.h"
#include "anim/ClipTimer.h"

namespace rcats::plugin
{
	// Plays rule clips through FO4's dynamic idles.
	//
	// What the engine does (how vanilla plays an arbitrary .hkx without a behavior-graph
	// edit): an IDLE form whose animation event starts with "dyn_" sends that event to the
	// actor's behavior graph, and the graph's dynamic-idle state loads the clip named in the
	// form's animation file field. So we make one runtime IDLE per clip, copy the event and
	// behavior graph from a vanilla dyn_ idle (the template), point it at our clip, and start
	// it the same way Papyrus Actor.PlayIdle does: AIProcess::SetupSpecialIdle.
	//
	// Threading: Play/Stop arrive on input threads and Reset on the loading thread; everything that
	// touches the game runs on the main thread (MainThread.h), so the idle cache is locked. Forms are created on first
	// use and dropped when a save loads, because the engine may clear out runtime forms then.
	class DynamicIdleBackend final : public anim::AnimBackend
	{
	public:
		DynamicIdleBackend(const AnimEngineSupport& a_support, std::string a_templateEditorID);

		[[nodiscard]] std::string_view Name() const noexcept override { return "idle"; }
		[[nodiscard]] bool ReplacesVanilla() const noexcept override { return _ready; }
		bool Play(const anim::PlayRequest& a_request) override;
		void Stop() override;
		void Reset() override;

		// At kGameDataReady, after ProbeAnimData: finds the template idle. Until this
		// succeeds, Play returns false (vanilla plays).
		bool OnGameDataReady();

		// Every frame, with Input's clock: ends clips that can't end themselves.
		void OnFrame(double a_now, bool a_paused);

	private:
		// a_held: the clip has to last until Stop, so it's played through a looping event.
		void PlayNow(const std::string& a_clip, const std::string& a_ruleName, bool a_held);
		// a_clip: the number of the clip to end, or nothing for whichever plays.
		void StopNow(std::optional<std::uint32_t> a_clip = std::nullopt);
		// Which of the graph's states plays the clip.
		enum class State : std::uint8_t { kFirst, kSecond, kHeld };
		RE::TESIdleForm* GetOrCreateIdle(const std::string& a_clip, State a_state);

		const AnimEngineSupport& _support;
		std::string _templateEditorID;
		RE::TESIdleForm* _template{ nullptr };  // set before _ready, then read-only
		RE::TESIdleForm* _secondTemplate{ nullptr };  // same; null = none found, only _template is used
		RE::TESIdleForm* _heldTemplate{ nullptr };  // same; null = none found, use _template
		std::atomic<bool> _ready{ false };
		std::atomic<std::uint32_t> _epoch{ 0 };  // bumped by Reset; tasks queued before it do nothing
		std::atomic<bool> _warnedNotReady{ false };
		std::mutex _idlesLock;
		std::map<std::pair<std::string, State>, RE::TESIdleForm*> _idles;  // guarded by _idlesLock
		State _lastState{ State::kHeld };  // of the last clip started; guarded by _idlesLock
		// Of the last clip that needs us to end it (held, or in the second state). Same lock.
		std::string _endFile;  // the engine's active file right after it started
		std::chrono::steady_clock::time_point _endSince;  // when that was
		anim::ClipTimer _endTimer;  // second state only
		std::uint32_t _clipNumber{ 0 };  // of the last clip started, so a late stop can't hit the next one
	};
}
