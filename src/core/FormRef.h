#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rcats
{
	// A form as "Plugin.esp:0x800": the ID without its load order part.
	struct FormRef
	{
		std::string plugin;
		std::uint32_t id{ 0 };
	};
	[[nodiscard]] std::optional<FormRef> ParseFormRef(std::string_view a_text);
}
