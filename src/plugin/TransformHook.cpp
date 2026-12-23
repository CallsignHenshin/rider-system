#include "PCH.h"

#include "TransformHook.h"

#include "EngineIDs.h"
#include "InputSink.h"
#include "PlayerContext.h"
#include "SafeID.h"

#include "anim/AnimReplacer.h"
#include "core/Log.h"
#include "transform/TransformScript.h"

namespace rcats::plugin
{
	namespace
	{
		using namespace transform;

		// Relative to the game's working directory, like the other INIs.
		constexpr auto kSetupPath = "Data/F4SE/Plugins/R-CATS_Transform.ini";

		using PerformInputProcessing_t = void (*)(RE::BSInputEventReceiver*, const RE::InputEvent*);
		PerformInputProcessing_t g_original{ nullptr };           // MenuControls
		PerformInputProcessing_t g_favoritesOriginal{ nullptr };  // FavoritesManager

		EventBus* g_bus{ nullptr };
		KeyList g_keys;
		std::function<bool()> g_isBlocking;
		bool g_dataReady{ false };

		// Guards everything below. Input runs on job threads, tasks on others.
		std::mutex g_lock;
		TransformSetup g_setup;
		Sequencer g_sequencer;
		std::unordered_map<std::uint32_t, ChordGate> g_gates;  // one per bound key
		std::chrono::steady_clock::time_point g_lastFrame;
		std::atomic<std::uint32_t> g_epoch{ 0 };  // bumped by Reset; tasks queued before it do nothing

		// What the suit pushed off, to put back afterwards. The instance data tells two copies of
		// the same item with different mods apart. Not saved: after a load it is simply unknown.
		struct WornItem
		{
			RE::TESBoundObject* object;
			RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
		};
		std::vector<WornItem> g_outfit;

		RE::PlayerCharacter* Player() noexcept
		{
			const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
			return slot ? *reinterpret_cast<RE::PlayerCharacter* const*>(*slot) : nullptr;
		}

		RE::TESForm* Lookup(const FormRef& a_ref)
		{
			auto* data = RE::TESDataHandler::GetSingleton();
			const auto id = data ? data->LookupFormID(a_ref.id, a_ref.plugin) : 0;
			if (id == 0) return nullptr;
			using FormMap = RE::BSTHashMap<std::uint32_t, RE::TESForm*>;
			const auto mapSlot = TryAddress(ids::TESForm_AllForms);
			const auto lockAddress = TryAddress(ids::TESForm_AllFormsMapLock);
			const auto map = mapSlot ? *reinterpret_cast<FormMap* const*>(*mapSlot) : nullptr;
			if (!map || !lockAddress) return nullptr;
			RE::BSAutoReadLock lock{ reinterpret_cast<RE::BSReadWriteLock*>(*lockAddress) };
			const auto it = map->find(id);
			return it != map->end() ? it->second : nullptr;
		}

		template <class T>
		T* Lookup(const FormRef& a_ref)
		{
			auto* form = Lookup(a_ref);
			return form ? form->As<T>() : nullptr;
		}

		RE::TBO_InstanceData* InstanceOf(const RE::BGSInventoryItem::Stack& a_stack)
		{
			const auto* extra = a_stack.extra ? a_stack.extra->GetByType<RE::ExtraInstanceData>() : nullptr;
			return extra ? extra->data.get() : nullptr;
		}

		// Calls a_visit(object, stack, stack index) for each armor stack the player has.
		template <class F>
		void ForEachArmor(RE::PlayerCharacter& a_player, F a_visit)
		{
			auto* list = a_player.inventoryList;
			if (!list) return;
			RE::BSAutoReadLock lock{ list->rwLock };
			for (auto& item : list->data) {
				if (!item.object || item.object->GetFormType() != RE::ENUM_FORM_ID::kARMO) continue;
				std::uint32_t index = 0;
				for (auto* stack = item.stackData.get(); stack; stack = stack->nextStack.get(), ++index) {
					a_visit(*item.object, *stack, index);
				}
			}
		}

		struct Presence
		{
			bool owned{ false };
			bool worn{ false };
			std::uint32_t stackID{ 0 };
		};
		Presence Find(RE::PlayerCharacter& a_player, const RE::TESForm* a_object)
		{
			Presence found;
			ForEachArmor(a_player, [&](RE::TESBoundObject& a_item, RE::BGSInventoryItem::Stack& a_stack, std::uint32_t a_index) {
				if (&a_item != a_object || found.worn) return;
				if (!found.owned || a_stack.IsEquipped()) found.stackID = a_index;
				found.owned = true;
				found.worn = a_stack.IsEquipped();
			});
			return found;
		}

		// Queued, as Papyrus EquipItem / UnequipItem do: like Papyrus, tasks run on worker threads.
		void Equip(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_object, RE::TBO_InstanceData* a_instance, std::uint32_t a_stackID)
		{
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				const RE::BGSObjectInstance instance{ a_object, a_instance };
				manager->EquipObject(&a_player, instance, a_stackID, 1, nullptr, true, true, false, false, false);
			}
		}
		void Unequip(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_object)
		{
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				const RE::BGSObjectInstance instance{ a_object, nullptr };
				manager->UnequipObject(&a_player, &instance, 1, nullptr, 0xFFFFFFFF, true, true, false, false, nullptr);
			}
		}

		void SuitOn(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_suit)
		{
			const auto suit = Find(a_player, a_suit);
			if (!suit.owned || suit.worn) {
				log::Warn("Transform: the suit is {}", suit.worn ? "already on" : "not in the player's inventory");
				return;
			}
			std::vector<WornItem> outfit;
			ForEachArmor(a_player, [&](RE::TESBoundObject& a_item, RE::BGSInventoryItem::Stack& a_stack, std::uint32_t) {
				if (a_stack.IsEquipped()) {
					outfit.push_back({ &a_item, RE::BSTSmartPointer<RE::TBO_InstanceData>{ InstanceOf(a_stack) } });
				}
			});
			log::Info("Transform: suit on; remembering {} worn item(s)", outfit.size());
			{
				const std::scoped_lock lock{ g_lock };
				g_outfit = std::move(outfit);
			}
			Equip(a_player, a_suit, nullptr, suit.stackID);
		}

		void SuitOff(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_suit)
		{
			std::vector<WornItem> outfit;
			{
				const std::scoped_lock lock{ g_lock };
				outfit = std::exchange(g_outfit, {});
			}
			Unequip(a_player, a_suit);

			int restored = 0;
			int kept = 0;
			for (const auto& worn : outfit) {
				if (worn.object == a_suit) continue;
				std::optional<std::uint32_t> stackID;
				bool stillWorn = false;
				ForEachArmor(a_player, [&](RE::TESBoundObject& a_item, RE::BGSInventoryItem::Stack& a_stack, std::uint32_t a_index) {
					if (&a_item != worn.object || InstanceOf(a_stack) != worn.instance.get()) return;
					stillWorn |= a_stack.IsEquipped();
					if (!stackID) stackID = a_index;
				});
				if (stackID && !stillWorn) {
					Equip(a_player, worn.object, worn.instance.get(), *stackID);
					++restored;
				} else if (stillWorn) {
					++kept;
				}
			}
			log::Info("Transform: suit off; put back {} item(s), {} had stayed on", restored, kept);
		}

		void PlaySoundFile(const std::string& a_file)
		{
			auto* audio = RE::BSAudioManager::GetSingleton();
			if (!audio) return;
			// The game's own calls with a loose file pass a path starting at "sound\", and these
			// flags and priority (seen in AE 1.11.240's callers of GetSoundHandleByFile).
			const RE::BSResource::ID id{ a_file.c_str() };
			RE::BSSoundHandle handle;
			audio->GetSoundHandleByFile(handle, id, 0x91, 0x80);
			if (!handle.IsValid() || !handle.Play()) {
				log::Warn("Transform: the game would not play {}", a_file);
			}
		}

		void RunStep(const Step& a_step, const std::optional<FormRef>& a_suit)
		{
			auto* player = Player();
			if (!player) return;
			const auto missing = [&]() {
				log::Warn("Transform: {} {}:{:X} not found or the wrong type", ToString(a_step.kind), a_step.form.plugin, a_step.form.id);
			};
			log::Debug("Transform: {:.2f} s {}", a_step.time, ToString(a_step.kind));
			switch (a_step.kind) {
			case StepKind::kSound:
				PlaySoundFile(a_step.file);
				break;
			case StepKind::kShader:
				if (auto* shader = Lookup<RE::TESEffectShader>(a_step.form)) player->ApplyEffectShader(shader, a_step.seconds);
				else missing();
				break;
			case StepKind::kArt:
				if (auto* art = Lookup<RE::BGSArtObject>(a_step.form)) player->ApplyArtObject(art, a_step.seconds);
				else missing();
				break;
			case StepKind::kScreen:
				if (auto* mod = Lookup<RE::TESImageSpaceModifier>(a_step.form)) RE::ImageSpaceModifierInstanceForm::Trigger(mod, 1.0f, nullptr);
				else missing();
				break;
			case StepKind::kSuitOn:
			case StepKind::kSuitOff:
				if (auto* suit = a_suit ? Lookup<RE::TESObjectARMO>(*a_suit) : nullptr) {
					a_step.kind == StepKind::kSuitOn ? SuitOn(*player, suit) : SuitOff(*player, suit);
				} else {
					log::Warn("Transform: the suit's plugin or form was not found");
				}
				break;
			}
		}

		void LoadSetup()  // g_lock held
		{
			std::ifstream file{ kSetupPath, std::ios::binary };
			if (!file) {
				log::Info("Transform: {} not found; nothing to transform into", kSetupPath);
				g_setup = {};
				return;
			}
			std::stringstream text;
			text << file.rdbuf();
			auto loaded = ParseTransformSetup(text.str());
			for (const auto& warning : loaded.warnings) {
				log::Warn("Transform: R-CATS_Transform.ini {}", warning);
			}
			g_setup = std::move(loaded.setup);
		}

		bool GamePaused()
		{
			const auto* ui = RE::UI::GetSingleton();
			return !ui || ui->GameIsPaused();
		}

		// In a fight, or hostiles close enough that the game would refuse to let you wait or travel.
		bool EnemiesNear(const RE::PlayerCharacter& a_player)
		{
			if (a_player.IsInCombat()) return true;
			const auto lists = TryAddress(ids::ProcessLists_Singleton);
			const auto check = TryAddress(ids::ProcessLists_AreHostileActorsNear);
			auto* processLists = lists ? *reinterpret_cast<RE::ProcessLists* const*>(*lists) : nullptr;
			if (!processLists || !check) return true;  // can't tell: the quick one is safe anywhere
			using func_t = bool (*)(RE::ProcessLists*, void*);
			return reinterpret_cast<func_t>(*check)(processLists, nullptr);
		}

		// A new press of the button while Block is held: is it ours? g_lock held.
		bool Claims()
		{
			if (!g_dataReady || !g_isBlocking() || GamePaused() || !g_setup.Usable()) return false;
			auto* player = Player();
			if (!player) return false;
			const auto* belt = Lookup(*g_setup.belt);
			const auto* suit = Lookup(*g_setup.suit);
			// The suit alone is enough to change back, so nobody is stuck in it without the belt.
			if (!(belt && Find(*player, belt).worn) && !(suit && Find(*player, suit).worn)) return false;
			anim::AnimContext context;
			ReadPlayerContext(context);
			if (!context.canPlay) {
				log::Debug("Transform: not now (weapon away, not third person, power armor, or staggered)");
				return false;
			}
			return true;
		}

		// Starts the sequence for what the player is wearing; returns its clip. g_lock held.
		std::string Begin()
		{
			if (g_sequencer.Active()) {
				log::Debug("Transform: already changing");
				return {};
			}
			LoadSetup();  // so effects and timing can be tuned without restarting the game
			auto* player = Player();
			const auto* suit = g_setup.Usable() ? Lookup(*g_setup.suit) : nullptr;
			const auto state = player && suit ? Find(*player, suit) : Presence{};
			if (!state.owned) {
				log::Warn("Transform: the suit is not in the player's inventory (or its plugin isn't loaded)");
				return {};
			}
			const bool enemies = EnemiesNear(*player);
			const auto& sequence = g_setup.Pick(state.worn, enemies);
			log::Info("Transform: {} ({} steps, enemies near: {})",
				&sequence == &g_setup.revert ? "revert" : &sequence == &g_setup.henshin ? "henshin" : "full henshin",
				sequence.steps.size(), enemies);
			g_lastFrame = std::chrono::steady_clock::now();
			g_sequencer.Start(sequence);
			return sequence.clip;
		}

		void OnFrame()
		{
			const std::scoped_lock lock{ g_lock };
			if (!g_sequencer.Active()) return;
			const auto now = std::chrono::steady_clock::now();
			const std::chrono::duration<double> passed = now - std::exchange(g_lastFrame, now);
			if (GamePaused()) return;
			// A long gap is a hitch or a load, during which the animation didn't move either.
			g_sequencer.Advance(std::min(passed.count(), 0.1), [](const Step& a_step) {
				if (const auto tasks = F4SE::GetTaskInterface()) {
					tasks->AddTask([step = a_step, suit = g_setup.suit, epoch = g_epoch.load()]() {
						if (epoch == g_epoch) RunStep(step, suit);
					});
				}
			});
		}

		// True if the game must not see this event.
		bool OnEvent(const RE::InputEvent& a_event)
		{
			const auto button = a_event.As<RE::ButtonEvent>();
			const auto code = button ? ToFlatKeyCode(*button) : std::nullopt;
			if (!code || std::ranges::find(g_keys, *code) == g_keys.end()) return false;

			std::string clip;
			{
				const std::scoped_lock lock{ g_lock };
				switch (g_gates[*code].OnSample({ button->QPressed(), button->QHeldDownSecs(), button->timeCode }, &Claims)) {
				case ChordGate::Verdict::kPass: return false;
				case ChordGate::Verdict::kSwallow: return true;
				case ChordGate::Verdict::kTrigger: clip = Begin(); break;
				}
			}
			if (!clip.empty()) {
				g_bus->Publish(anim::AnimRequest{ anim::Slot::kIdle, input::Direction::kNeutral, clip, "Transform", InputSink::Now() });
			}
			return true;
		}

		void ProcessWithoutOurs(PerformInputProcessing_t a_original, RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_head)
		{
			// Take our events out of this frame's list for this receiver's turn, then put them back:
			// other receivers (the player's controls, our own Input layer) still get them.
			auto* head = const_cast<RE::InputEvent*>(a_head);
			std::vector<std::pair<RE::InputEvent*, RE::InputEvent*>> changed;  // event, its real next
			RE::InputEvent* previous = nullptr;
			for (auto* event = head; event;) {
				auto* next = event->next;
				if (OnEvent(*event)) {
					if (previous) {
						changed.emplace_back(previous, previous->next);
						previous->next = next;
					} else {
						head = next;
					}
				} else {
					previous = event;
				}
				event = next;
			}
			a_original(a_this, head);
			for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
				it->first->next = it->second;
			}
		}

		void MenuControlsPerformInputProcessing(RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_head)
		{
			OnFrame();
			ProcessWithoutOurs(g_original, a_this, a_head);
		}

		void FavoritesPerformInputProcessing(RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_head)
		{
			ProcessWithoutOurs(g_favoritesOriginal, a_this, a_head);
		}

		// CommonLibF4's wrappers end the game if an ID is missing, so check every one they use.
		bool EngineReady()
		{
			const std::pair<std::string_view, const REL::ID&> needed[]{
				{ "ActorEquipManager singleton", ids::ActorEquipManager_Singleton },
				{ "EquipObject", ids::ActorEquipManager_EquipObject },
				{ "UnequipObject", ids::ActorEquipManager_UnequipObject },
				{ "BGSObjectInstance", ids::BGSObjectInstance_ctor },
				{ "ApplyArtObject", ids::TESObjectREFR_ApplyArtObject },
				{ "ApplyEffectShader", ids::TESObjectREFR_ApplyEffectShader },
				{ "ImageSpaceModifier Trigger", ids::ImageSpaceModifier_Trigger },
				{ "BSAudioManager singleton", ids::BSAudioManager_Singleton },
				{ "GetSoundHandleByFile", ids::BSAudioManager_GetSoundHandleByFile },
				{ "BSSoundHandle::Play", ids::BSSoundHandle_Play },
				{ "BSSoundHandle::IsValid", ids::BSSoundHandle_IsValid },
				{ "BSResource::ID::GenerateFromPath", ids::BSResourceID_GenerateFromPath },
				{ "TESDataHandler singleton", ids::TESDataHandler_Singleton },
				{ "UI singleton", ids::UI_Singleton },
				{ "form map", ids::TESForm_AllForms },
				{ "form map lock", ids::TESForm_AllFormsMapLock },
				{ "lock_read", ids::BSReadWriteLock_LockRead },
				{ "player singleton", ids::PlayerCharacter_Singleton },
			};
			bool ok = true;
			for (const auto& [name, id] : needed) {
				if (!TryAddress(id)) {
					log::Warn("Transform: {} (ID {}) not found on this runtime", name, id.id());
					ok = false;
				}
			}
			return ok;
		}
	}

	bool InstallTransform(EventBus& a_bus, const InputConfig& a_input, std::function<bool()> a_isBlocking)
	{
		if (g_original) return true;
		if (a_input.transform.empty()) {
			log::Info("Transform: no button bound ([Input] Transform); off");
			return false;
		}
		if (!EngineReady()) {
			log::Warn("Transform: off on this runtime");
			return false;
		}
		// VTABLE::MenuControls[0] starts with BSInputEventReceiver, like PlayerControls.
		const auto& id = RE::VTABLE::MenuControls[0];
		const auto vtable = TryAddress(id);
		if (!vtable) {
			log::Warn("Transform: MenuControls vtable (ID {}) not found on this runtime; off", id.id());
			return false;
		}
		g_bus = &a_bus;
		g_keys = a_input.transform;
		g_isBlocking = std::move(a_isBlocking);
		REL::Relocation<std::uintptr_t> vtbl{ *vtable };
		g_original = reinterpret_cast<PerformInputProcessing_t>(vtbl.write_vfunc(0, &MenuControlsPerformInputProcessing));
		log::Info("Transform: hooked MenuControls::PerformInputProcessing (vtable ID {})", id.id());

		// Without this one transforming still works, but favorites opens as well.
		const auto& favoritesID = RE::VTABLE::FavoritesManager[0];
		if (const auto favorites = TryAddress(favoritesID)) {
			REL::Relocation<std::uintptr_t> favoritesVtbl{ *favorites };
			g_favoritesOriginal = reinterpret_cast<PerformInputProcessing_t>(favoritesVtbl.write_vfunc(0, &FavoritesPerformInputProcessing));
			log::Info("Transform: hooked FavoritesManager::PerformInputProcessing (vtable ID {})", favoritesID.id());
		} else {
			log::Warn("Transform: FavoritesManager vtable (ID {}) not found; the button will also open favorites", favoritesID.id());
		}
		return true;
	}

	void TransformDataReady()
	{
		if (!g_original) return;
		const std::scoped_lock lock{ g_lock };
		LoadSetup();
		g_dataReady = true;
		if (!g_setup.Usable()) {
			log::Info("Transform: no belt and suit set in R-CATS_Transform.ini; the button is left alone");
			return;
		}
		const auto found = [](const FormRef& a_ref) { return Lookup<RE::TESObjectARMO>(a_ref) ? "found" : "NOT found (plugin off, or wrong ID)"; };
		log::Info("Transform: belt {}, suit {}", found(*g_setup.belt), found(*g_setup.suit));
	}

	void ResetTransform()
	{
		++g_epoch;
		const std::scoped_lock lock{ g_lock };
		g_sequencer.Cancel();
		g_outfit.clear();
	}
}
