#include "PCH.h"

#include "CrashTrace.h"

#include "core/Log.h"

#include <cstdlib>

#include <Windows.h>

namespace rcats::plugin
{
	namespace
	{
		_invalid_parameter_handler g_previous{ nullptr };

		std::string Describe(void* a_address)
		{
			HMODULE module = nullptr;
			char path[MAX_PATH]{};
			if (!::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(a_address), &module) ||
				!::GetModuleFileNameA(module, path, MAX_PATH)) {
				return std::format("{}", a_address);
			}
			const std::string_view file{ path };
			return std::format("{}+{:X}", file.substr(file.find_last_of('\\') + 1), reinterpret_cast<std::uintptr_t>(a_address) - reinterpret_cast<std::uintptr_t>(module));
		}

		void __cdecl OnInvalidParameter(const wchar_t* a_expression, const wchar_t* a_function, const wchar_t* a_file, unsigned int a_line, std::uintptr_t a_reserved)
		{
			// Logging could end up here again; report the first only.
			static std::atomic_flag reported;
			if (!reported.test_and_set()) {
				void* frames[48]{};
				const auto count = ::RtlCaptureStackBackTrace(0, 48, frames, nullptr);
				log::Error("Crash: a C runtime function was given an invalid argument (thread {}); called from:", ::GetCurrentThreadId());
				for (unsigned i = 0; i < count; ++i) {
					log::Error("  [{}] {}", i, Describe(frames[i]));
				}
			}
			// With a handler set, the runtime would carry on after we return; without one it ends the game.
			if (g_previous) g_previous(a_expression, a_function, a_file, a_line, a_reserved);
			else _invoke_watson(a_expression, a_function, a_file, a_line, a_reserved);
		}
	}

	void InstallCrashTrace()
	{
		// One handler for the whole process: the game and nearly all plugins share ucrtbase.dll.
		g_previous = _set_invalid_parameter_handler(&OnInvalidParameter);
		log::Info("Crash trace: watching for invalid C runtime arguments{}", g_previous ? " (another handler runs after ours)" : "");
	}
}
