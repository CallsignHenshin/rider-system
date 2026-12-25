#pragma once

#include <functional>

namespace rcats::plugin
{
	// Runs our work on the game's main thread, once per frame, before anything is drawn.
	//
	// F4SE tasks are not that: on AE they run on worker threads, while the main thread culls and
	// draws the same scene (in-game 2026-12-24: seven different threads, never the main one).
	// Adding or removing meshes, body looks and lights from there is the likely cause of crashes
	// in the shadow pass, where the game read draw commands that were no longer valid.
	bool InstallMainThread();
	[[nodiscard]] bool MainThreadReady() noexcept;

	// Runs a_work on the main thread at the start of the next frame, in the order posted. Without
	// the hook it becomes an F4SE task, as before. False if neither is there.
	bool PostToMain(std::function<void()> a_work);

	// Runs a_work on the main thread every frame, after what was posted. Call at load only.
	void EveryMainFrame(std::function<void()> a_work);

	// For work that must be on the main thread: logs a warning if it isn't.
	void ExpectMainThread(std::string_view a_what);
}
