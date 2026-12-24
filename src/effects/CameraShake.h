#pragma once

namespace rcats::effects
{
	// A short shake that dies away, as an offset of the camera in its own plane.
	class CameraShake
	{
	public:
		struct Offset
		{
			float right{ 0.0f };  // game units
			float up{ 0.0f };
		};

		// a_strength: 1 is violent; hits are around 0.2 to 0.4. The strongest one running wins, so
		// quick hits can't add up to something unwatchable.
		void Add(float a_strength, float a_seconds) noexcept;
		void Cancel() noexcept { _left = 0.0; }
		void Advance(double a_seconds) noexcept;
		[[nodiscard]] bool Active() const noexcept { return _left > 0.0; }
		[[nodiscard]] Offset Current() const noexcept;

	private:
		[[nodiscard]] float Strength() const noexcept;  // now, after decay

		float _strength{ 0.0f };
		double _length{ 0.0 };
		double _left{ 0.0 };
		double _clock{ 0.0 };
	};
}
