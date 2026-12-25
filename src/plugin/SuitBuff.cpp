#include "PCH.h"

#include "SuitBuff.h"

#include "EngineIDs.h"
#include "HookEntry.h"
#include "PlayerGuard.h"
#include "SafeID.h"

#include "core/Log.h"

namespace rcats::plugin
{
	namespace
	{
		using transform::StatChange;

		// Read on many threads, very often: no locks.
		std::atomic<bool> g_active{ false };
		std::atomic<float> g_attack{ 1.0f };
		std::atomic<float> g_health{ 1.0f };
		std::atomic<float> g_stamina{ 1.0f };
		std::atomic<float> g_toughness{ 0.0f };
		std::atomic<float> g_resistances{ 0.0f };
		std::atomic<bool> g_carryAnything{ false };
		std::atomic<const RE::ActorValue*> g_values{ nullptr };
		bool g_installed{ false };

		RE::PlayerCharacter* Player() noexcept
		{
			const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
			return slot ? *reinterpret_cast<RE::PlayerCharacter* const*>(*slot) : nullptr;
		}

		StatChange ChangeFor(const RE::ActorValueInfo* a_info) noexcept
		{
			const auto* values = g_active.load(std::memory_order_relaxed) ? g_values.load(std::memory_order_acquire) : nullptr;
			if (!values || !a_info) return {};
			if (a_info == values->health) return { .scale = g_health };
			if (a_info == values->actionPoints) return { .scale = g_stamina };
			if (a_info == values->damageResistance) return { .add = g_toughness };
			// Not magicResistance: that would weaken helpful effects as well.
			if (a_info == values->energyResistance || a_info == values->fireResistance || a_info == values->frostResistance ||
				a_info == values->electricalResistance || a_info == values->poisonResistance ||
				a_info == values->radExposureResistance || a_info == values->radIngestionResistance) {
				return { .add = g_resistances };
			}
			return {};
		}

		using GetValue_t = float (*)(const RE::ActorValueOwner*, const RE::ActorValueInfo&);
		GetValue_t g_getValue{ nullptr };
		float GetValue(const RE::ActorValueOwner* a_this, const RE::ActorValueInfo& a_info)
		{
			return ChangeFor(&a_info).Shown(g_getValue(a_this, a_info));
		}

		GetValue_t g_getPermanent{ nullptr };
		float GetPermanent(const RE::ActorValueOwner* a_this, const RE::ActorValueInfo& a_info)
		{
			return ChangeFor(&a_info).Shown(g_getPermanent(a_this, a_info));
		}

		// Called with each change to the damage taken (health lost or healed, action points used or
		// regained) before it is stored; returns what to store. It applies god mode, and immortal mode by
		// comparing with GetActorValue, so it has to see the full amount.
		using ClampDamage_t = float (*)(RE::Actor*, const RE::ActorValueInfo&, float);
		ClampDamage_t g_clampDamage{ nullptr };
		float ClampDamage(RE::Actor* a_this, const RE::ActorValueInfo& a_info, float a_change)
		{
			return ChangeFor(&a_info).Stored(g_clampDamage(a_this, a_info, a_change));
		}

		using IsOverEncumbered_t = bool (*)(RE::Actor*);
		IsOverEncumbered_t g_isOverEncumbered{ nullptr };
		bool IsOverEncumbered(RE::Actor* a_this)
		{
			// It is only ever true for the player.
			return !(g_active && g_carryAnything) && g_isOverEncumbered(a_this);
		}
	}

	void InstallSuitBuff()
	{
		if (g_installed) return;
		const auto& ownerID = RE::VTABLE::PlayerCharacter[7];  // the ActorValueOwner part, at 0x58
		const auto& actorID = RE::VTABLE::PlayerCharacter[0];
		const auto owner = TryAddress(ownerID);
		const auto actor = TryAddress(actorID);
		if (!owner || !actor || !TryAddress(ids::ActorValue_Singleton) || !TryAddress(ids::PlayerCharacter_Singleton)) {
			log::Warn("Buff: the player's vtables or the actor values were not found on this runtime; the suit gives no stats");
			return;
		}
		REL::Relocation<std::uintptr_t> ownerTable{ *owner };
		REL::Relocation<std::uintptr_t> actorTable{ *actor };
		g_clampDamage = reinterpret_cast<ClampDamage_t>(actorTable.write_vfunc(0x131, &ClampDamage));
		g_getPermanent = reinterpret_cast<GetValue_t>(ownerTable.write_vfunc(0x02, &GetPermanent));
		g_getValue = reinterpret_cast<GetValue_t>(ownerTable.write_vfunc(0x01, &GetValue));
		g_installed = true;
		log::Info("Buff: hooked the player's stats (vtable IDs {}, {})", ownerID.id(), actorID.id());

		if (!InstallHitHook() || !TryAddress(ids::BSPointerHandle_GetSmartPointer)) log::Warn("Buff: hits can't be read; attack power stays normal");
		g_isOverEncumbered = HookEntry("IsOverEncumbered", ids::Actor_IsOverEncumbered,
			{ ids::kIsOverEncumberedPrologueOG, ids::kIsOverEncumberedPrologueAE }, 6, &IsOverEncumbered);
	}

	void SetSuitBuff(const transform::SuitBuff& a_buff)
	{
		g_attack = a_buff.attack;
		g_health = a_buff.health;
		g_stamina = a_buff.stamina;
		g_toughness = a_buff.toughness;
		g_resistances = a_buff.resistances;
		g_carryAnything = a_buff.carryAnything;
	}

	void SetSuitBuffActive(bool a_active)
	{
		if (!g_installed || g_active == a_active) return;
		if (!g_values) {
			using GetSingleton_t = const RE::ActorValue* (*)();
			g_values = reinterpret_cast<GetSingleton_t>(*TryAddress(ids::ActorValue_Singleton))();
		}
		const auto* values = g_values.load();
		const auto* player = Player();
		if (!values || !values->health || !values->actionPoints || !values->damageResistance || !player) {
			g_active = false;
			return;
		}
		const auto describe = [&]() {
			return std::format("health {:.0f}/{:.0f}, action points {:.0f}, damage resistance {:.0f}", player->GetActorValue(*values->health),
				player->GetPermanentActorValue(*values->health), player->GetPermanentActorValue(*values->actionPoints),
				player->GetActorValue(*values->damageResistance));
		};
		const auto before = describe();
		g_active = a_active;
		log::Info("Buff: {} ({} -> {})", a_active ? "on" : "off", before, describe());
	}

	void BuffHit(const RE::Actor& a_target, RE::HitData& a_hit)
	{
		if (!g_active) return;
		const float scale = g_attack;
		static const bool canRead = TryAddress(ids::BSPointerHandle_GetSmartPointer).has_value();
		const auto* player = canRead && scale != 1.0f ? Player() : nullptr;
		if (!player || &a_target == player || a_hit.aggressor.get().get() != player) return;
		log::Debug("Buff: hit for {:.1f}, now {:.1f}", a_hit.totalDamage, a_hit.totalDamage * scale);
		a_hit.healthDamage *= scale;
		a_hit.totalDamage *= scale;
		a_hit.physicalDamage *= scale;
		a_hit.targetedLimbDamage *= scale;
	}
}
