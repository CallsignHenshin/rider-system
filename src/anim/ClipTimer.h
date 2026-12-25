#pragma once

#include <algorithm>
#include <optional>

namespace rcats::anim
{
	// Counts down the play time left of a clip that can't end itself (see DynamicIdleBackend).
	// Not thread safe.
	class ClipTimer
	{
	public:
		void Start(double a_seconds) { _left = a_seconds; }
		void Cancel() { _left.reset(); }
		[[nodiscard]] bool Active() const { return _left.has_value(); }

		// Every frame. True once, when the time is up.
		bool OnFrame(double a_now, bool a_paused)
		{
			// A long gap is a hitch or a menu, during which the clip didn't move either.
			const double passed = _lastFrame < 0.0 ? 0.0 : std::clamp(a_now - _lastFrame, 0.0, 0.1);
			_lastFrame = a_now;
			if (!_left || a_paused || (*_left -= passed) > 0.0) return false;
			_left.reset();
			return true;
		}

	private:
		std::optional<double> _left;
		double _lastFrame{ -1.0 };
	};
}
