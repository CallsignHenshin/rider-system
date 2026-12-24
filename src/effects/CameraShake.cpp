#include "effects/CameraShake.h"

#include <algorithm>
#include <cmath>

namespace rcats::effects
{
	void CameraShake::Add(float a_strength, float a_seconds) noexcept
	{
		const float strength = std::clamp(a_strength, 0.0f, 1.0f);
		const double seconds = std::clamp(static_cast<double>(a_seconds), 0.0, 5.0);
		if (seconds <= 0.0 || strength < Strength()) return;
		_strength = strength;
		_length = _left = seconds;
	}

	void CameraShake::Advance(double a_seconds) noexcept
	{
		_left = std::max(0.0, _left - a_seconds);
		_clock += a_seconds;
	}

	float CameraShake::Strength() const noexcept
	{
		return _left > 0.0 ? _strength * static_cast<float>(_left / _length) : 0.0f;
	}

	CameraShake::Offset CameraShake::Current() const noexcept
	{
		constexpr float kUnits = 10.0f;  // at strength 1; the camera is usually 100 to 150 away
		const float size = kUnits * Strength();
		// Two rates that don't divide each other per axis, so it doesn't look like a circle.
		const auto t = static_cast<float>(std::fmod(_clock, 1000.0));
		return { size * (0.6f * std::sin(t * 71.0f) + 0.4f * std::sin(t * 113.0f)),
			size * (0.6f * std::cos(t * 83.0f) + 0.4f * std::sin(t * 131.0f)) };
	}
}
