#include "PCH.h"

#include "AttackHook.h"

#include "InputSink.h"
#include "SafeID.h"

#include "core/Log.h"

namespace rcats::plugin
{
	namespace
	{
		// BSInputEventUser::OnButtonEvent, vtable slot 8.
		using OnButtonEvent_t = void (*)(RE::BSInputEventUser*, RE::ButtonEvent*);
		OnButtonEvent_t g_original{ nullptr };
		anim::AttackGate* g_gate{ nullptr };
		KeyList g_attackKeys;

		void OnButtonEvent(RE::BSInputEventUser* a_this, RE::ButtonEvent* a_event)
		{
			// The same handler also takes block, bash and throw; only Attack is gated.
			const auto code = a_event ? ToFlatKeyCode(*a_event) : std::nullopt;
			if (!code || std::ranges::find(g_attackKeys, *code) == g_attackKeys.end()) {
				g_original(a_this, a_event);
				return;
			}

			const bool down = a_event->value != 0.0f;
			switch (g_gate->OnAttackSample(down, down && a_event->heldDownSecs == 0.0f, InputSink::Now())) {
			case anim::AttackGate::Verdict::kPass:
				break;
			case anim::AttackGate::Verdict::kSwallow:
				// What the handler itself does with every event it takes.
				a_event->handled = RE::InputEvent::HANDLED_RESULT::kStop;
				return;
			case anim::AttackGate::Verdict::kReplayPress:
				{
					// Reuse the real event so its vtable and user event stay valid. Full value:
					// for gamepad triggers the handler only counts a clear rise as a press.
					const auto value = a_event->value;
					const auto held = a_event->heldDownSecs;
					a_event->value = 1.0f;
					a_event->heldDownSecs = 0.0f;
					g_original(a_this, a_event);
					a_event->value = value;
					a_event->heldDownSecs = held;
					break;
				}
			}
			g_original(a_this, a_event);
		}
	}

	bool InstallAttackHook(anim::AttackGate& a_gate, const KeyList& a_attackKeys)
	{
		if (g_original) {
			return true;
		}
		const auto& id = RE::VTABLE::AttackBlockHandler[0];
		const auto vtable = TryAddress(id);
		if (!vtable) {
			log::Warn("Anim: AttackBlockHandler vtable (ID {}) not found on this runtime; vanilla attacks "
				"will start underneath replacement clips", id.id());
			return false;
		}
		g_gate = &a_gate;
		g_attackKeys = a_attackKeys;
		REL::Relocation<std::uintptr_t> vtbl{ *vtable };
		g_original = reinterpret_cast<OnButtonEvent_t>(vtbl.write_vfunc(8, &OnButtonEvent));
		log::Info("Anim: hooked AttackBlockHandler::OnButtonEvent (vtable ID {})", id.id());
		return true;
	}
}
