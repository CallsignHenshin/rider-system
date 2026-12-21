#include "PCH.h"

#include "DynamicIdleBackend.h"

#include "EngineIDs.h"
#include "SafeID.h"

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
		const auto tasks = F4SE::GetTaskInterface();
		if (!tasks) {
			return false;
		}
		tasks->AddTask([this, clip = a_request.clip, rule = a_request.ruleName]() { PlayNow(clip, rule); });
		return true;
	}

	void DynamicIdleBackend::Stop()
	{
		// Only held (block) clips are stopped, and there are no block rules yet. Stopping a
		// dynamic idle cleanly is worked out with the first block clip (Phase 2 step 6).
		log::Debug("Anim[idle]: stop requested (not implemented yet; the clip plays out)");
	}

	RE::TESIdleForm* DynamicIdleBackend::GetOrCreateIdle(const std::string& a_clip)
	{
		const std::scoped_lock lock{ _idlesLock };
		if (const auto it = _idles.find(a_clip); it != _idles.end()) {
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
		idle->data = _template->data;
		idle->behaviorGraphName = _template->behaviorGraphName;
		idle->animEventName = _template->animEventName;
		idle->animFileName = a_clip.c_str();
		_idles.emplace(a_clip, idle);
		log::Debug("Anim[idle]: created runtime idle for {}", a_clip);
		return idle;
	}

	void DynamicIdleBackend::PlayNow(const std::string& a_clip, const std::string& a_ruleName)
	{
		auto* player = Player();
		auto* process = player ? player->currentProcess : nullptr;
		// The player always runs the high process; a missing middle-high block means the
		// Actor layout isn't what we expect on this runtime, so don't call in.
		if (!process || !process->middleHigh) {
			log::Warn("Anim[idle]: player process not available; [{}] not played", a_ruleName);
			return;
		}
		auto* idle = GetOrCreateIdle(a_clip);
		if (!idle) {
			return;
		}

		// Same call Papyrus Actor.PlayIdle makes (CommonLibF4's AIProcess::PlayIdle), but
		// through our own verified address.
		using SetupSpecialIdle_t = bool (*)(RE::AIProcess*, RE::Actor&, RE::DEFAULT_OBJECT, RE::TESIdleForm*, bool, RE::TESObjectREFR*);
		const auto setupSpecialIdle = reinterpret_cast<SetupSpecialIdle_t>(_support.setupSpecialIdle);
		const bool started = setupSpecialIdle(process, *player, RE::DEFAULT_OBJECT::kActionIdle, idle, false, nullptr);
		if (started) {
			log::Info("Anim[idle]: playing [{}] {}", a_ruleName, a_clip);
		} else {
			log::Warn("Anim[idle]: the engine refused [{}] {} (actor busy or graph has no dynamic idle state)", a_ruleName, a_clip);
		}
	}
}
