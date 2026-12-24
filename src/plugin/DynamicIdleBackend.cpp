#include "PCH.h"

#include "DynamicIdleBackend.h"

#include "EngineIDs.h"
#include "SafeID.h"

#include "anim/HeldClip.h"
#include "core/Log.h"
#include "core/Text.h"

namespace rcats::plugin
{
	namespace
	{
		std::string_view View(const RE::BSFixedString& a_str) noexcept
		{
			const char* c = a_str.c_str();
			return c ? std::string_view{ c } : std::string_view{};
		}

		bool StartsWithIgnoreCase(std::string_view a_text, std::string_view a_prefix) noexcept
		{
			return a_text.size() >= a_prefix.size() && text::EqualsIgnoreCase(a_text.substr(0, a_prefix.size()), a_prefix);
		}

		bool ContainsIgnoreCase(std::string_view a_text, std::string_view a_needle) noexcept
		{
			if (a_needle.size() > a_text.size()) return false;
			for (std::size_t i = 0; i + a_needle.size() <= a_text.size(); ++i) {
				if (text::EqualsIgnoreCase(a_text.substr(i, a_needle.size()), a_needle)) return true;
			}
			return false;
		}

		bool IsDynamicIdle(const RE::TESIdleForm& a_idle) noexcept
		{
			return StartsWithIgnoreCase(View(a_idle.animEventName), "dyn_");
		}

		// Higher is a better template. RaiderRootBehavior is the human third-person graph, and
		// dyn_Activation on it is what most vanilla one-shot idles use (55 of the 235 dyn_
		// records in Fallout4.esm, including the 3rd-person stimpak and player outro ones).
		int TemplateScore(const RE::TESIdleForm& a_idle) noexcept
		{
			int score = 0;
			const auto graph = View(a_idle.behaviorGraphName);
			const auto event = View(a_idle.animEventName);
			if (ContainsIgnoreCase(graph, "RaiderRoot")) score += 4;
			if (text::EqualsIgnoreCase(event, "dyn_Activation")) score += 2;
			if (ContainsIgnoreCase(event, "Loop")) score -= 1;
			return score;
		}

		// For held clips: the same graph's event that loops its clip until the idle is stopped.
		bool IsHeldTemplate(const RE::TESIdleForm& a_idle) noexcept
		{
			return ContainsIgnoreCase(View(a_idle.behaviorGraphName), "RaiderRoot") &&
			       text::EqualsIgnoreCase(View(a_idle.animEventName), "dyn_ActivationLoop");
		}

		// A copy of dyn_Activation's state, to start a clip while that one is busy: see UseSecondState.
		bool IsSecondTemplate(const RE::TESIdleForm& a_idle) noexcept
		{
			return ContainsIgnoreCase(View(a_idle.behaviorGraphName), "RaiderRoot") &&
			       text::EqualsIgnoreCase(View(a_idle.animEventName), "dyn_ActivationNoTransition");
		}

		RE::PlayerCharacter* Player() noexcept
		{
			const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
			return slot ? *reinterpret_cast<RE::PlayerCharacter* const*>(*slot) : nullptr;
		}

		// Every loaded IDLE form, or nullopt if the global form map can't be trusted here.
		// TESDataHandler's per-type array for IDLE stays empty (0 entries in-game on AE,
		// 2026-12-21, against 3025 IDLE records in Fallout4.esm), so we walk the form map.
		std::optional<std::vector<RE::TESIdleForm*>> CollectIdles()
		{
			const auto mapSlot = TryAddress(ids::TESForm_AllForms);
			const auto lockAddress = TryAddress(ids::TESForm_AllFormsMapLock);
			if (!mapSlot || !lockAddress || !TryAddress(ids::BSReadWriteLock_LockRead)) {
				log::Warn("Anim[idle]: global form map not found on this runtime");
				return std::nullopt;
			}
			using FormMap = RE::BSTHashMap<std::uint32_t, RE::TESForm*>;
			const auto map = *reinterpret_cast<FormMap* const*>(*mapSlot);
			if (!map) {
				log::Warn("Anim[idle]: global form map is null");
				return std::nullopt;
			}

			std::vector<RE::TESIdleForm*> idles;
			bool playerFound = false;
			{
				RE::BSAutoReadLock lock{ reinterpret_cast<RE::BSReadWriteLock*>(*lockAddress) };
				// Form 0x14 is always the player: proves this is the form map and that its
				// layout is the one we were compiled against, before we walk it.
				const auto it = map->find(0x14u);
				playerFound = it != map->end() && it->second == Player();
				if (playerFound) {
					for (const auto& [id, form] : *map) {
						if (form && form->GetFormType() == RE::ENUM_FORM_ID::kIDLE) {
							idles.push_back(static_cast<RE::TESIdleForm*>(form));
						}
					}
				}
			}
			if (!playerFound) {
				log::Warn("Anim[idle]: form 0x14 in the global form map is not the player; not using it");
				return std::nullopt;
			}
			// Hash order varies; sort so the automatic template is the same every session.
			std::ranges::sort(idles, {}, [](const RE::TESIdleForm* a_idle) { return a_idle->GetFormID(); });
			return idles;
		}
	}

	DynamicIdleBackend::DynamicIdleBackend(const AnimEngineSupport& a_support, std::string a_templateEditorID) :
		_support(a_support),
		_templateEditorID(std::move(a_templateEditorID))
	{}

	bool DynamicIdleBackend::OnGameDataReady()
	{
		_ready = false;
		if (!_support.Ready()) {
			log::Warn("Anim[idle]: engine checks failed; replacement clips will not play (vanilla plays)");
			return false;
		}
		const auto idles = CollectIdles();
		if (!idles) {
			log::Warn("Anim[idle]: can't look up vanilla idles; replacement clips will not play");
			return false;
		}

		// Survey the vanilla dyn_ idles: what events and graphs exist, so the template choice
		// is informed rather than guessed. Grouped by (event, graph), one example each.
		struct Group { std::string example; int count{ 0 }; };
		std::map<std::pair<std::string, std::string>, Group> groups;
		RE::TESIdleForm* named = nullptr;
		RE::TESIdleForm* best = nullptr;
		_heldTemplate = nullptr;
		_secondTemplate = nullptr;
		int bestScore = std::numeric_limits<int>::min();

		for (auto* idle : *idles) {
			if (!IsDynamicIdle(*idle)) {
				continue;
			}
			const std::string_view editorID = idle->GetFormEditorID() ? idle->GetFormEditorID() : "";
			auto& g = groups[{ std::string(View(idle->animEventName)), std::string(View(idle->behaviorGraphName)) }];
			if (g.count++ == 0) {
				g.example = editorID;
			}
			if (!_templateEditorID.empty() && text::EqualsIgnoreCase(editorID, _templateEditorID)) {
				named = idle;
			}
			if (!_heldTemplate && IsHeldTemplate(*idle)) {
				_heldTemplate = idle;
			}
			if (!_secondTemplate && IsSecondTemplate(*idle)) {
				_secondTemplate = idle;
			}
			if (const auto score = TemplateScore(*idle); score > bestScore) {
				bestScore = score;
				best = idle;
			}
		}

		log::Info("Anim[idle]: {} IDLE forms, {} dyn_ event/graph combinations", idles->size(), groups.size());
		std::size_t shown = 0;
		for (const auto& [key, g] : groups) {
			if (++shown > 40) {
				log::Debug("Anim[idle]:   ... {} more", groups.size() - 40);
				break;
			}
			log::Debug("Anim[idle]:   event '{}' graph '{}' x{} (e.g. {})", key.first, key.second, g.count, g.example);
		}

		if (!_templateEditorID.empty() && !named) {
			log::Warn("Anim[idle]: IdleTemplate '{}' is not a dyn_ idle; choosing automatically", _templateEditorID);
		}
		_template = named ? named : best;
		if (!_template) {
			log::Warn("Anim[idle]: no dyn_ idle found to copy; replacement clips will not play");
			return false;
		}
		log::Info("Anim[idle]: template {} (event '{}', graph '{}', file '{}')",
			_template->GetFormEditorID() ? _template->GetFormEditorID() : "?", View(_template->animEventName),
			View(_template->behaviorGraphName), View(_template->animFileName));
		if (_heldTemplate) {
			log::Info("Anim[idle]: template for held clips {} (event '{}')",
				_heldTemplate->GetFormEditorID() ? _heldTemplate->GetFormEditorID() : "?", View(_heldTemplate->animEventName));
		} else {
			log::Warn("Anim[idle]: no looping dyn_ idle found; held clips will play once");
		}
		if (_secondTemplate && text::EqualsIgnoreCase(View(_secondTemplate->animEventName), View(_template->animEventName))) {
			_secondTemplate = nullptr;
		}
		if (_secondTemplate) {
			log::Info("Anim[idle]: template for a clip over another {} (event '{}')",
				_secondTemplate->GetFormEditorID() ? _secondTemplate->GetFormEditorID() : "?", View(_secondTemplate->animEventName));
		} else {
			log::Warn("Anim[idle]: no second dyn_ state found; a clip started over another may not show");
		}
		_ready = true;
		return true;
	}

	bool DynamicIdleBackend::Play(const anim::PlayRequest& a_request)
	{
		if (!_ready) {
			if (!_warnedNotReady.exchange(true)) {
				log::Warn("Anim[idle]: not ready (engine checks or template failed); vanilla plays");
			}
			return false;
		}
		const bool held = a_request.slot == anim::Slot::kBlock;
		if (held && !_support.cancelIdleLoad) {
			return false;  // a quick tap could leave it looping
		}
		const auto tasks = F4SE::GetTaskInterface();
		if (!tasks) {
			return false;
		}
		tasks->AddTask([this, epoch = _epoch.load(), clip = a_request.clip, rule = a_request.ruleName, held]() {
			if (epoch == _epoch) {
				PlayNow(clip, rule, held);
			}
		});
		return true;
	}

	void DynamicIdleBackend::Stop()
	{
		const auto tasks = F4SE::GetTaskInterface();
		if (!tasks || !_support.cancelIdleLoad) {
			return;
		}
		// Tasks run in the order they were queued, so a quick tap still plays before it stops.
		tasks->AddTask([this, epoch = _epoch.load()]() {
			if (epoch == _epoch) {
				StopNow();
			}
		});
	}

	void DynamicIdleBackend::Reset()
	{
		++_epoch;
		const std::scoped_lock lock{ _idlesLock };
		if (!_idles.empty()) {
			// Forgotten, not deleted: the engine may own or have freed them by the time it matters.
			log::Debug("Anim[idle]: dropping {} runtime idle(s) before the load", _idles.size());
			_idles.clear();
		}
	}

	void DynamicIdleBackend::StopNow()
	{
		auto* player = Player();
		auto* process = player ? player->currentProcess : nullptr;
		if (!process || !process->middleHigh) {
			return;
		}
		// IdleStop ends whatever dynamic idle is playing, so first make sure it's still ours.
		//
		// The graph says so: the looping state dyn_ActivationLoop enters turns bAnimationDriven on
		// for as long as it's active (a BSIsActiveModifier, in MeleeBehavior, MTBehavior and
		// WeaponBehavior alike). The player's stimpak goes through dyn_ActivationAllowMovement,
		// whose state doesn't. The idle's clip file can't tell them apart: in-game on AE
		// (2026-12-22) loadingDynamicIdleFilename still named our clip while the stimpak played.
		// It's still checked, since a different file does mean another idle. (currentIdle and
		// lastIdlePlayed are no use here: both stayed null for the player.)
		auto* high = process->high;
		const RE::BSFixedString active = high ? high->loadingDynamicIdleFilename : RE::BSFixedString{};
		std::string ours;
		std::chrono::steady_clock::time_point since;
		{
			const std::scoped_lock lock{ _idlesLock };
			ours = _heldFile;
			since = _heldSince;
		}
		const auto held = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since);
		bool flag = false;
		const std::optional<bool> loopFlag = player->GetGraphVariableImplBool("bAnimationDriven", flag) ? std::optional{ flag } : std::nullopt;
		log::Debug("Anim[idle]: release after {} ms, loop flag {}", held.count(), !loopFlag ? "unreadable" : *loopFlag ? "on" : "off");
		if (anim::HeldClipReplaced(loopFlag, held)) {
			log::Info("Anim[idle]: not stopping, the held clip was already replaced");
			return;
		}
		if (!active.empty() && !ours.empty() && !text::EqualsIgnoreCase(View(active), ours)) {
			log::Info("Anim[idle]: not stopping, another idle took over ({})", View(active));
			return;
		}

		// Release the file the way the engine's StopCurrentIdle does; if the clip hasn't loaded
		// yet, this also keeps it from starting after the stop.
		if (!active.empty()) {
			using CancelDynamicIdleLoad_t = bool (*)(RE::Actor*, const RE::BSFixedString&);
			reinterpret_cast<CancelDynamicIdleLoad_t>(_support.cancelIdleLoad)(player, high->loadingDynamicIdleFilename);
			high->loadingDynamicIdleFilename = "";
		}

		// Straight to the graph: see EngineIDs.h for why not AIProcess::StopCurrentIdle.
		const bool accepted = player->NotifyAnimationGraphImpl("IdleStop");
		if (accepted) {
			log::Info("Anim[idle]: stopped the held clip{}", active.empty() ? " (no active file recorded)" : "");
		} else if (active.empty()) {
			log::Debug("Anim[idle]: nothing to stop, the held clip had already ended");
		} else {
			log::Warn("Anim[idle]: the graph did not take IdleStop; the held clip may keep playing");
		}
	}

	RE::TESIdleForm* DynamicIdleBackend::GetOrCreateIdle(const std::string& a_clip, State a_state)
	{
		const std::scoped_lock lock{ _idlesLock };
		if (const auto it = _idles.find({ a_clip, a_state }); it != _idles.end()) {
			return it->second;
		}
		const auto table = TryAddress(ids::IFormFactory_Factories);
		if (!table) {
			return nullptr;
		}
		const auto factory = reinterpret_cast<RE::IFormFactory* const*>(*table)[std::to_underlying(RE::ENUM_FORM_ID::kIDLE)];
		auto* idle = factory ? static_cast<RE::TESIdleForm*>(factory->DoCreate()) : nullptr;
		if (!idle) {
			log::Warn("Anim[idle]: the IDLE factory returned nothing for {}", a_clip);
			return nullptr;
		}
		// No conditions and no parent: we pass testConditions = false and decide in our
		// own rules when the clip applies.
		const auto* source = a_state == State::kHeld && _heldTemplate     ? _heldTemplate :
		                     a_state == State::kSecond && _secondTemplate ? _secondTemplate : _template;
		idle->data = source->data;
		idle->behaviorGraphName = source->behaviorGraphName;
		idle->animEventName = source->animEventName;
		idle->animFileName = a_clip.c_str();
		_idles.emplace(std::pair{ a_clip, a_state }, idle);
		log::Debug("Anim[idle]: created runtime idle {:08X} ({}) for {}", idle->GetFormID(), View(idle->animEventName), a_clip);
		return idle;
	}

	void DynamicIdleBackend::PlayNow(const std::string& a_clip, const std::string& a_ruleName, bool a_held)
	{
		auto* player = Player();
		auto* process = player ? player->currentProcess : nullptr;
		// The player always runs the high process; a missing middle-high block means the
		// Actor layout isn't what we expect on this runtime, so don't call in.
		if (!process || !process->middleHigh) {
			log::Warn("Anim[idle]: player process not available; [{}] not played", a_ruleName);
			return;
		}
		auto state = a_held ? State::kHeld : State::kFirst;
		if (!a_held && _secondTemplate) {
			bool driven = false;
			const auto active = player->GetGraphVariableImplBool("bAnimationDriven", driven) ? std::optional{ driven } : std::nullopt;
			const std::scoped_lock lock{ _idlesLock };
			if (anim::UseSecondState(_lastState == State::kFirst, active)) state = State::kSecond;
		}
		auto* idle = GetOrCreateIdle(a_clip, state);
		if (!idle) {
			return;
		}

		// Same call Papyrus Actor.PlayIdle makes (CommonLibF4's AIProcess::PlayIdle), but
		// through our own verified address.
		using SetupSpecialIdle_t = bool (*)(RE::AIProcess*, RE::Actor&, RE::DEFAULT_OBJECT, RE::TESIdleForm*, bool, RE::TESObjectREFR*);
		const auto setupSpecialIdle = reinterpret_cast<SetupSpecialIdle_t>(_support.setupSpecialIdle);
		const bool started = setupSpecialIdle(process, *player, RE::DEFAULT_OBJECT::kActionIdle, idle, false, nullptr);
		if (started) {
			{
				const std::scoped_lock lock{ _idlesLock };
				_lastState = state;
			}
			if (a_held) {
				const std::scoped_lock lock{ _idlesLock };
				_heldSince = std::chrono::steady_clock::now();
				_heldFile = process->high ? View(process->high->loadingDynamicIdleFilename) : std::string_view{};
				log::Debug("Anim[idle]:   active file '{}'", _heldFile);
			}
			log::Info("Anim[idle]: playing [{}] {}{}", a_ruleName, a_clip, a_held ? " (held)" : state == State::kSecond ? " (over another clip)" : "");
		} else {
			log::Warn("Anim[idle]: the engine refused [{}] {} (actor busy or graph has no dynamic idle state)", a_ruleName, a_clip);
		}
	}
}
