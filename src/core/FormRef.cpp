#include "core/FormRef.h"

#include "core/Text.h"

#include <charconv>

namespace rcats
{
	std::optional<FormRef> ParseFormRef(std::string_view a_text)
	{
		const auto colon = a_text.rfind(':');
		if (colon == std::string_view::npos) return std::nullopt;
		const auto plugin = text::Trim(a_text.substr(0, colon));
		auto digits = text::Trim(a_text.substr(colon + 1));
		if (digits.starts_with("0x") || digits.starts_with("0X")) digits.remove_prefix(2);
		std::uint32_t id = 0;
		const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id, 16);
		if (plugin.empty() || digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || id == 0 || id > 0xFFFFFF) {
			return std::nullopt;
		}
		return FormRef{ std::string(plugin), id };
	}
}
