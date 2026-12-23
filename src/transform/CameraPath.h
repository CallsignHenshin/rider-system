#pragma once

#include "transform/CameraScript.h"

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Recorded camera motion for a transformation, engine-free part: one camera pose per frame, exported
// from an animation that has a camera bone. Hand-written shots are in CameraScript.
//
// A path is in the player's own space: x = right, y = forward, z = up, game units, from their feet.
namespace rcats::transform
{
	struct Quat
	{
		float x{ 0.0f };
		float y{ 0.0f };
		float z{ 0.0f };
		float w{ 1.0f };
	};

	struct PathFrame
	{
		double time{ 0.0 };  // seconds into the clip
		Vec3 position;
		Quat rotation;  // the camera looks along its +y, with +z up
	};

	struct CameraPath
	{
		double duration{ 0.0 };  // seconds the clip runs
		double start{ 0.0 };     // when to take the camera, and when to give it back
		double end{ 0.0 };
		std::vector<PathFrame> frames;  // at least one, sorted by time

		// Between the two frames around a_time.
		[[nodiscard]] PathFrame Sample(double a_time) const noexcept;
	};
	// Reads the JSON file AnimBridge's camerapath command writes. The error says what is wrong with it.
	[[nodiscard]] std::expected<CameraPath, std::string> ParseCameraPath(std::string_view a_json);

	// Plays a path, then glides back to the game's camera.
	class PathTrack
	{
	public:
		struct Shot
		{
			PathFrame frame;
			float weight{ 1.0f };  // 1 = all path, 0 = all game camera
		};
		void Start(std::shared_ptr<const CameraPath> a_path) noexcept;
		void Cancel() noexcept { _path.reset(); }
		void Advance(double a_seconds) noexcept { _elapsed += a_seconds; }
		[[nodiscard]] bool Active() const noexcept;
		// Nothing outside the path's camera time: the game's own camera shows.
		[[nodiscard]] std::optional<Shot> Current() const noexcept;

	private:
		std::shared_ptr<const CameraPath> _path;
		double _elapsed{ 0.0 };
	};

	// a_feet, a_heading: as for PlaceCamera. The target is on the player's axis at chest height: only
	// what KeepClear measures from, not where the camera looks.
	[[nodiscard]] CameraView PlacePathFrame(const PathFrame& a_frame, const Vec3& a_feet, float a_heading) noexcept;

	// a_weight = 1 is all a_to. The target is a_to's.
	[[nodiscard]] CameraView BlendViews(const CameraView& a_from, const CameraView& a_to, float a_weight) noexcept;
}
