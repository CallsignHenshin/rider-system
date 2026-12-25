#include "PCH.h"

#include "TransformHook.h"

#include "EngineIDs.h"
#include "GameEffects.h"
#include "InputQueue.h"
#include "InputSink.h"
#include "MainThread.h"
#include "PlayerGuard.h"
#include "PlayerContext.h"
#include "SafeID.h"
#include "SuitBuff.h"

#include "anim/AnimReplacer.h"
#include "core/Log.h"
#include "transform/CameraPath.h"
#include "transform/TransformScript.h"

namespace rcats::plugin
{
	namespace
	{
		using namespace transform;

		// Relative to the game's working directory, like the other INIs.
		constexpr auto kSetupPath = "Data/F4SE/Plugins/R-CATS_Transform.ini";
		constexpr std::string_view kCameraPathFolder = "Data/F4SE/Plugins/R-CATS/CameraPaths/";

		using PerformInputProcessing_t = void (*)(RE::BSInputEventReceiver*, const RE::InputEvent*);
		PerformInputProcessing_t g_original{ nullptr };           // MenuControls
		PerformInputProcessing_t g_favoritesOriginal{ nullptr };  // FavoritesManager

		EventBus* g_bus{ nullptr };
		KeyList g_keys;
		std::function<bool()> g_isBlocking;
		bool g_dataReady{ false };
		std::atomic<const RE::TESForm*> g_suitForm{ nullptr };  // for WearsSuit; plugin forms are never freed
		bool g_guardHenshin{ false };  // [Transform] Invulnerable

		using ThirdPersonUpdate_t = void (*)(RE::TESCameraState*, RE::BSTSmartPointer<RE::TESCameraState>&);
		ThirdPersonUpdate_t g_cameraOriginal{ nullptr };  // ThirdPersonState

		// Guards everything below. Input runs on job threads, tasks on others.
		std::mutex g_lock;
		TransformSetup g_setup;
		Sequencer g_sequencer;
		CameraTrack g_camera;  // hand-written shots, or
		PathTrack g_path;      // a recorded path; never both
		float g_cameraHeading{ 0.0f };      // where the player faced at the start: shots don't turn with them
		double g_guardLeft{ 0.0 };  // seconds until the player can be hurt again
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

		// Lets the player take off, again, whatever of a_items is locked on (see Equip).
		int Unlock(RE::PlayerCharacter& a_player, const std::vector<RE::TESBoundObject*>& a_items)
		{
			for (auto* item : a_items) a_player.SetEquipStateLocked(item, false);
			return static_cast<int>(a_items.size());
		}

		// The locked armor worn in any slot a_new needs.
		std::vector<RE::TESBoundObject*> LockedUnder(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_new)
		{
			std::vector<RE::TESBoundObject*> locked;
			const auto* armor = a_new ? a_new->As<RE::TESObjectARMO>() : nullptr;
			if (!armor) return locked;
			ForEachArmor(a_player, [&](RE::TESBoundObject& a_item, RE::BGSInventoryItem::Stack& a_stack, std::uint32_t) {
				if (!a_stack.IsEquipped() || !a_stack.flags.any(RE::BGSInventoryItem::Stack::Flag::kEquipStateLocked)) return;
				const auto* worn = a_item.As<RE::TESObjectARMO>();
				if (worn && (worn->bipedModelData.bipedObjectSlots & armor->bipedModelData.bipedObjectSlots)) locked.push_back(&a_item);
			});
			return locked;
		}

		// Queued, as Papyrus EquipItem / UnequipItem do: like Papyrus, tasks run on worker threads.
		//
		// Never "forced": the engine hands that argument on to AddWornItem and then the inventory,
		// which marks the stack kEquipStateLocked, and the player can no longer take the item off
		// (traced in AE 1.11.240: EquipObject -> 2230478 -> AddWornItem 2230482 -> 2194166).
		// Unforced, the game refuses to push off locked armor instead, so callers unlock that first.
		void Equip(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_object, RE::TBO_InstanceData* a_instance, std::uint32_t a_stackID)
		{
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				const RE::BGSObjectInstance instance{ a_object, a_instance };
				manager->EquipObject(&a_player, instance, a_stackID, 1, nullptr, true, false, false, false, false);
			}
		}
		void Unequip(RE::PlayerCharacter& a_player, RE::TESBoundObject* a_object)
		{
			if (auto* manager = RE::ActorEquipManager::GetSingleton()) {
				const RE::BGSObjectInstance instance{ a_object, nullptr };
				manager->UnequipObject(&a_player, &instance, 1, nullptr, 0xFFFFFFFF, true, true, false, false, nullptr);
			}
		}

		// What the sequences put on and take off. The belts can be null: then they stay as they are.
		struct Gear
		{
			RE::TESBoundObject* suit{ nullptr };
			RE::TESBoundObject* belt{ nullptr };
			RE::TESBoundObject* beltOverSuit{ nullptr };
		};

		void SuitOn(RE::PlayerCharacter& a_player, const Gear& a_gear)
		{
			const auto suit = Find(a_player, a_gear.suit);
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
			// Versions before 2026-12-24 locked on whatever they put back; this also frees that.
			const int freed = Unlock(a_player, LockedUnder(a_player, a_gear.suit)) + Unlock(a_player, LockedUnder(a_player, a_gear.beltOverSuit));
			if (freed) log::Info("Transform: unlocked {} worn item(s) in the suit's way", freed);
			Equip(a_player, a_gear.suit, nullptr, suit.stackID);

			// Same slot as the regular belt, so equipping it takes that one off.
			if (!a_gear.beltOverSuit) return;
			if (const auto belt = Find(a_player, a_gear.beltOverSuit); !belt.owned) {
				log::Warn("Transform: the over-suit belt is not in the player's inventory; keeping the regular one");
			} else if (!belt.worn) {
				Equip(a_player, a_gear.beltOverSuit, nullptr, belt.stackID);
				log::Info("Transform: over-suit belt on");
			}
		}

		void SuitOff(RE::PlayerCharacter& a_player, const Gear& a_gear)
		{
			std::vector<WornItem> outfit;
			{
				const std::scoped_lock lock{ g_lock };
				outfit = std::exchange(g_outfit, {});
			}
			const bool swapBelt = a_gear.beltOverSuit && Find(a_player, a_gear.beltOverSuit).worn;
			// Saves made in a suit from before the fix still have it locked, which would block the outfit.
			Unlock(a_player, LockedUnder(a_player, a_gear.suit));
			Unlock(a_player, LockedUnder(a_player, a_gear.beltOverSuit));
			Unequip(a_player, a_gear.suit);
			if (swapBelt) Unequip(a_player, a_gear.beltOverSuit);

			bool beltBack = false;
			int restored = 0;
			int kept = 0;
			for (const auto& worn : outfit) {
				if (worn.object == a_gear.suit || worn.object == a_gear.beltOverSuit) continue;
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
					beltBack |= worn.object == a_gear.belt;
				} else if (stillWorn) {
					++kept;
				}
			}
			log::Info("Transform: suit off; put back {} item(s), {} had stayed on", restored, kept);
			// The outfit is forgotten when a save loads, but the belt is always known.
			if (swapBelt && !beltBack && a_gear.belt) {
				if (const auto belt = Find(a_player, a_gear.belt); belt.owned && !belt.worn) {
					Equip(a_player, a_gear.belt, nullptr, belt.stackID);
					log::Info("Transform: regular belt back on");
				}
			}
		}

		void RunStep(const Step& a_step, const std::optional<FormRef>& a_suit, const std::optional<FormRef>& a_belt, const std::optional<FormRef>& a_beltOverSuit)
		{
			auto* player = Player();
			if (!player) return;
			const auto missing = [&]() {
				log::Warn("Transform: {} {}:{:X} not found or the wrong type", ToString(a_step.kind), a_step.form.plugin, a_step.form.id);
			};
			log::Debug("Transform: {:.2f} s {}", a_step.time, ToString(a_step.kind));
			switch (a_step.kind) {
			case StepKind::kSound:
				if (!PlaySoundFile(a_step.file)) log::Warn("Transform: the game would not play {}", a_step.file);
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
					const Gear gear{ suit, a_belt ? Lookup<RE::TESObjectARMO>(*a_belt) : nullptr,
						a_beltOverSuit ? Lookup<RE::TESObjectARMO>(*a_beltOverSuit) : nullptr };
					if (a_beltOverSuit && !gear.beltOverSuit) log::Warn("Transform: the over-suit belt's plugin or form was not found");
					a_step.kind == StepKind::kSuitOn ? SuitOn(*player, gear) : SuitOff(*player, gear);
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
				g_suitForm = nullptr;
				return;
			}
			std::stringstream text;
			text << file.rdbuf();
			auto loaded = ParseTransformSetup(text.str());
			for (const auto& warning : loaded.warnings) {
				log::Warn("Transform: R-CATS_Transform.ini {}", warning);
			}
			g_setup = std::move(loaded.setup);
			SetSuitBuff(g_setup.buff);
			g_suitForm = g_setup.suit ? Lookup(*g_setup.suit) : nullptr;
		}

		// Null if there is none to play: the hand-written shots are used instead, if any.
		std::shared_ptr<const CameraPath> LoadCameraPath(const std::string& a_name)
		{
			if (a_name.empty()) return nullptr;
			const auto file = std::string(kCameraPathFolder) + a_name;
			std::ifstream stream{ file, std::ios::binary };
			if (!stream) {
				log::Warn("Transform: camera path {} not found", file);
				return nullptr;
			}
			std::stringstream text;
			text << stream.rdbuf();
			auto path = ParseCameraPath(text.str());
			if (!path) {
				log::Warn("Transform: can't use camera path {}: {}", file, path.error());
				return nullptr;
			}
			log::Info("Transform: camera path {} ({} frames, {:.2f} to {:.2f} s)", a_name, path->frames.size(), path->start, path->end);
			return std::make_shared<const CameraPath>(std::move(*path));
		}

		bool CameraActive()  // g_lock held
		{
			return g_camera.Active() || g_path.Active();
		}
		void CancelCamera()  // g_lock held
		{
			g_camera.Cancel();
			g_path.Cancel();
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
			if (!g_dataReady || GamePaused()) return false;
			// Mid-henshin the button is always ours, without Block: that is held back too.
			if (g_guardLeft > 0.0) return true;
			if (!g_isBlocking() || !g_setup.Usable()) return false;
			auto* player = Player();
			if (!player) return false;
			const auto* belt = Lookup(*g_setup.belt);
			const auto* suit = Lookup(*g_setup.suit);
			// Counts as the belt too, or taking the suit off by hand would leave you unable to transform.
			const auto* over = g_setup.beltOverSuit ? Lookup(*g_setup.beltOverSuit) : nullptr;
			// The suit alone is enough to change back, so nobody is stuck in it without the belt.
			if (!(belt && Find(*player, belt).worn) && !(over && Find(*player, over).worn) && !(suit && Find(*player, suit).worn)) return false;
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
			if (CameraActive()) {
				CancelCamera();
				log::Info("Transform: camera shots skipped");
				return {};
			}
			if (g_sequencer.Active() || g_guardLeft > 0.0) {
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
			double duration = sequence.Duration();
			if (g_cameraOriginal) {
				if (auto path = LoadCameraPath(sequence.cameraPath)) {
					duration = std::max({ duration, path->duration, path->end });
					g_path.Start(std::move(path));
				} else {
					g_camera.Start(sequence.camera);
				}
				g_cameraHeading = player->data.angle.z;
				g_lastFrame = std::chrono::steady_clock::now();  // reading the file is not play time
			}
			if (g_guardHenshin && &sequence != &g_setup.revert) {
				g_guardLeft = duration;
				SetPlayerGuard(g_guardLeft > 0.0);
			}
			return sequence.clip;
		}

		void OnFrame()
		{
			const std::scoped_lock lock{ g_lock };
			if (!g_sequencer.Active() && !CameraActive() && g_guardLeft <= 0.0) return;
			const auto now = std::chrono::steady_clock::now();
			const std::chrono::duration<double> passed = now - std::exchange(g_lastFrame, now);
			if (GamePaused()) return;
			// A long gap is a hitch or a load, during which the animation didn't move either.
			const double step = std::min(passed.count(), 0.1);
			g_camera.Advance(step);
			g_path.Advance(step);
			if (g_guardLeft > 0.0 && (g_guardLeft -= step) <= 0.0) SetPlayerGuard(false);
			g_sequencer.Advance(step, [](const Step& a_step) {
				PostToMain([step = a_step, suit = g_setup.suit, belt = g_setup.belt, over = g_setup.beltOverSuit, epoch = g_epoch.load()]() {
					if (epoch == g_epoch) RunStep(step, suit, belt, over);
				});
			});
		}

		// How far from a_view's target towards its camera the way is clear, 0-1.
		float ClearFraction(RE::PlayerCharacter& a_player, const CameraView& a_view)
		{
			auto* cell = a_player.parentCell;
			if (!cell) return 1.0f;
			// Line of sight, in the player's own collision group so their body doesn't count: how the
			// game sets up its rays from the player (AE 1.11.240, callers of TESObjectCELL::Pick).
			std::uint32_t filter = 0;
			using GetFilter_t = std::uint32_t* (*)(const RE::Actor*, std::uint32_t*);
			reinterpret_cast<GetFilter_t>(*TryAddress(ids::Actor_GetCollisionFilter))(&a_player, &filter);
			filter = (filter & 0xFFFF0000) | static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);

			RE::bhkPickData pick;
			pick.SetStartEnd({ a_view.target.x, a_view.target.y, a_view.target.z }, { a_view.position.x, a_view.position.y, a_view.position.z });
			std::memcpy(&pick.castQuery.m_filterData.m_collisionFilterInfo, &filter, sizeof(filter));
			(void)cell->Pick(pick);
			return pick.HasHit() ? pick.GetHitFraction() : 1.0f;
		}

		void ThirdPersonUpdate(RE::TESCameraState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_next)
		{
			g_cameraOriginal(a_this, a_next);

			auto* player = Player();
			auto* root = a_this->camera ? a_this->camera->cameraRoot.get() : nullptr;
			if (!player || !root) return;
			const auto& at = player->data.location;
			const Vec3 feet{ at.x, at.y, at.z };
			CameraView view;
			float weight = 1.0f;  // below 1: on the way back to the game's camera
			{
				const std::scoped_lock lock{ g_lock };
				if (!CameraActive()) return;
				// A fight never stops the shots. Being knocked out of the henshin does, which can only
				// happen without the guard.
				const bool interrupted = player->knockState != 0 || player->staggered || player->inSyncAnim;
				if (player->lifeState != 0 || (interrupted && !PlayerGuarded())) {
					CancelCamera();
					log::Info("Transform: camera shots stopped (player hit or down)");
					return;
				}
				if (const auto shot = g_path.Current()) {
					view = PlacePathFrame(shot->frame, feet, g_cameraHeading);
					weight = shot->weight;
				} else if (const auto pose = g_camera.Current()) {
					view = PlaceCamera(*pose, feet, g_cameraHeading);
				} else {
					return;
				}
			}
			const auto position = KeepClear(view, ClearFraction(*player, view));
			if (!position) return;  // no room: the game's own view for this frame
			view.position = *position;

			// As ThirdPersonState::Update ends: write the root's local transform (it has world values),
			// then update the node. The rows are the camera's right, forward and up in the world.
			auto& local = root->local;
			if (weight < 1.0f) {
				const auto row = [&](std::size_t a_index) {
					const auto& r = local.rotate[a_index];
					return Vec3{ r.x, r.y, r.z };
				};
				const auto& t = local.translate;
				view = BlendViews({ { t.x, t.y, t.z }, view.target, row(0), row(1), row(2) }, view, weight);
			}
			local.rotate[0] = { view.right.x, view.right.y, view.right.z, 0.0f };
			local.rotate[1] = { view.forward.x, view.forward.y, view.forward.z, 0.0f };
			local.rotate[2] = { view.up.x, view.up.y, view.up.z, 0.0f };
			local.translate = { view.position.x, view.position.y, view.position.z };
			RE::NiUpdateData update;
			using Update_t = void (*)(RE::NiAVObject*, RE::NiUpdateData*);
			reinterpret_cast<Update_t>(*TryAddress(ids::NiAVObject_Update))(root, &update);
		}

		void InstallCamera()
		{
			const std::pair<std::string_view, const REL::ID&> needed[]{
				{ "ThirdPersonState vtable", RE::VTABLE::ThirdPersonState[0] },
				{ "NiAVObject::Update", ids::NiAVObject_Update },
				{ "GetCollisionFilter", ids::Actor_GetCollisionFilter },
				{ "Pick", ids::TESObjectCELL_Pick },
				{ "bhkPickData", ids::bhkPickData_ctor },
				{ "SetStartEnd", ids::bhkPickData_SetStartEnd },
				{ "HasHit", ids::bhkPickData_HasHit },
				{ "GetHitFraction", ids::bhkPickData_GetHitFraction },
			};
			for (const auto& [name, id] : needed) {
				if (!TryAddress(id)) {
					log::Warn("Transform: {} (ID {}) not found on this runtime; no camera shots", name, id.id());
					return;
				}
			}
			const auto& id = RE::VTABLE::ThirdPersonState[0];
			REL::Relocation<std::uintptr_t> vtbl{ *TryAddress(id) };
			g_cameraOriginal = reinterpret_cast<ThirdPersonUpdate_t>(vtbl.write_vfunc(0x0B, &ThirdPersonUpdate));
			log::Info("Transform: hooked ThirdPersonState::Update (vtable ID {})", id.id());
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
			WithoutEvents(a_head, &OnEvent, [&](const RE::InputEvent* a_events) { a_original(a_this, a_events); });
		}

		void MenuControlsPerformInputProcessing(RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_head)
		{
			OnFrame();
			ProcessWithoutOurs(g_original, a_this, a_head);
		}

		void FavoritesPerformInputProcessing(RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_head)
		{
			// Quick slots would swap weapons in the middle of a henshin.
			WithoutEvents(a_head, &GuardHidesFromFavorites, [&](const RE::InputEvent* a_events) {
				ProcessWithoutOurs(g_favoritesOriginal, a_this, a_events);
			});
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

	bool InstallTransform(EventBus& a_bus, const Config& a_config, std::function<bool()> a_isBlocking)
	{
		if (g_original) return true;
		if (a_config.input.transform.empty()) {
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
		g_keys = a_config.input.transform;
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

		g_guardHenshin = a_config.transformInvulnerable;
		if (g_guardHenshin) InstallPlayerGuard();
		else log::Info("Transform: henshin can be interrupted ([Transform] Invulnerable = 0)");
		if (a_config.transformBuff) {
			InstallSuitBuff();
			// Watched rather than switched by the sequences: the suit can also come on or off in the
			// Pip-Boy, or be worn already in a loaded save.
			a_bus.Subscribe<input::FrameEvent>([](const input::FrameEvent& a_event) {
				static std::atomic<double> next{ 0.0 };
				if (a_event.time < next && next - a_event.time < 1.0) return;
				next = a_event.time + 0.1;
				SetSuitBuffActive(WearsSuit());
			});
		} else {
			log::Info("Transform: the suit gives no stats ([Transform] Buff = 0)");
		}
		if (a_config.transformCamera) InstallCamera();
		else log::Info("Transform: camera shots off ([Transform] Camera = 0)");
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
		log::Info("Transform: belt {}, suit {}, over-suit belt {}", found(*g_setup.belt), found(*g_setup.suit),
			g_setup.beltOverSuit ? found(*g_setup.beltOverSuit) : "not set");
	}

	bool WearsSuit()
	{
		const auto* suit = g_suitForm.load();
		auto* player = suit ? Player() : nullptr;
		return player && Find(*player, suit).worn;
	}

	void ResetTransform()
	{
		++g_epoch;
		SetSuitBuffActive(false);
		const std::scoped_lock lock{ g_lock };
		g_sequencer.Cancel();
		CancelCamera();
		g_guardLeft = 0.0;
		SetPlayerGuard(false);
		g_outfit.clear();
	}
}
