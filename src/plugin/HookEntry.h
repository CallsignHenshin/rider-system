#pragma once

#include "SafeID.h"

#include "core/BytePattern.h"
#include "core/Log.h"

namespace rcats::plugin
{
	// Redirects a function to ours. a_prologue: its first instructions, which are checked, and
	// the first a_moved bytes of which (whole instructions, none position-dependent) are moved
	// to a small stub that then continues in the original. Returns the stub, or null.
	//
	// If another plugin hooked the function first, the stub leads to its hook instead, so both run.
	// That needs a prologue long enough to recognise the function behind the jump.
	template <class F>
	[[nodiscard]] F HookEntry(std::string_view a_name, const REL::ID& a_id, std::initializer_list<std::string_view> a_prologues, std::size_t a_moved, F a_ours)
	{
		constexpr std::size_t kJump = 14;  // jmp [rip+0] and the address
		const auto address = TryAddress(a_id);
		auto& trampoline = REL::GetTrampoline();
		if (!address || trampoline.free_size() < a_moved + 2 * kJump) {
			log::Warn("Hook: {} (ID {}) {}", a_name, a_id.id(), address ? "not hooked: no trampoline space" : "not found on this runtime");
			return nullptr;
		}
		const auto* code = reinterpret_cast<const std::uint8_t*>(*address);
		const bool known = std::ranges::any_of(a_prologues, [&](std::string_view a_pattern) {
			return MatchesPattern({ code, PatternLength(a_pattern) }, a_pattern);
		});
		if (!known && std::ranges::any_of(a_prologues, [&](std::string_view a_pattern) {
				return MatchesHookedPattern({ code, PatternLength(a_pattern) }, a_pattern);
			})) {
			std::int32_t distance = 0;
			std::uint64_t theirs = 0;
			if (code[0] == 0xE9) {
				std::memcpy(&distance, code + 1, sizeof(distance));
				theirs = *address + 5 + static_cast<std::int64_t>(distance);
			} else {  // FF 25: the address is stored that far behind the instruction
				std::memcpy(&distance, code + 2, sizeof(distance));
				std::memcpy(&theirs, code + 6 + distance, sizeof(theirs));
			}
			auto* stub = static_cast<std::uint8_t*>(trampoline.allocate(kJump));
			constexpr std::uint8_t kJmp[]{ 0xFF, 0x25, 0, 0, 0, 0 };
			std::memcpy(stub, kJmp, sizeof(kJmp));
			std::memcpy(stub + sizeof(kJmp), &theirs, sizeof(theirs));
			trampoline.write_jmp<5>(*address, a_ours);
			log::Info("Hook: hooked {} (ID {}), on top of another plugin's hook", a_name, a_id.id());
			return reinterpret_cast<F>(stub);
		}
		if (!known) {
			log::Warn("Hook: {} (ID {}) not hooked: its code isn't what we expect (another plugin may have hooked it)", a_name, a_id.id());
			return nullptr;
		}
		auto* stub = static_cast<std::uint8_t*>(trampoline.allocate(a_moved + kJump));
		std::memcpy(stub, code, a_moved);
		constexpr std::uint8_t kJmpIndirect[]{ 0xFF, 0x25, 0, 0, 0, 0 };
		std::memcpy(stub + a_moved, kJmpIndirect, sizeof(kJmpIndirect));
		const std::uint64_t rest = *address + a_moved;
		std::memcpy(stub + a_moved + sizeof(kJmpIndirect), &rest, sizeof(rest));
		trampoline.write_jmp<5>(*address, a_ours);
		log::Info("Hook: hooked {} (ID {})", a_name, a_id.id());
		return reinterpret_cast<F>(stub);
	}
}
