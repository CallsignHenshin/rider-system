#include "PCH.h"

#include "GameEffects.h"

#include "EngineIDs.h"
#include "SafeID.h"

namespace rcats::plugin
{
	RE::PlayerCharacter* Player() noexcept
	{
		const auto slot = TryAddress(ids::PlayerCharacter_Singleton);
		return slot ? *reinterpret_cast<RE::PlayerCharacter* const*>(*slot) : nullptr;
	}

	RE::TESForm* Lookup(const FormRef& a_ref)
	{
		auto* data = RE::TESDataHandler::GetSingleton();
		const auto id = data ? data->LookupFormID(a_ref.id, a_ref.plugin) : 0;
		if (id == 0) return nullptr;
		using FormMap = RE::BSTHashMap<std::uint32_t, RE::TESForm*>;
		const auto mapSlot = TryAddress(ids::TESForm_AllForms);
		const auto lockAddress = TryAddress(ids::TESForm_AllFormsMapLock);
		const auto map = mapSlot ? *reinterpret_cast<FormMap* const*>(*mapSlot) : nullptr;
		if (!map || !lockAddress) return nullptr;
		RE::BSAutoReadLock lock{ reinterpret_cast<RE::BSReadWriteLock*>(*lockAddress) };
		const auto it = map->find(id);
		return it != map->end() ? it->second : nullptr;
	}

	bool PlaySoundFile(const std::string& a_file)
	{
		auto* audio = RE::BSAudioManager::GetSingleton();
		if (!audio) return false;
		// The game's own calls with a loose file pass a path starting at "sound\", and these
		// flags and priority (seen in AE 1.11.240's callers of GetSoundHandleByFile).
		const RE::BSResource::ID id{ a_file.c_str() };
		RE::BSSoundHandle handle;
		audio->GetSoundHandleByFile(handle, id, 0x91, 0x80);
		return handle.IsValid() && handle.Play();
	}
}
