#include "PCH.h"

#include "EffectsHook.h"

#include "EngineIDs.h"
#include "GameEffects.h"
#include "PlayerContext.h"
#include "PlayerGuard.h"
#include "SafeID.h"

#include "core/Log.h"
#include "core/Text.h"
#include "effects/CameraShake.h"
#include "effects/EffectsLayer.h"

namespace rcats::plugin
{
	namespace
	{
		using namespace effects;

		// Relative to the game's working directory, like the other INIs.
		constexpr auto kRulesPath = "Data/F4SE/Plugins/R-CATS_Effects.ini";
		constexpr std::string_view kMeshFolder = "Data/Meshes/";

		std::unique_ptr<EffectsLayer> g_layer;
		std::atomic<std::uint32_t> g_epoch{ 0 };  // bumped by Reset; tasks queued before it do nothing

		std::mutex g_artLock;
		std::unordered_map<std::string, RE::BGSArtObject*> g_art;  // by mesh
		std::vector<BodyLook> g_looks;
		std::unordered_map<std::string, RE::TESEffectShader*> g_shaders;  // by look

		using ThirdPersonUpdate_t = void (*)(RE::TESCameraState*, RE::BSTSmartPointer<RE::TESCameraState>&);
		ThirdPersonUpdate_t g_cameraPrevious{ nullptr };  // Transform's hook, or the game's own
		std::mutex g_shakeLock;
		CameraShake g_shake;
		std::chrono::steady_clock::time_point g_shakeFrame;

		std::optional<std::string> ReadFile(const std::string& a_path)
		{
			std::ifstream file{ a_path, std::ios::binary };
			if (!file) return std::nullopt;
			std::stringstream bytes;
			bytes << file.rdbuf();
			return std::move(bytes).str();
		}

		std::vector<EffectRule> LoadRules()
		{
			const auto text = ReadFile(kRulesPath);
			if (!text) {
				log::Info("Effects: {} not found; clip markers do nothing", kRulesPath);
				return {};
			}
			auto loaded = ParseEffectRules(*text);
			for (const auto& warning : loaded.warnings) {
				log::Warn("Effects: R-CATS_Effects.ini {}", warning);
			}
			log::Info("Effects: {} rule(s), {} body look(s)", loaded.rules.size(), loaded.looks.size());
			{
				const std::scoped_lock lock{ g_artLock };
				g_looks = std::move(loaded.looks);
			}
			return std::move(loaded.rules);
		}

		std::optional<std::vector<ClipEvent>> LoadClip(std::string_view a_clip)
		{
			const auto bytes = ReadFile(std::string(kMeshFolder) + std::string(a_clip));
			if (!bytes) {
				// Vanilla clips and packed mods; the game can play those, we just can't look inside.
				log::Debug("Effects: {} is not a loose file; no effects for it", a_clip);
				return std::nullopt;
			}
			auto events = ReadClipEvents(*bytes);
			if (!events) log::Warn("Effects: can't read the markers in {}", a_clip);
			return events;
		}

		// ApplyArtObject takes an ARTO record. Making one here means a mesh needs no plugin of its own;
		// same factory call as the runtime idles (DynamicIdleBackend).
		//
		// The engine attaches the mesh where its AttachT data says ("NamedNode&Pelvis"), but only plays
		// its animation if it links GenericBehaviors\Autoplay\Autoplay.hkx, which runs the sequences
		// autoPlay, autoLoop and autoFadeOut: every animated vanilla hit effect has some such link
		// (checked in the 166 ARTO records of Fallout4.esm, 2026-12-23).
		RE::BGSArtObject* ArtFor(const std::string& a_mesh)
		{
			const std::scoped_lock lock{ g_artLock };
			if (const auto it = g_art.find(a_mesh); it != g_art.end()) return it->second;
			const auto table = TryAddress(ids::IFormFactory_Factories);
			const auto factory = table ? reinterpret_cast<RE::IFormFactory* const*>(*table)[std::to_underlying(RE::ENUM_FORM_ID::kARTO)] : nullptr;
			auto* form = factory ? static_cast<RE::TESForm*>(factory->DoCreate()) : nullptr;
			auto* art = form ? form->As<RE::BGSArtObject>() : nullptr;
			if (art) {
				art->model = a_mesh.c_str();
				art->data.artType = RE::BGSArtObject::ArtType::kMagicHitEffect;
				log::Debug("Effects: created art object {:08X} for {}", art->GetFormID(), a_mesh);
			} else {
				log::Warn("Effects: the game would not make an art object for {}", a_mesh);
			}
			return g_art.emplace(a_mesh, art).first->second;
		}

		std::uint32_t Pack(const Color& a_color) { return a_color.r | (a_color.g << 8) | (a_color.b << 16); }

		// What a look means as an effect shader record. Field meanings and flag bits were traced in AE
		// 1.11.240: set up in 2197966, animated each frame in 2197969, faded in 2197972.
		RE::EffectShaderData ShaderData(const BodyLook& a_look)
		{
			enum : std::uint32_t { kNoParticles = 1 << 3, kIgnoreTextureAlpha = 1 << 6, kIgnoreBodyAlpha = 1 << 8 };
			constexpr float kAtOnce = 0.001f;  // as vanilla does; the engine divides by some of these
			RE::EffectShaderData data{};
			const auto set = [](auto& a_field, int a_value) { a_field = static_cast<std::remove_cvref_t<decltype(a_field)>::enum_type>(a_value); };
			// D3D9 names: 5 source alpha, 6 inverse source alpha, 2 one. Depth test 3 (equal) draws only
			// on the visible surface; vanilla's teleport effect uses the same.
			set(data.textureBlendModeSource, 5);
			set(data.textureBlendOperation, 1);
			set(data.textureZTestFunction, 3);
			set(data.textureBlendModeDest, a_look.glow ? 2 : 6);
			data.fillColor1 = data.fillColor2 = data.fillColor3 = Pack(a_look.color);
			data.fillColorScaleA[0] = a_look.rise > 0.0f ? 0.0f : a_look.brightness;
			data.fillColorScaleA[1] = data.fillColorScaleA[2] = a_look.brightness;
			data.fillColorTimeA[1] = std::max(a_look.rise, kAtOnce);
			data.fillColorTimeA[2] = data.fillColorTimeA[1] + 1.0f;
			data.fillAlphaFadeInTime = std::max(a_look.fadeIn, kAtOnce);
			data.fillAlphaFullTime = 0.01f;
			data.fillAlphaFadeOutTime = std::max(a_look.fadeOut, kAtOnce);
			data.fillAlphaPersistentPercent = data.fillAlphaFullPercent = a_look.opacity;
			data.fillAlphaPulseFrequency = data.edgeAlphaPulseFrequency = 1.0f;
			data.fillTextureUAnimSpeed = a_look.scrollU;
			data.fillTextureVAnimSpeed = a_look.scrollV;
			data.fillTextureUScale = a_look.tileU;
			data.fillTextureVScale = a_look.tileV;
			data.edgeExponentValue = a_look.edgePower;
			data.edgeColor = Pack(a_look.edge);
			data.edgeAlphaFadeInTime = std::max({ a_look.fadeIn, a_look.rise, kAtOnce });
			data.edgeAlphaFullTime = 0.01f;
			data.edgeAlphaFadeOutTime = data.fillAlphaFadeOutTime;
			data.edgeAlphaPersistentPercent = data.edgeAlphaFullPercent = a_look.edgeOpacity;
			data.alphaTestEndTime = 1.0f;  // from 0 to 0: nothing is cut away
			data.flags = kNoParticles | kIgnoreTextureAlpha | kIgnoreBodyAlpha;
			data.boneDepth = 4;  // what vanilla's records have
			return data;
		}

		// An effect shader record for a look, made the same way as the art objects above.
		RE::TESEffectShader* ShaderFor(const std::string& a_name)
		{
			const std::scoped_lock lock{ g_artLock };
			const auto look = std::ranges::find_if(g_looks, [&](const BodyLook& a_look) { return text::EqualsIgnoreCase(a_look.name, a_name); });
			if (look == g_looks.end()) return nullptr;
			if (const auto it = g_shaders.find(look->name); it != g_shaders.end()) return it->second;
			const auto table = TryAddress(ids::IFormFactory_Factories);
			const auto factory = table ? reinterpret_cast<RE::IFormFactory* const*>(*table)[std::to_underlying(RE::ENUM_FORM_ID::kEFSH)] : nullptr;
			auto* form = factory ? static_cast<RE::TESForm*>(factory->DoCreate()) : nullptr;
			auto* shader = form ? form->As<RE::TESEffectShader>() : nullptr;
			if (shader) {
				shader->data = ShaderData(*look);
				shader->textureShaderTexture.textureName = look->texture.c_str();
				log::Debug("Effects: created effect shader {:08X} for body look {}", shader->GetFormID(), look->name);
			} else {
				log::Warn("Effects: the game would not make an effect shader for {}", look->name);
			}
			return g_shaders.emplace(look->name, shader).first->second;
		}

		void RunNow(const Action& a_action)
		{
			auto* player = Player();
			if (!player) return;
			const auto& ref = a_action.form;
			const auto missing = [&]() { log::Warn("Effects: {} {}:{:X} not found or the wrong type", ToString(a_action.kind), ref.plugin, ref.id); };
			switch (a_action.kind) {
			case ActionKind::kSound:
				log::Debug("Effects: Sound {}", a_action.file);
				if (!PlaySoundFile(a_action.file)) log::Warn("Effects: the game would not play {}", a_action.file);
				break;
			case ActionKind::kMesh:
				if (auto* art = ArtFor(a_action.file)) {
					const bool shown = player->ApplyArtObject(art, a_action.seconds) != nullptr;
					log::Debug("Effects: Mesh {} for {:.1f} s{}", a_action.file, a_action.seconds, shown ? "" : " (refused)");
				}
				break;
			case ActionKind::kArt:
				if (auto* art = Lookup<RE::BGSArtObject>(ref)) player->ApplyArtObject(art, a_action.seconds);
				else missing();
				break;
			case ActionKind::kShader:
				if (auto* shader = Lookup<RE::TESEffectShader>(ref)) player->ApplyEffectShader(shader, a_action.seconds);
				else missing();
				break;
			case ActionKind::kBody:
				if (auto* shader = ShaderFor(a_action.file)) {
					const bool shown = player->ApplyEffectShader(shader, a_action.seconds) != nullptr;
					log::Debug("Effects: Body {} for {:.1f} s{}", a_action.file, a_action.seconds, shown ? "" : " (refused)");
				} else {
					log::Warn("Effects: no body look {}", a_action.file);
				}
				break;
			case ActionKind::kScreen:
				if (auto* mod = Lookup<RE::TESImageSpaceModifier>(ref)) RE::ImageSpaceModifierInstanceForm::Trigger(mod, 1.0f, nullptr);
				else missing();
				break;
			case ActionKind::kShake:
				break;
			}
		}

		void Run(const Action& a_action)
		{
			if (a_action.kind == ActionKind::kShake) {
				if (!g_cameraPrevious) return;
				const std::scoped_lock lock{ g_shakeLock };
				if (!g_shake.Active()) g_shakeFrame = std::chrono::steady_clock::now();
				g_shake.Add(a_action.strength, a_action.seconds);
				return;
			}
			if (const auto tasks = F4SE::GetTaskInterface()) {
				tasks->AddTask([action = a_action, epoch = g_epoch.load()]() {
					if (epoch == g_epoch) RunNow(action);
				});
			}
		}

		bool Interrupted()
		{
			const auto* player = Player();
			if (!player || player->lifeState != 0) return true;
			return !PlayerGuarded() && (player->knockState != 0 || player->staggered || player->inSyncAnim);
		}

		void ThirdPersonUpdate(RE::TESCameraState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_next)
		{
			g_cameraPrevious(a_this, a_next);

			CameraShake::Offset offset;
			{
				const std::scoped_lock lock{ g_shakeLock };
				if (!g_shake.Active()) return;
				const auto now = std::chrono::steady_clock::now();
				const std::chrono::duration<double> passed = now - std::exchange(g_shakeFrame, now);
				if (GamePaused()) return;
				g_shake.Advance(std::min(passed.count(), 0.1));
				offset = g_shake.Current();
			}
			auto* root = a_this->camera ? a_this->camera->cameraRoot.get() : nullptr;
			if (!root) return;
			// The update above has just written the root afresh (world values; the rows are right,
			// forward and up), so this never builds up from frame to frame.
			auto& local = root->local;
			const auto& right = local.rotate[0];
			const auto& up = local.rotate[2];
			local.translate.x += right.x * offset.right + up.x * offset.up;
			local.translate.y += right.y * offset.right + up.y * offset.up;
			local.translate.z += right.z * offset.right + up.z * offset.up;
			RE::NiUpdateData update;
			using Update_t = void (*)(RE::NiAVObject*, RE::NiUpdateData*);
			reinterpret_cast<Update_t>(*TryAddress(ids::NiAVObject_Update))(root, &update);
		}

		void InstallShake()
		{
			const auto& id = RE::VTABLE::ThirdPersonState[0];
			const auto vtable = TryAddress(id);
			if (!vtable || !TryAddress(ids::NiAVObject_Update)) {
				log::Warn("Effects: ThirdPersonState vtable or NiAVObject::Update not found on this runtime; no camera shake");
				return;
			}
			REL::Relocation<std::uintptr_t> vtbl{ *vtable };
			g_cameraPrevious = reinterpret_cast<ThirdPersonUpdate_t>(vtbl.write_vfunc(0x0B, &ThirdPersonUpdate));
			log::Info("Effects: hooked ThirdPersonState::Update for camera shake (vtable ID {})", id.id());
		}

		bool EngineReady()
		{
			const std::pair<std::string_view, const REL::ID&> needed[]{
				{ "ApplyArtObject", ids::TESObjectREFR_ApplyArtObject },
				{ "ApplyEffectShader", ids::TESObjectREFR_ApplyEffectShader },
				{ "ImageSpaceModifier Trigger", ids::ImageSpaceModifier_Trigger },
				{ "BSAudioManager singleton", ids::BSAudioManager_Singleton },
				{ "GetSoundHandleByFile", ids::BSAudioManager_GetSoundHandleByFile },
				{ "BSSoundHandle::Play", ids::BSSoundHandle_Play },
				{ "BSSoundHandle::IsValid", ids::BSSoundHandle_IsValid },
				{ "BSResource::ID::GenerateFromPath", ids::BSResourceID_GenerateFromPath },
				{ "TESDataHandler singleton", ids::TESDataHandler_Singleton },
				{ "form factories", ids::IFormFactory_Factories },
				{ "form map", ids::TESForm_AllForms },
				{ "form map lock", ids::TESForm_AllFormsMapLock },
				{ "lock_read", ids::BSReadWriteLock_LockRead },
				{ "player singleton", ids::PlayerCharacter_Singleton },
			};
			bool ok = true;
			for (const auto& [name, id] : needed) {
				if (!TryAddress(id)) {
					log::Warn("Effects: {} (ID {}) not found on this runtime", name, id.id());
					ok = false;
				}
			}
			return ok;
		}
	}

	bool InstallEffects(EventBus& a_bus, const Config& a_config)
	{
		if (g_layer) return true;
		if (!EngineReady()) {
			log::Warn("Effects: off on this runtime");
			return false;
		}
		if (a_config.effectsShake) InstallShake();
		else log::Info("Effects: camera shake off ([Effects] CameraShake = 0)");
		g_layer = std::make_unique<EffectsLayer>(LoadRules(), a_bus, EffectsLayer::Engine{ &LoadClip, &Run, &GamePaused, &Interrupted });
		return true;
	}

	void ResetEffects()
	{
		if (!g_layer) return;
		++g_epoch;
		g_layer->SetRules(LoadRules());
		{
			const std::scoped_lock lock{ g_shakeLock };
			g_shake.Cancel();
		}
		// Forgotten, not deleted, like the runtime idles: the engine may own or have freed them.
		const std::scoped_lock lock{ g_artLock };
		g_art.clear();
		g_shaders.clear();
	}
}
