#include "PCH.h"

#include "EngineProbe.h"

#include "EngineIDs.h"
#include "SafeID.h"

#include "core/BytePattern.h"
#include "core/Log.h"

#include <Windows.h>

namespace rcats::plugin
{
	namespace
	{
		std::string HexBytes(const std::uint8_t* a_bytes, std::size_t a_count)
		{
			std::string out;
			for (std::size_t i = 0; i < a_count; ++i) {
				out += std::format("{}{:02X}", i ? " " : "", a_bytes[i]);
			}
			return out;
		}

		// Name of the file whose code is at an address, or empty if it belongs to none.
		std::string ModuleAt(std::uintptr_t a_address)
		{
			HMODULE module = nullptr;
			char path[MAX_PATH]{};
			if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCSTR>(a_address), &module) ||
				!GetModuleFileNameA(module, path, MAX_PATH)) {
				return {};
			}
			const std::string_view full = path;
			return std::string{ full.substr(full.find_last_of("\\/") + 1) };
		}

		bool CanRun(std::uintptr_t a_address)
		{
			MEMORY_BASIC_INFORMATION info{};
			constexpr DWORD kRun = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
			// 14 bytes are read below, so they have to be in the same region.
			return VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) && info.State == MEM_COMMIT &&
			       (info.Protect & kRun) != 0 && (info.Protect & PAGE_GUARD) == 0 &&
			       a_address + 14 <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
		}

		// Which plugin a hook leads to, for the log. Hooks usually go through a small stub near
		// the game's code first, so a few jumps are followed.
		std::string HookOwner(std::uintptr_t a_address)
		{
			for (int i = 0; i < 4 && CanRun(a_address); ++i) {
				const auto* code = reinterpret_cast<const std::uint8_t*>(a_address);
				std::int32_t distance = 0;
				if (code[0] == 0xE9) {
					std::memcpy(&distance, code + 1, sizeof(distance));
					a_address += 5 + static_cast<std::intptr_t>(distance);
				} else if (code[0] == 0xFF && code[1] == 0x25) {
					std::memcpy(&distance, code + 2, sizeof(distance));
					if (distance != 0) {
						break;  // the address is somewhere else; not worth chasing
					}
					std::memcpy(&a_address, code + 6, sizeof(a_address));
				} else {
					break;
				}
			}
			const auto name = ModuleAt(a_address);
			return name.empty() ? "another plugin" : name;
		}

		// Is this the function we expect, so that calling it is safe? Another plugin's hook at its
		// start is fine: the game's own calls go through it too.
		bool SafeToCall(std::string_view a_name, std::uintptr_t a_address, std::string_view a_pattern)
		{
			const std::span code{ reinterpret_cast<const std::uint8_t*>(a_address), PatternLength(a_pattern) };
			if (MatchesPattern(code, a_pattern)) {
				return true;
			}
			if (!MatchesHookedPattern(code, a_pattern)) {
				return false;
			}
			log::Info("Anim: {} is hooked by {}; calling it through that hook", a_name, HookOwner(a_address));
			return true;
		}
	}

	AnimEngineSupport ProbeAnimCode()
	{
		AnimEngineSupport support;

		const auto& id = ids::AIProcess_SetupSpecialIdle;
		const auto address = TryAddress(id);
		if (!address) {
			log::Warn("Anim: SetupSpecialIdle (Address Library ID {}) not found on this runtime", id.id());
			return support;
		}

		// The .text section is always readable, so peeking at the first bytes is safe.
		const auto length = PatternLength(ids::kSetupSpecialIdlePrologue);
		const auto code = reinterpret_cast<const std::uint8_t*>(*address);
		if (!SafeToCall("SetupSpecialIdle", *address, ids::kSetupSpecialIdlePrologue)) {
			// The ID points at the wrong function on this runtime, or another plugin has changed
			// more than its start. Either way, calling it isn't safe.
			log::Warn("Anim: SetupSpecialIdle (ID {}) code doesn't match the expected prologue; found {}",
				id.id(), HexBytes(code, length));
			return support;
		}

		support.setupSpecialIdle = *address;
		log::Info("Anim: SetupSpecialIdle verified (ID {}, offset {:#x})", id.id(),
			*address - REX::FModule::GetExecutingModule().GetBaseAddress());

		const auto& cancelID = ids::CancelDynamicIdleLoad;
		const auto matches = [](std::uintptr_t a_address, std::string_view a_pattern) {
			return SafeToCall("CancelDynamicIdleLoad", a_address, a_pattern);
		};
		if (const auto cancel = TryAddress(cancelID);
			cancel && (matches(*cancel, ids::kCancelDynamicIdleLoadPrologueAE) || matches(*cancel, ids::kCancelDynamicIdleLoadPrologueOG))) {
			support.cancelIdleLoad = *cancel;
			log::Info("Anim: CancelDynamicIdleLoad verified (ID {})", cancelID.id());
		} else {
			log::Warn("Anim: CancelDynamicIdleLoad (ID {}) {}; block clips will not play", cancelID.id(),
				cancel ? "code doesn't match" : "not found on this runtime");
		}
		return support;
	}

	void ProbeAnimData(AnimEngineSupport& a_support)
	{
		// Runtime-created idles come from the game's own IDLE form factory.
		a_support.idleFactory = false;
		if (const auto table = TryAddress(ids::IFormFactory_Factories)) {
			const auto factories = reinterpret_cast<RE::IFormFactory* const*>(*table);
			const auto factory = factories[std::to_underlying(RE::ENUM_FORM_ID::kIDLE)];
			a_support.idleFactory = factory != nullptr;
			if (factory) {
				log::Info("Anim: IDLE form factory found");
			} else {
				log::Warn("Anim: IDLE form factory slot is empty");
			}
		} else {
			log::Warn("Anim: form factory table (ID {}) not found on this runtime",
				ids::IFormFactory_Factories.id());
		}

		// The player exists once game data is loaded. Comparing its vtable with
		// PlayerCharacter's confirms the singleton ID points where we think it does.
		a_support.player = false;
		const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
		const auto vtable = TryAddress(RE::VTABLE::PlayerCharacter[0]);
		if (!slot || !vtable) {
			log::Warn("Anim: player singleton or PlayerCharacter vtable not found on this runtime");
		} else if (const auto player = *reinterpret_cast<RE::PlayerCharacter* const*>(*slot); !player) {
			log::Warn("Anim: player singleton is still null at game data ready");
		} else if (*reinterpret_cast<const std::uintptr_t*>(player) != *vtable) {
			log::Warn("Anim: player singleton doesn't hold a PlayerCharacter (vtable mismatch)");
		} else {
			a_support.player = true;
			log::Info("Anim: player singleton verified");
		}

		log::Info("Anim: dynamic-idle backend {}", a_support.Ready() ? "can run on this runtime" : "is NOT available on this runtime");
	}
}
