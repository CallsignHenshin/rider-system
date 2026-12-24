#include "PCH.h"

#include "PlayerContext.h"

#include "EngineIDs.h"
#include "SafeID.h"

#include "core/Log.h"

namespace rcats::plugin
{
	namespace
	{
		using ActorTest_t = bool (*)(const RE::Actor*);
		// The index goes by value in a register (seen in the callers' code), so it's declared
		// as the plain integer it wraps.
		using GetEquippedItem_t = void* (*)(const RE::Actor*, void* a_result, std::uint32_t a_equipIndex);

		ActorTest_t g_isSneaking{ nullptr };
		ActorTest_t g_inPowerArmor{ nullptr };
		GetEquippedItem_t g_getEquippedItem{ nullptr };
		RE::PlayerCamera* const* g_camera{ nullptr };
		RE::PlayerCharacter* const* g_player{ nullptr };

		template <class T>
		bool Resolve(T& a_out, const REL::ID& a_id, std::string_view a_name)
		{
			const auto address = TryAddress(a_id);
			if (!address) {
				log::Warn("Anim: {} (ID {}) not found on this runtime", a_name, a_id.id());
				return false;
			}
			a_out = reinterpret_cast<T>(*address);
			return true;
		}

		anim::WeaponClass Classify(RE::WEAPON_TYPE a_type) noexcept
		{
			using W = RE::WEAPON_TYPE;
			switch (a_type) {
			case W::kHandToHand:  // bare hands, knuckles, power fists
				return anim::WeaponClass::kUnarmed;
			case W::kOneHandSword:
			case W::kOneHandDagger:
			case W::kOneHandAxe:
			case W::kOneHandMace:
				return anim::WeaponClass::kOneHandMelee;
			case W::kTwoHandSword:
			case W::kTwoHandAxe:
				return anim::WeaponClass::kTwoHandMelee;
			case W::kBow:
			case W::kStaff:
			case W::kGun:
				return anim::WeaponClass::kRanged;
			default:
				return anim::WeaponClass::kUnknown;
			}
		}

		anim::WeaponClass EquippedWeapon(const RE::PlayerCharacter& a_player)
		{
			// GetEquippedItem constructs a BGSObjectInstance in the caller's buffer: the form,
			// then a counted reference to its instance data that we have to give back.
			struct Result
			{
				RE::TESForm* object{ nullptr };
				RE::BSTSmartPointer<RE::TBO_InstanceData> instanceData;
			} result;
			static_assert(sizeof(Result) == sizeof(RE::BGSObjectInstance));

			g_getEquippedItem(&a_player, &result, 0);  // 0 = main weapon slot
			if (!result.object) {
				return anim::WeaponClass::kUnarmed;
			}
			const auto weapon = result.object->As<RE::TESObjectWEAP>();
			return weapon ? Classify(weapon->weaponData.type.get()) : anim::WeaponClass::kUnknown;
		}
	}

	bool ProbePlayerContext()
	{
		bool ok = Resolve(g_isSneaking, ids::Actor_IsSneaking, "Actor::IsSneaking");
		ok &= Resolve(g_inPowerArmor, ids::PowerArmor_ActorInPowerArmor, "PowerArmor::ActorInPowerArmor");
		ok &= Resolve(g_getEquippedItem, ids::Actor_GetEquippedItem, "Actor::GetEquippedItem");
		ok &= Resolve(g_camera, ids::PlayerCamera_Singleton, "PlayerCamera singleton");
		ok &= Resolve(g_player, ids::PlayerCharacter_Singleton, "PlayerCharacter singleton");
		log::Info("Anim: weapon, sneak and camera checks {}", ok ? "ready" : "NOT available; attack rules will not play");
		if (!ok) {
			g_player = nullptr;
		}
		return ok;
	}

	bool GamePaused()
	{
		static const auto slot = TryAddress(ids::UI_Singleton);
		const auto* ui = slot ? *reinterpret_cast<RE::UI* const*>(*slot) : nullptr;
		return ui && ui->GameIsPaused();
	}

	void ReadPlayerContext(anim::AnimContext& a_ctx)
	{
		a_ctx.canPlay = false;
		const auto player = g_player ? *g_player : nullptr;
		if (!player || !player->currentProcess) {
			return;
		}
		a_ctx.weapon = EquippedWeapon(*player);
		if (g_isSneaking(player)) {
			a_ctx.states |= anim::Bit(anim::State::kSneaking);
		}

		// An attack or block press with the weapon away only draws it. Our clips are played on the
		// third-person human graph, so first person and power armor can't show them.
		const auto camera = *g_camera;
		const auto view = camera ? camera->currentState.get() : nullptr;
		// Staggered, knocked down, dying or in a paired move: vanilla would refuse the action.
		const bool inControl = player->lifeState == 0 && player->knockState == 0 && !player->staggered && !player->inSyncAnim;
		a_ctx.canPlay = inControl && player->GetWeaponMagicDrawn() && view && view->id == RE::CameraState::k3rdPerson &&
		                  !g_inPowerArmor(player);
	}
}
