#pragma once

#include "EngineProbe.h"

#include "anim/AnimBackend.h"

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
	// Threading: Play/Stop arrive on input threads; everything that touches the game runs in
	// an F4SE task. Tasks do not run on one fixed thread: in-game on AE (2026-12-21) they ran on
	// five different worker threads, so the idle cache is locked. Forms are created on first
	// use and kept for the session.
	class DynamicIdleBackend final : public anim::AnimBackend
	{
	public:
		DynamicIdleBackend(const AnimEngineSupport& a_support, std::string a_templateEditorID);

		[[nodiscard]] std::string_view Name() const noexcept override { return "idle"; }
		[[nodiscard]] bool ReplacesVanilla() const noexcept override { return _ready; }
		bool Play(const anim::PlayRequest& a_request) override;
		void Stop() override;

		// At kGameDataReady, after ProbeAnimData: finds the template idle. Until this
		// succeeds, Play returns false (vanilla plays).
		bool OnGameDataReady();

	private:
		void PlayNow(const std::string& a_clip, const std::string& a_ruleName);
		RE::TESIdleForm* GetOrCreateIdle(const std::string& a_clip);

		const AnimEngineSupport& _support;
		std::string _templateEditorID;
		RE::TESIdleForm* _template{ nullptr };  // set before _ready, then read-only
		std::atomic<bool> _ready{ false };
		std::atomic<bool> _warnedNotReady{ false };
		std::mutex _idlesLock;
		std::unordered_map<std::string, RE::TESIdleForm*> _idles;  // guarded by _idlesLock
	};
}
