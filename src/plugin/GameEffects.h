#pragma once

#include "core/FormRef.h"

// Engine calls that more than one layer uses to look things up and make them seen or heard.
// CommonLibF4's wrappers end the game if an ID is missing, so each user checks the ones it needs
// first (see EngineReady in TransformHook and EffectsHook).
namespace rcats::plugin
{
	[[nodiscard]] RE::PlayerCharacter* Player() noexcept;

	[[nodiscard]] RE::TESForm* Lookup(const FormRef& a_ref);
	template <class T>
	[[nodiscard]] T* Lookup(const FormRef& a_ref)
	{
		auto* form = Lookup(a_ref);
		return form ? form->As<T>() : nullptr;
	}

	// a_file: under Data, starting with Sound\. False if the game wouldn't play it.
	bool PlaySoundFile(const std::string& a_file);
}
