#include "PCH.h"

#include "MainThread.h"

#include "EngineIDs.h"
#include "HookEntry.h"

#include "core/Log.h"
#include "core/WorkQueue.h"

#include <Windows.h>

namespace rcats::plugin
{
	namespace
	{
		using OnIdle_t = void (*)(void*);
		OnIdle_t g_original{ nullptr };
		WorkQueue g_queue;
		std::vector<std::function<void()>> g_everyFrame;  // filled at load, before the first frame
		std::atomic<std::uint32_t> g_thread{ 0 };

		// Main::Run calls this once per turn of the main loop; it updates the game and then draws
		// the frame. Before it, the last frame is done and the next hasn't begun.
		void OnIdle(void* a_main)
		{
			if (const auto thread = GetCurrentThreadId(); g_thread != thread) {
				g_thread = thread;
				log::Info("Main thread: our work runs on thread {}", thread);
			}
			g_queue.Drain();
			for (const auto& run : g_everyFrame) run();
			g_original(a_main);
		}
	}

	bool InstallMainThread()
	{
		if (g_original) return true;
		const bool og = REX::FModule::IsRuntimeOG();
		g_original = HookEntry("Main::OnIdle", ids::Main_OnIdle, { og ? ids::kMainOnIdlePrologueOG : ids::kMainOnIdlePrologueAE }, og ? 5 : 7, &OnIdle);
		return g_original != nullptr;
	}

	bool MainThreadReady() noexcept { return g_original != nullptr; }

	bool PostToMain(std::function<void()> a_work)
	{
		if (g_original) {
			g_queue.Push(std::move(a_work));
			return true;
		}
		const auto tasks = F4SE::GetTaskInterface();
		if (!tasks) return false;
		tasks->AddTask(std::move(a_work));
		return true;
	}

	void EveryMainFrame(std::function<void()> a_work)
	{
		g_everyFrame.push_back(std::move(a_work));
	}

	void ExpectMainThread(std::string_view a_what)
	{
		static std::atomic<int> warned{ 0 };
		if (const auto thread = GetCurrentThreadId(); thread != g_thread && warned++ < 20) {
			log::Warn("Main thread: {} ran on thread {}, not {}", a_what, thread, g_thread.load());
		}
	}
}
