#include "PCH.h"

#include "PowerButtonHook.h"

#include "EngineIDs.h"
#include "InputSink.h"
#include "PlayerContext.h"
#include "SafeID.h"

#include "anim/AnimPlayer.h"
#include "core/Log.h"

namespace rcats::plugin
{
	namespace
	{
		using DoAction_t = bool (*)(RE::PlayerControls*, RE::DEFAULT_OBJECT, RE::ActionInput::ACTIONPRIORITY);
		DoAction_t g_original{ nullptr };
		bool g_holdBackVanilla{ true };

		// Set by the ReplacementStarted event. The bus publishes synchronously, so it's always
		// raised on the thread that is inside DoAction below.
		thread_local bool t_replaced{ false };

		// MeleeThrowHandler::OnButtonEvent (read on OG and AE, 2026-12-21) acts when the button
		// is released, or once it has been held for the throw delay with no grenade equipped.
		// It first asks for kActionRightSyncAttack (a finisher). Only if the game refuses that
		// does it ask for kActionMelee, whose idles in Fallout4.esm are the directional power
		// attacks, or a gun bash with a gun out.
		bool DoAction(RE::PlayerControls* a_this, RE::DEFAULT_OBJECT a_action, RE::ActionInput::ACTIONPRIORITY a_priority)
		{
			if (a_action == RE::DEFAULT_OBJECT::kActionMelee) {
				anim::AnimContext ctx;
				ReadPlayerContext(ctx);
				using W = anim::WeaponClass;
				if (ctx.weapon == W::kUnarmed || ctx.weapon == W::kOneHandMelee || ctx.weapon == W::kTwoHandMelee) {
					t_replaced = false;
					NotifyPowerAttack();
					if (t_replaced && g_holdBackVanilla) {
						// "Done": the handler then ignores the rest of this button hold.
						log::Debug("Anim: vanilla power attack replaced");
						return true;
					}
				}
			}
			return g_original(a_this, a_action, a_priority);
		}

		// The calls to DoAction inside the handler. Found by scanning instead of fixed offsets,
		// which differ per runtime (5 calls on both OG and AE).
		std::vector<std::uintptr_t> FindCalls(std::uintptr_t a_function, std::uintptr_t a_target)
		{
			constexpr std::size_t kMaxFunctionSize = 0x600;  // 0x348 on OG, 0x453 on AE
			std::vector<std::uintptr_t> calls;
			const auto* code = reinterpret_cast<const std::uint8_t*>(a_function);
			for (std::size_t i = 0; i < kMaxFunctionSize; ++i) {
				if (code[i] == 0xCC && code[i + 1] == 0xCC) {
					break;  // padding after the function
				}
				if (code[i] != 0xE8) {
					continue;
				}
				std::int32_t offset;
				std::memcpy(&offset, code + i + 1, sizeof(offset));
				if (a_function + i + 5 + offset == a_target) {
					calls.push_back(a_function + i);
				}
			}
			return calls;
		}
	}

	bool InstallPowerButtonHook(EventBus& a_bus, bool a_holdBackVanilla)
	{
		if (g_original) {
			return true;
		}
		const auto& vtableID = RE::VTABLE::MeleeThrowHandler[0];
		const auto vtable = TryAddress(vtableID);
		const auto doAction = TryAddress(ids::PlayerControls_DoAction);
		if (!vtable || !doAction) {
			log::Warn("Input: MeleeThrowHandler (ID {}) or DoAction (ID {}) not found on this runtime; the game's "
				"power attack button is not read", vtableID.id(), ids::PlayerControls_DoAction.id());
			return false;
		}

		// BSInputEventUser::OnButtonEvent, vtable slot 8.
		const auto handler = reinterpret_cast<const std::uintptr_t*>(*vtable)[8];
		const auto calls = FindCalls(handler, *doAction);
		// Each patched call may need its own 14-byte jump in the trampoline.
		if (calls.empty() || REL::GetTrampoline().free_size() < calls.size() * 14) {
			log::Warn("Input: can't hook the game's power attack button ({} call(s) found, {} trampoline bytes free); "
				"it is not read", calls.size(), REL::GetTrampoline().free_size());
			return false;
		}

		g_holdBackVanilla = a_holdBackVanilla;
		a_bus.Subscribe<anim::ReplacementStarted>([](const anim::ReplacementStarted& a_event) {
			if (a_event.slot == anim::Slot::kPowerAttack) {
				t_replaced = true;
			}
		});
		g_original = reinterpret_cast<DoAction_t>(*doAction);
		for (const auto call : calls) {
			REL::GetTrampoline().write_call<5>(call, &DoAction);
		}
		log::Info("Input: hooked the game's power attack button (MeleeThrowHandler vtable ID {}, {} calls)",
			vtableID.id(), calls.size());
		return true;
	}
}
