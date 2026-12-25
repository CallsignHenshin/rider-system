#include "core/BytePattern.h"

#include <optional>

namespace rcats
{
	namespace
	{
		std::optional<int> HexDigit(char a_c) noexcept
		{
			if (a_c >= '0' && a_c <= '9') return a_c - '0';
			if (a_c >= 'a' && a_c <= 'f') return a_c - 'a' + 10;
			if (a_c >= 'A' && a_c <= 'F') return a_c - 'A' + 10;
			return std::nullopt;
		}

		// Calls a_fn(byte or -1 for wildcard) per token; false if any token is malformed.
		template <class Fn>
		bool ForEachToken(std::string_view a_pattern, Fn&& a_fn) noexcept
		{
			std::size_t i = 0;
			while (i < a_pattern.size()) {
				if (a_pattern[i] == ' ') {
					++i;
					continue;
				}
				auto end = a_pattern.find(' ', i);
				if (end == std::string_view::npos) {
					end = a_pattern.size();
				}
				const auto token = a_pattern.substr(i, end - i);
				i = end;
				if (token == "?" || token == "??") {
					if (!a_fn(-1)) return true;
					continue;
				}
				if (token.size() != 2) return false;
				const auto hi = HexDigit(token[0]);
				const auto lo = HexDigit(token[1]);
				if (!hi || !lo) return false;
				if (!a_fn(*hi * 16 + *lo)) return true;
			}
			return true;
		}
	}

	std::size_t PatternLength(std::string_view a_pattern) noexcept
	{
		std::size_t n = 0;
		if (!ForEachToken(a_pattern, [&](int) { ++n; return true; })) {
			return 0;
		}
		return n;
	}

	namespace
	{
		// a_skip: how many bytes at the start may be anything.
		bool MatchesFrom(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern, std::size_t a_skip) noexcept;
	}

	bool MatchesPattern(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern) noexcept
	{
		return MatchesFrom(a_bytes, a_pattern, 0);
	}

	bool MatchesHookedPattern(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern) noexcept
	{
		// The two jumps hook libraries write: E9 + 32-bit distance (5 bytes), and FF 25 + 32-bit
		// distance to the address, which often follows directly (14 bytes). The last instruction
		// a long jump cuts into may be padded, so a little more is skipped there.
		std::size_t skip = 0;
		if (a_bytes.size() >= 5 && a_bytes[0] == 0xE9) {
			skip = 5;
		} else if (a_bytes.size() >= 6 && a_bytes[0] == 0xFF && a_bytes[1] == 0x25) {
			skip = 16;
		}
		// Enough has to be left to still recognise the function.
		constexpr std::size_t kLeft = 12;
		return skip != 0 && PatternLength(a_pattern) >= skip + kLeft && MatchesFrom(a_bytes, a_pattern, skip);
	}

	namespace
	{
		bool MatchesFrom(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern, std::size_t a_skip) noexcept
		{
			const auto length = PatternLength(a_pattern);
			if (length == 0 || a_bytes.size() < length) {
				return false;
			}
			std::size_t pos = 0;
			bool ok = true;
			ForEachToken(a_pattern, [&](int a_byte) {
				if (pos >= a_skip && a_byte >= 0 && a_bytes[pos] != static_cast<std::uint8_t>(a_byte)) {
					ok = false;
					return false;
				}
				++pos;
				return true;
			});
			return ok;
		}
	}
}
