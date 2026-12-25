#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rcats::effects
{
	// A named marker inside an animation clip (a Havok annotation), e.g. "SoundPlay.Whoosh".
	struct ClipEvent
	{
		double time{ 0.0 };  // seconds into the clip
		std::string name;
	};

	struct ClipInfo
	{
		double length{ 0.0 };  // seconds
		std::vector<ClipEvent> events;  // sorted by time
	};

	// Reads the length and markers from an .hkx clip's bytes. Nothing if it isn't a Fallout 4
	// (Havok 2014, 64-bit) animation file.
	//
	// Why read the file: the behavior graph only passes on events it knows by name, so a clip's own
	// markers never reach us through the engine's animation events.
	[[nodiscard]] std::optional<ClipInfo> ReadClip(std::string_view a_file);
	[[nodiscard]] std::optional<std::vector<ClipEvent>> ReadClipEvents(std::string_view a_file);
}
