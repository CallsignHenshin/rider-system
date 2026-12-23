#include "transform/CameraScript.h"

#include "core/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace rcats::transform
{
	namespace
	{
		constexpr float kWallMargin = 12.0f;   // stay this far from what was hit, or it gets clipped into
		constexpr float kMinDistance = 35.0f;  // closer than this only shows the inside of a head

		Vec3 operator-(const Vec3& a_a, const Vec3& a_b) noexcept { return { a_a.x - a_b.x, a_a.y - a_b.y, a_a.z - a_b.z }; }
		float Length(const Vec3& a_v) noexcept { return std::sqrt(a_v.x * a_v.x + a_v.y * a_v.y + a_v.z * a_v.z); }
		Vec3 Cross(const Vec3& a_a, const Vec3& a_b) noexcept
		{
			return { a_a.y * a_b.z - a_a.z * a_b.y, a_a.z * a_b.x - a_a.x * a_b.z, a_a.x * a_b.y - a_a.y * a_b.x };
		}
	}

	std::optional<CameraKey> ParseCameraKey(std::string_view a_text)
	{
		std::array<std::string_view, 6> fields;
		std::size_t count = 0;
		for (bool more = true; more;) {
			if (count == fields.size()) return std::nullopt;
			const auto comma = a_text.find(',');
			fields[count++] = text::Trim(a_text.substr(0, comma));
			more = comma != std::string_view::npos;
			if (more) a_text.remove_prefix(comma + 1);
		}
		const auto time = text::ParseFloat(fields[0]);
		if (count < 2 || !time || !(*time >= 0.0f)) return std::nullopt;

		CameraKey key;
		key.time = *time;
		if (text::EqualsIgnoreCase(fields[1], "end")) {
			key.move = CameraMove::kEnd;
			return count == 2 ? std::optional{ key } : std::nullopt;
		}
		if (text::EqualsIgnoreCase(fields[1], "move")) key.move = CameraMove::kMove;
		else if (!text::EqualsIgnoreCase(fields[1], "cut")) return std::nullopt;
		if (count != 6) return std::nullopt;

		const std::array<float*, 4> values{ &key.pose.angle, &key.pose.distance, &key.pose.height, &key.pose.look };
		for (std::size_t i = 0; i < values.size(); ++i) {
			const auto value = text::ParseFloat(fields[i + 2]);
			if (!value || !std::isfinite(*value)) return std::nullopt;
			*values[i] = *value;
		}
		// Straight above or below the player there is no "up" to hold the picture by.
		if (key.pose.distance < 1.0f) return std::nullopt;
		return key;
	}

	void CameraTrack::Start(std::vector<CameraKey> a_keys)
	{
		_keys = std::move(a_keys);
		_elapsed = 0.0;
	}

	std::optional<CameraPose> CameraTrack::Current() const noexcept
	{
		if (!Active() || _elapsed < _keys.front().time) return std::nullopt;
		// Active: a key later than now exists, so next is valid, and now >= the first key.
		const auto next = std::ranges::upper_bound(_keys, _elapsed, {}, &CameraKey::time);
		const auto& from = *std::prev(next);
		if (from.move == CameraMove::kEnd) return std::nullopt;
		if (next->move != CameraMove::kMove) return from.pose;

		const double span = next->time - from.time;
		const auto t = static_cast<float>(span > 0.0 ? (_elapsed - from.time) / span : 1.0);
		const float eased = t * t * (3.0f - 2.0f * t);  // starts and stops gently
		const auto& a = from.pose;
		const auto& b = next->pose;
		return CameraPose{ std::lerp(a.angle, b.angle, eased), std::lerp(a.distance, b.distance, eased),
			std::lerp(a.height, b.height, eased), std::lerp(a.look, b.look, eased) };
	}

	CameraView PlaceCamera(const CameraPose& a_pose, const Vec3& a_feet, float a_heading) noexcept
	{
		const float angle = a_heading + a_pose.angle * std::numbers::pi_v<float> / 180.0f;
		CameraView view;
		view.position = { a_feet.x + std::sin(angle) * a_pose.distance, a_feet.y + std::cos(angle) * a_pose.distance, a_feet.z + a_pose.height };
		view.target = { a_feet.x, a_feet.y, a_feet.z + a_pose.look };

		const auto unit = [](const Vec3& a_v) {
			const float length = Length(a_v);
			return Vec3{ a_v.x / length, a_v.y / length, a_v.z / length };
		};
		view.forward = unit(view.target - view.position);
		view.right = unit(Cross(view.forward, { 0.0f, 0.0f, 1.0f }));
		view.up = Cross(view.right, view.forward);
		return view;
	}

	std::optional<Vec3> KeepClear(const CameraView& a_view, float a_hitFraction) noexcept
	{
		const auto arm = a_view.position - a_view.target;
		const float length = Length(arm);
		const float room = std::min(length, length * a_hitFraction - kWallMargin);
		if (!(room >= kMinDistance)) return std::nullopt;
		const float scale = room / length;
		return Vec3{ a_view.target.x + arm.x * scale, a_view.target.y + arm.y * scale, a_view.target.z + arm.z * scale };
	}
}
