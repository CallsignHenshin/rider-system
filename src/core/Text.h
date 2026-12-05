#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <string_view>

// Small text helpers shared by the INI-style parsers (Config, AnimRules).
namespace rcats::text
{
	[[nodiscard]] inline std::string_view Trim(std::string_view a_text) noexcept
	{
		while (!a_text.empty() && std::isspace(static_cast<unsigned char>(a_text.front()))) a_text.remove_prefix(1);
		while (!a_text.empty() && std::isspace(static_cast<unsigned char>(a_text.back()))) a_text.remove_suffix(1);
		return a_text;
	}

	[[nodiscard]] inline bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept
	{
		return std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
			return std::tolower(x) == std::tolower(y);
		});
	}

	[[nodiscard]] inline std::optional<bool> ParseBool(std::string_view a_text) noexcept
	{
		for (auto t : { "1", "true", "on", "yes" }) {
			if (EqualsIgnoreCase(a_text, t)) return true;
		}
		for (auto f : { "0", "false", "off", "no" }) {
			if (EqualsIgnoreCase(a_text, f)) return false;
		}
		return std::nullopt;
	}

	[[nodiscard]] inline std::optional<float> ParseFloat(std::string_view a_text) noexcept
	{
		float value = 0.0f;
		const auto [ptr, ec] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value);
		if (ec != std::errc{} || ptr != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	[[nodiscard]] inline std::optional<int> ParseInt(std::string_view a_text) noexcept
	{
		int value = 0;
		const auto [ptr, ec] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value);
		if (ec != std::errc{} || ptr != a_text.data() + a_text.size()) {
			return std::nullopt;
		}
		return value;
	}

	// Calls a_fn(item) for each trimmed, non-empty comma-separated item.
	template <class F>
	void ForEachListItem(std::string_view a_text, F&& a_fn)
	{
		while (!a_text.empty()) {
			const auto comma = a_text.find(',');
			if (const auto item = Trim(a_text.substr(0, comma)); !item.empty()) {
				a_fn(item);
			}
			a_text = comma == std::string_view::npos ? std::string_view{} : a_text.substr(comma + 1);
		}
	}

	// Calls a_fn(lineNo, line) for each line (1-based), with any trailing '\r' removed.
	template <class F>
	void ForEachLine(std::string_view a_text, F&& a_fn)
	{
		std::size_t lineNo = 0;
		while (!a_text.empty()) {
			++lineNo;
			const auto nl = a_text.find('\n');
			auto line = a_text.substr(0, nl);
			if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
			a_fn(lineNo, line);
			a_text = nl == std::string_view::npos ? std::string_view{} : a_text.substr(nl + 1);
		}
	}
}
