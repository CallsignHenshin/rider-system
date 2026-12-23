#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// Scripted camera shots for a transformation, engine-free part: where the camera is and when.
// Everything is relative to the player, so shots work anywhere and with any clip.
namespace rcats::transform
{
	struct CameraPose
	{
		float angle{ 0.0f };     // degrees around the player: 0 = in front, 90 = their right, 180 = behind
		float distance{ 0.0f };  // game units, horizontally (a person is about 128 tall)
		float height{ 0.0f };    // of the camera, above the player's feet
		float look{ 0.0f };      // height of the point on the player it looks at
	};

	enum class CameraMove : std::uint8_t
	{
		kCut,   // jump to the pose at this time
		kMove,  // glide from the previous pose, arriving at this time
		kEnd    // give the camera back
	};

	struct CameraKey
	{
		double time{ 0.0 };  // seconds after the start
		CameraMove move{ CameraMove::kCut };
		CameraPose pose{};
	};
	// "time, cut|move, angle, distance, height, look" or "time, end"
	[[nodiscard]] std::optional<CameraKey> ParseCameraKey(std::string_view a_text);

	// Plays a list of keys, sorted by time. Without an end key it ends at the last one.
	class CameraTrack
	{
	public:
		void Start(std::vector<CameraKey> a_keys);
		void Cancel() noexcept { _keys.clear(); }
		void Advance(double a_seconds) noexcept { _elapsed += a_seconds; }
		[[nodiscard]] bool Active() const noexcept { return !_keys.empty() && _elapsed < _keys.back().time; }
		// Nothing before the first key and after the end: the game's own camera shows.
		[[nodiscard]] std::optional<CameraPose> Current() const noexcept;

	private:
		std::vector<CameraKey> _keys;
		double _elapsed{ 0.0 };
	};

	struct Vec3
	{
		float x{ 0.0f };
		float y{ 0.0f };
		float z{ 0.0f };
	};

	struct CameraView
	{
		Vec3 position;
		Vec3 target;
		// Unit vectors, world space.
		Vec3 right;
		Vec3 forward;
		Vec3 up;
	};
	// a_heading: the direction the player faces, radians, clockwise from north (+Y) as in the game.
	[[nodiscard]] CameraView PlaceCamera(const CameraPose& a_pose, const Vec3& a_feet, float a_heading) noexcept;

	// Pulls the camera in when something is between it and the target: a_hitFraction is how far
	// along target -> camera the obstacle is (0-1). Nothing if that leaves no room for a shot.
	[[nodiscard]] std::optional<Vec3> KeepClear(const CameraView& a_view, float a_hitFraction) noexcept;
}
