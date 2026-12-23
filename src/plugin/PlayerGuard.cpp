#include "PCH.h"

#include "PlayerGuard.h"

#include "EngineIDs.h"
#include "SafeID.h"

#include "core/BytePattern.h"
#include "core/Log.h"
#include "input/PressFilter.h"

namespace rcats::plugin
{
	namespace
	{
		std::atomic<bool> g_up{ false };
		std::atomic<bool> g_ourGodMode{ false };  // we turned it on, so we turn it off

		bool Protects(const RE::Actor* a_actor) noexcept
		{
			if (!g_up || !a_actor) return false;
			const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
			return slot && a_actor == *reinterpret_cast<RE::PlayerCharacter* const*>(*slot);
		}

		using HitMe_t = void (*)(RE::Actor*, void*);
		HitMe_t g_hitMe{ nullptr };
		void HitMe(RE::Actor* a_this, void* a_hit)
		{
			// Its only caller frees the hit data afterwards, whatever happens here.
			if (!Protects(a_this)) g_hitMe(a_this, a_hit);
		}

		using Stagger_t = void* (*)(RE::Actor*, std::int32_t, void*, void*);
		Stagger_t g_stagger{ nullptr };
		void* Stagger(RE::Actor* a_this, std::int32_t a_magnitude, void* a_action, void* a_source)
		{
			return Protects(a_this) ? nullptr : g_stagger(a_this, a_magnitude, a_action, a_source);
		}

		using Knock_t = void (*)(RE::AIProcess*, RE::Actor*, const RE::NiPoint3*, float);
		Knock_t g_knock{ nullptr };
		void Knock(RE::AIProcess* a_this, RE::Actor* a_actor, const RE::NiPoint3* a_from, float a_force)
		{
			if (!Protects(a_actor)) g_knock(a_this, a_actor, a_from, a_force);
		}

		// Redirects a function to ours. a_prologue: its first instructions, which are checked, and
		// the first a_moved bytes of which (whole instructions, none position-dependent) are moved
		// to a small stub that then continues in the original. Returns the stub, or null.
		template <class F>
		F HookEntry(std::string_view a_name, const REL::ID& a_id, std::initializer_list<std::string_view> a_prologues, std::size_t a_moved, F a_ours)
		{
			constexpr std::size_t kJump = 14;  // jmp [rip+0] and the address
			const auto address = TryAddress(a_id);
			auto& trampoline = REL::GetTrampoline();
			if (!address || trampoline.free_size() < a_moved + 2 * kJump) {
				log::Warn("Guard: {} (ID {}) {}", a_name, a_id.id(), address ? "not hooked: no trampoline space" : "not found on this runtime");
				return nullptr;
			}
			const auto* code = reinterpret_cast<const std::uint8_t*>(*address);
			const bool known = std::ranges::any_of(a_prologues, [&](std::string_view a_pattern) {
				return MatchesPattern({ code, PatternLength(a_pattern) }, a_pattern);
			});
			if (!known) {
				log::Warn("Guard: {} (ID {}) not hooked: its code isn't what we expect (another plugin may have hooked it)", a_name, a_id.id());
				return nullptr;
			}
			auto* stub = static_cast<std::uint8_t*>(trampoline.allocate(a_moved + kJump));
			std::memcpy(stub, code, a_moved);
			constexpr std::uint8_t kJmpIndirect[]{ 0xFF, 0x25, 0, 0, 0, 0 };
			std::memcpy(stub + a_moved, kJmpIndirect, sizeof(kJmpIndirect));
			const std::uint64_t rest = *address + a_moved;
			std::memcpy(stub + a_moved + sizeof(kJmpIndirect), &rest, sizeof(rest));
			trampoline.write_jmp<5>(*address, a_ours);
			log::Info("Guard: hooked {} (ID {})", a_name, a_id.id());
			return reinterpret_cast<F>(stub);
		}

		bool Hides(input::PressFilter& a_filter, const RE::InputEvent& a_event)
		{
			const auto button = a_event.As<RE::ButtonEvent>();
			if (!button) return false;
			const auto key = (static_cast<std::uint64_t>(button->device.get()) << 32) | button->QIDCode();
			return a_filter.Hides(key, button->QPressed(), g_up);
		}
	}

	void InstallPlayerGuard()
	{
		static bool installed = false;
		if (std::exchange(installed, true)) return;
		g_hitMe = HookEntry("Actor::DoHitMe", ids::Actor_DoHitMe, { ids::kDoHitMePrologue }, 7, &HitMe);
		g_stagger = HookEntry("stagger", ids::Actor_Stagger, { ids::kStaggerPrologueOG, ids::kStaggerPrologueAE }, 5, &Stagger);
		g_knock = HookEntry("knockdown", ids::AIProcess_Knock, { ids::kKnockPrologue }, 9, &Knock);
		if (!TryAddress(ids::PlayerCharacter_IsGodMode) || !TryAddress(ids::PlayerCharacter_SetGodMode)) {
			log::Warn("Guard: god mode switch not found on this runtime; falls and poison can still hurt");
		}
	}

	void SetPlayerGuard(bool a_up)
	{
		if (g_up.exchange(a_up) == a_up) return;
		const auto isGod = TryAddress(ids::PlayerCharacter_IsGodMode);
		const auto setGod = TryAddress(ids::PlayerCharacter_SetGodMode);
		if (isGod && setGod) {
			const auto set = reinterpret_cast<void (*)(bool)>(*setGod);
			if (a_up && !reinterpret_cast<bool (*)()>(*isGod)()) {
				g_ourGodMode = true;
				set(true);
			} else if (!a_up && g_ourGodMode.exchange(false)) {
				set(false);
			}
		}
		log::Info("Guard: {}", a_up ? "up (invulnerable, buttons held back)" : "down");
	}

	bool PlayerGuarded() noexcept { return g_up; }

	bool GuardHidesFromControls(const RE::InputEvent& a_event)
	{
		static std::mutex lock;
		static input::PressFilter filter;
		const std::scoped_lock guard{ lock };
		return Hides(filter, a_event);
	}

	bool GuardHidesFromFavorites(const RE::InputEvent& a_event)
	{
		static std::mutex lock;
		static input::PressFilter filter;
		const std::scoped_lock guard{ lock };
		return Hides(filter, a_event);
	}
}
