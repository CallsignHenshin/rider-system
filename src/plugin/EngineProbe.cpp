#include "PCH.h"

#include "EngineProbe.h"

#include "EngineIDs.h"
#include "SafeID.h"

#include "core/BytePattern.h"
#include "core/Log.h"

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
		if (!MatchesPattern({ code, length }, ids::kSetupSpecialIdlePrologue)) {
			// Either the ID points at the wrong function on this runtime, or another plugin
			// has patched its start. Either way, calling it isn't safe.
			log::Warn("Anim: SetupSpecialIdle (ID {}) code doesn't match the expected prologue; found {}",
				id.id(), HexBytes(code, length));
			return support;
		}

		support.setupSpecialIdle = *address;
		log::Info("Anim: SetupSpecialIdle verified (ID {}, offset {:#x})", id.id(),
			*address - REX::FModule::GetExecutingModule().GetBaseAddress());

		const auto& cancelID = ids::CancelDynamicIdleLoad;
		const auto matches = [](std::uintptr_t a_address, std::string_view a_pattern) {
			return MatchesPattern({ reinterpret_cast<const std::uint8_t*>(a_address), PatternLength(a_pattern) }, a_pattern);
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
