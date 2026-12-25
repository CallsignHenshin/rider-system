#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace rcats
{
	// Checks machine code against a byte pattern such as "48 89 5C 24 ?? 55". Used to confirm
	// that an Address Library ID really points at the function we expect before calling it:
	// a wrong ID (it happens; see EngineIDs.h) would otherwise call some other function.
	//
	// Pattern: hex byte pairs separated by spaces; "??" (or "?") matches any byte.
	// Returns false for a malformed pattern, an empty pattern, or too few bytes.
	[[nodiscard]] bool MatchesPattern(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern) noexcept;

	// The same for a function that another plugin may have hooked: its first bytes are then a
	// jump to that plugin's code, and only what follows the jump can be compared. Such a
	// function is still safe to CALL (the game calls it through the hook as well), but its
	// first bytes must not be copied or moved. False when there is no jump at the start.
	[[nodiscard]] bool MatchesHookedPattern(std::span<const std::uint8_t> a_bytes, std::string_view a_pattern) noexcept;

	// Number of bytes a pattern covers, or 0 if it is malformed.
	[[nodiscard]] std::size_t PatternLength(std::string_view a_pattern) noexcept;
}
