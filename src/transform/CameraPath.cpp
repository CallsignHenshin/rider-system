#include "transform/CameraPath.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace rcats::transform
{
	namespace
	{
		constexpr double kHandOff = 0.2;       // seconds to glide back to the game's camera
		constexpr float kTargetHeight = 105.0f;  // chest

		// Just enough JSON for path files: walks the text once and hands values to callbacks, so
		// unknown fields are skipped. Any mistake makes ok() false and stays that way.
		class JsonReader
		{
		public:
			explicit JsonReader(std::string_view a_text) noexcept : _rest(a_text) {}

			[[nodiscard]] bool ok() const noexcept { return _ok; }
			[[nodiscard]] bool AtEnd() noexcept
			{
				SkipSpace();
				return _rest.empty();
			}

			// a_field(name) must read or Skip() the value.
			template <class F>
			void Object(F a_field)
			{
				List('{', '}', [&]() {
					const auto name = String();
					Expect(':');
					if (_ok) a_field(name);
				});
			}
			template <class F>
			void Array(F a_item)
			{
				List('[', ']', a_item);
			}
			double Number()
			{
				SkipSpace();
				double value = 0.0;
				const auto [end, error] = std::from_chars(_rest.data(), _rest.data() + _rest.size(), value);
				if (error != std::errc{} || !std::isfinite(value)) {
					_ok = false;
					return 0.0;
				}
				_rest.remove_prefix(static_cast<std::size_t>(end - _rest.data()));
				return value;
			}
			template <std::size_t N>
			std::array<float, N> Floats()
			{
				std::array<float, N> values{};
				std::size_t count = 0;
				Array([&]() {
					const auto value = static_cast<float>(Number());
					if (count < N) values[count] = value;
					++count;
				});
				if (count != N) _ok = false;
				return values;
			}
			void Skip()
			{
				SkipSpace();
				if (_rest.empty() || ++_depth > 32) {
					_ok = false;
					return;
				}
				const char c = _rest.front();
				if (c == '{') Object([this](std::string_view) { Skip(); });
				else if (c == '[') Array([this]() { Skip(); });
				else if (c == '"') (void)String();
				else if (c == 't') Word("true");
				else if (c == 'f') Word("false");
				else if (c == 'n') Word("null");
				else (void)Number();
				--_depth;
			}

		private:
			void SkipSpace() noexcept
			{
				_rest.remove_prefix(std::min(_rest.find_first_not_of(" \t\r\n"), _rest.size()));
			}
			bool Take(char a_c) noexcept
			{
				SkipSpace();
				if (_rest.empty() || _rest.front() != a_c) return false;
				_rest.remove_prefix(1);
				return true;
			}
			void Expect(char a_c) noexcept
			{
				if (!Take(a_c)) _ok = false;
			}
			void Word(std::string_view a_word) noexcept
			{
				if (_rest.starts_with(a_word)) _rest.remove_prefix(a_word.size());
				else _ok = false;
			}
			// Escapes stay as written: the names we look for have none.
			std::string_view String() noexcept
			{
				Expect('"');
				std::size_t end = 0;
				while (end < _rest.size() && _rest[end] != '"') end += _rest[end] == '\\' ? 2 : 1;
				if (!_ok || end >= _rest.size()) {
					_ok = false;
					return {};
				}
				const auto value = _rest.substr(0, end);
				_rest.remove_prefix(end + 1);
				return value;
			}
			template <class F>
			void List(char a_open, char a_close, F a_item)
			{
				Expect(a_open);
				if (!_ok || Take(a_close)) return;
				do {
					a_item();
				} while (_ok && Take(','));
				Expect(a_close);
			}

			std::string_view _rest;
			int _depth{ 0 };
			bool _ok{ true };
		};

		float Dot(const Vec3& a_a, const Vec3& a_b) noexcept { return a_a.x * a_b.x + a_a.y * a_b.y + a_a.z * a_b.z; }
		Vec3 Cross(const Vec3& a_a, const Vec3& a_b) noexcept
		{
			return { a_a.y * a_b.z - a_a.z * a_b.y, a_a.z * a_b.x - a_a.x * a_b.z, a_a.x * a_b.y - a_a.y * a_b.x };
		}
		Vec3 Lerp(const Vec3& a_a, const Vec3& a_b, float a_t) noexcept
		{
			return { std::lerp(a_a.x, a_b.x, a_t), std::lerp(a_a.y, a_b.y, a_t), std::lerp(a_a.z, a_b.z, a_t) };
		}
		bool Normalize(Vec3& a_v) noexcept
		{
			const float length = std::sqrt(Dot(a_v, a_v));
			if (!(length > 0.001f)) return false;
			a_v = { a_v.x / length, a_v.y / length, a_v.z / length };
			return true;
		}
		bool Normalize(Quat& a_q) noexcept
		{
			const float length = std::sqrt(a_q.x * a_q.x + a_q.y * a_q.y + a_q.z * a_q.z + a_q.w * a_q.w);
			if (!(length > 0.001f)) return false;
			a_q = { a_q.x / length, a_q.y / length, a_q.z / length, a_q.w / length };
			return true;
		}
	}

	PathFrame CameraPath::Sample(double a_time) const noexcept
	{
		const auto next = std::ranges::upper_bound(frames, a_time, {}, &PathFrame::time);
		if (next == frames.begin()) return frames.front();
		if (next == frames.end()) return frames.back();
		const auto& a = *std::prev(next);
		const auto& b = *next;
		const auto t = static_cast<float>((a_time - a.time) / (b.time - a.time));

		// q and -q are the same rotation: without the sign the blend can go the long way round.
		const auto& p = a.rotation;
		const auto& q = b.rotation;
		const float sign = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0.0f ? -1.0f : 1.0f;
		PathFrame frame{ a_time, Lerp(a.position, b.position, t),
			{ std::lerp(p.x, q.x * sign, t), std::lerp(p.y, q.y * sign, t), std::lerp(p.z, q.z * sign, t), std::lerp(p.w, q.w * sign, t) } };
		if (!Normalize(frame.rotation)) frame.rotation = p;
		return frame;
	}

	std::expected<CameraPath, std::string> ParseCameraPath(std::string_view a_json)
	{
		CameraPath path;
		std::optional<double> start;
		std::optional<double> end;
		std::optional<std::string> problem;

		JsonReader json{ a_json };
		json.Object([&](std::string_view a_name) {
			if (a_name == "duration") path.duration = json.Number();
			else if (a_name == "camera_start") start = json.Number();
			else if (a_name == "camera_end") end = json.Number();
			else if (a_name == "frames") {
				json.Array([&]() {
					PathFrame frame;
					bool hasTime = false;
					bool hasPosition = false;
					bool hasRotation = false;
					json.Object([&](std::string_view a_field) {
						if (a_field == "t") {
							frame.time = json.Number();
							hasTime = true;
						} else if (a_field == "pos") {
							const auto v = json.Floats<3>();
							frame.position = { v[0], v[1], v[2] };
							hasPosition = true;
						} else if (a_field == "rot") {
							const auto v = json.Floats<4>();
							frame.rotation = { v[0], v[1], v[2], v[3] };
							hasRotation = true;
						} else {
							json.Skip();
						}
					});
					if (!json.ok() || problem) return;
					if (!hasTime || !hasPosition || !hasRotation || !Normalize(frame.rotation)) {
						problem = std::format("frame {} needs t, pos and rot", path.frames.size());
					} else if (!path.frames.empty() && frame.time <= path.frames.back().time) {
						problem = std::format("frame {} is not later than the one before", path.frames.size());
					}
					path.frames.push_back(frame);
				});
			} else {
				json.Skip();
			}
		});
		if (!json.ok() || !json.AtEnd()) return std::unexpected("not valid JSON, or a value of the wrong kind");
		if (problem) return std::unexpected(*problem);
		if (path.frames.empty()) return std::unexpected("it has no frames");

		path.start = start.value_or(path.frames.front().time);
		path.end = end.value_or(path.frames.back().time);
		if (!(path.end > path.start)) return std::unexpected("camera_end is not after camera_start");
		return path;
	}

	void PathTrack::Start(std::shared_ptr<const CameraPath> a_path) noexcept
	{
		_path = std::move(a_path);
		_elapsed = 0.0;
	}

	bool PathTrack::Active() const noexcept
	{
		return _path && _elapsed < _path->end + kHandOff;
	}

	std::optional<PathTrack::Shot> PathTrack::Current() const noexcept
	{
		if (!Active() || _elapsed < _path->start) return std::nullopt;
		Shot shot{ _path->Sample(std::min(_elapsed, _path->end)) };
		if (_elapsed > _path->end) {
			const auto left = static_cast<float>(1.0 - (_elapsed - _path->end) / kHandOff);
			shot.weight = left * left * (3.0f - 2.0f * left);
		}
		return shot;
	}

	CameraView PlacePathFrame(const PathFrame& a_frame, const Vec3& a_feet, float a_heading) noexcept
	{
		const float s = std::sin(a_heading);
		const float c = std::cos(a_heading);
		const auto toWorld = [&](const Vec3& a_v) { return Vec3{ a_v.x * c + a_v.y * s, a_v.y * c - a_v.x * s, a_v.z }; };

		const auto& [x, y, z, w] = a_frame.rotation;
		const auto offset = toWorld(a_frame.position);
		CameraView view;
		view.position = { a_feet.x + offset.x, a_feet.y + offset.y, a_feet.z + offset.z };
		view.target = { a_feet.x, a_feet.y, a_feet.z + kTargetHeight };
		view.forward = toWorld({ 2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w) });
		view.up = toWorld({ 2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y) });
		view.right = Cross(view.forward, view.up);
		return view;
	}

	CameraView BlendViews(const CameraView& a_from, const CameraView& a_to, float a_weight) noexcept
	{
		auto view = a_to;
		view.position = Lerp(a_from.position, a_to.position, a_weight);
		auto forward = Lerp(a_from.forward, a_to.forward, a_weight);
		auto right = Cross(forward, Lerp(a_from.up, a_to.up, a_weight));
		// Fails only for views facing opposite ways, which have no in-between: use the nearer one.
		if (!Normalize(forward) || !Normalize(right)) {
			const auto& nearer = a_weight < 0.5f ? a_from : a_to;
			view.right = nearer.right;
			view.forward = nearer.forward;
			view.up = nearer.up;
			return view;
		}
		view.right = right;
		view.forward = forward;
		view.up = Cross(right, forward);
		return view;
	}
}
