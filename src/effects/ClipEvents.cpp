#include "effects/ClipEvents.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace rcats::effects
{
	namespace
	{
		// Bounds-checked little-endian reads: a damaged file must only fail to parse.
		class Bytes
		{
		public:
			explicit Bytes(std::string_view a_data) :
				_data(a_data)
			{}

			template <class T>
			[[nodiscard]] std::optional<T> At(std::size_t a_offset) const
			{
				if (a_offset > _data.size() || _data.size() - a_offset < sizeof(T)) return std::nullopt;
				T value;
				std::memcpy(&value, _data.data() + a_offset, sizeof(T));
				return value;
			}
			[[nodiscard]] std::optional<std::string_view> Text(std::size_t a_offset) const
			{
				if (a_offset >= _data.size()) return std::nullopt;
				const auto end = _data.find('\0', a_offset);
				if (end == std::string_view::npos) return std::nullopt;
				return _data.substr(a_offset, end - a_offset);
			}

		private:
			std::string_view _data;
		};

		// A packfile section: where its data starts, then where each table starts relative to that.
		struct Section
		{
			std::uint32_t start{ 0 };
			std::uint32_t localFixups{ 0 };
			std::uint32_t globalFixups{ 0 };
			std::uint32_t virtualFixups{ 0 };
			std::uint32_t exports{ 0 };
		};

		// hkaAnimation and its hkaAnnotationTracks, 64-bit layout.
		constexpr std::size_t kDuration = 0x14;
		constexpr std::size_t kTracks = 0x28;
		constexpr std::size_t kTrackStride = 0x18;       // name, then the array of annotations
		constexpr std::size_t kTrackAnnotations = 0x08;
		constexpr std::size_t kAnnotationStride = 0x10;  // time, padding, text
		constexpr std::size_t kAnnotationText = 0x08;
		constexpr std::size_t kArrayCount = 0x08;
	}

	std::optional<ClipInfo> ReadClip(std::string_view a_file)
	{
		const Bytes file{ a_file };
		if (file.At<std::uint32_t>(0) != 0x57E0E057u || file.At<std::uint32_t>(4) != 0x10C0C010u || file.At<std::uint8_t>(0x10) != 8) {
			return std::nullopt;
		}
		const auto sectionCount = file.At<std::int32_t>(0x14).value_or(0);
		const std::size_t headers = 0x40 + static_cast<std::size_t>(std::max<std::int16_t>(file.At<std::int16_t>(0x3E).value_or(0), 0));
		std::optional<Section> names;
		std::optional<Section> data;
		for (std::int32_t i = 0; i < std::min(sectionCount, 8); ++i) {
			const auto header = headers + static_cast<std::size_t>(i) * 0x40;
			const auto name = file.Text(header);
			const auto section = file.At<Section>(header + 0x14);
			if (!name || !section) return std::nullopt;
			if (*name == "__classnames__") names = section;
			if (*name == "__data__") data = section;
		}
		if (!names || !data) return std::nullopt;

		// Pointers are stored as zero and listed here: where each one is -> where it points.
		const std::size_t base = data->start;
		std::unordered_map<std::int64_t, std::int64_t> pointers;
		for (std::size_t at = base + data->localFixups; at + 8 <= base + data->globalFixups; at += 8) {
			const auto from = file.At<std::int32_t>(at);
			const auto to = file.At<std::int32_t>(at + 4);
			if (!from || !to) return std::nullopt;
			if (*from >= 0 && *to >= 0) pointers.emplace(*from, *to);
		}
		const auto follow = [&](std::size_t a_offset) -> std::optional<std::size_t> {
			const auto it = pointers.find(static_cast<std::int64_t>(a_offset));
			return it != pointers.end() ? std::optional{ static_cast<std::size_t>(it->second) } : std::nullopt;
		};

		ClipInfo info;
		auto& events = info.events;
		bool found = false;
		for (std::size_t at = base + data->virtualFixups; at + 12 <= base + data->exports; at += 12) {
			const auto object = file.At<std::int32_t>(at);
			const auto nameAt = file.At<std::int32_t>(at + 8);
			if (!object || !nameAt) return std::nullopt;
			if (*object < 0 || *nameAt < 0) continue;
			const auto type = file.Text(static_cast<std::size_t>(names->start) + static_cast<std::size_t>(*nameAt));
			if (!type || !type->starts_with("hka") || !type->ends_with("Animation")) continue;
			found = true;
			if (const auto length = file.At<float>(base + static_cast<std::size_t>(*object) + kDuration); length && *length > 0.0f) {
				info.length = std::max(info.length, static_cast<double>(*length));
			}

			const auto tracksField = static_cast<std::size_t>(*object) + kTracks;
			const auto tracks = follow(tracksField);
			const auto trackCount = file.At<std::int32_t>(base + tracksField + kArrayCount).value_or(0);
			for (std::int32_t t = 0; tracks && t < trackCount; ++t) {
				const auto field = *tracks + static_cast<std::size_t>(t) * kTrackStride + kTrackAnnotations;
				const auto count = file.At<std::int32_t>(base + field + kArrayCount);
				if (!count) return std::nullopt;
				const auto first = follow(field);
				for (std::int32_t i = 0; first && i < *count; ++i) {
					const auto annotation = *first + static_cast<std::size_t>(i) * kAnnotationStride;
					const auto time = file.At<float>(base + annotation);
					if (!time) return std::nullopt;
					const auto textAt = follow(annotation + kAnnotationText);
					const auto text = textAt ? file.Text(base + *textAt) : std::nullopt;
					if (text && !text->empty() && *time >= 0.0f) events.push_back({ *time, std::string(*text) });
				}
			}
		}
		if (!found) return std::nullopt;
		std::ranges::stable_sort(events, {}, &ClipEvent::time);
		return info;
	}

	std::optional<std::vector<ClipEvent>> ReadClipEvents(std::string_view a_file)
	{
		auto info = ReadClip(a_file);
		return info ? std::optional{ std::move(info->events) } : std::nullopt;
	}
}
