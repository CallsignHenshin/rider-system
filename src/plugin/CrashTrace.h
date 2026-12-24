#pragma once

namespace rcats::plugin
{
	// Logs who made the call when the C runtime ends the game over an invalid argument. That exit
	// (0xC0000409 in ucrtbase.dll) skips every exception handler, so crash loggers never see it.
	// The game still ends exactly as it would have.
	void InstallCrashTrace();
}
