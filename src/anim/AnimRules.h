#pragma once

#include "input/InputLayer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rcats::anim
{
	using input::Direction;

	// The moment an animation is wanted for. Each one maps to something Input (or, later,
	// another layer) reports; rules pick a clip per slot.
	enum class Slot : std::uint8_t
	{
		kIdle,
		kLightAttack,
		kPowerAttack,
		kBlock,

		kCount
	};

	// What the actor has in hand, coarse enough to write rules against. kUnknown means the
	// engine side couldn't tell (or hasn't been wired yet); only "Weapon = Any" matches it.
	enum class WeaponClass : std::uint8_t
	{
		kUnknown,
		kUnarmed,
		kOneHandMelee,
		kTwoHandMelee,
		kRanged,

		kCount
	};

	// Actor states a rule can require or forbid, as bit flags.
	enum class State : std::uint8_t
	{
		kSneaking = 1 << 0,
		kSprinting = 1 << 1,
		kInAir = 1 << 2,
		kBlocking = 1 << 3,
	};
	using StateMask = std::uint8_t;

	[[nodiscard]] constexpr StateMask Bit(State a_state) noexcept { return static_cast<StateMask>(a_state); }

	[[nodiscard]] std::string_view ToString(Slot a_slot) noexcept;
	[[nodiscard]] std::string_view ToString(WeaponClass a_weapon) noexcept;
	[[nodiscard]] std::optional<Slot> ParseSlot(std::string_view a_text) noexcept;
	[[nodiscard]] std::optional<WeaponClass> ParseWeaponClass(std::string_view a_text) noexcept;
	[[nodiscard]] std::optional<Direction> ParseDirection(std::string_view a_text) noexcept;
	[[nodiscard]] std::optional<State> ParseState(std::string_view a_text) noexcept;

	// Whether the player has to be transformed. Attacks and blocks stay the game's own until the suit
	// is on, unless a rule says otherwise.
	enum class Suit : std::uint8_t
	{
		kOn,
		kOff,
		kAny,
	};

	// Everything a rule can test, filled in when an animation is wanted.
	struct AnimContext
	{
		Slot slot{ Slot::kIdle };
		Direction direction{ Direction::kNeutral };
		WeaponClass weapon{ WeaponClass::kUnknown };
		std::string stance{};  // free-form tag set by Combo/Movement later; empty = none
		std::string form{};    // free-form tag set by Transform later; empty = base form
		StateMask states{ 0 };
		bool suited{ false };  // wearing the transformation suit
		// Whether an attack or block clip could play at all (weapon drawn, right camera and
		// body, not staggered or down). Not a rule condition: when false, vanilla always plays.
		bool canPlay{ true };
	};

	// One attack of a string (see combo/ComboLayer.h).
	struct ComboHit
	{
		std::string clip;
		double from{ 0.0 };   // seconds into the clip: from here a press starts the next hit
		double until{ 0.0 };  // and from here it starts the string over
	};

	// One replacement: "in this situation, play this clip instead". Empty condition lists
	// mean "any". Among the rules that match, the highest Priority wins; on a tie, the one
	// defined first wins, so load order is predictable.
	struct AnimRule
	{
		std::string name;    // the [section] name, for logs
		std::string source;  // file it came from, for logs
		Slot slot{ Slot::kIdle };
		std::vector<Direction> directions{};
		std::vector<WeaponClass> weapons{};
		std::vector<std::string> stances{};
		std::vector<std::string> forms{};
		StateMask requiredStates{ 0 };
		StateMask forbiddenStates{ 0 };
		Suit suit{ Suit::kOn };  // rules for Idle: kAny unless set
		int priority{ 0 };
		std::string clip;    // .hkx path, relative to Data\Meshes (as the engine expects)
		std::vector<ComboHit> hits{};  // strings only, which have no clip
		bool enabled{ true };

		[[nodiscard]] bool Matches(const AnimContext& a_ctx) const noexcept;
	};

	struct AnimRulesLoadResult
	{
		std::vector<AnimRule> rules{};
		std::vector<std::string> warnings{};
	};

	// Parses a rules file (INI-style, one [section] per rule). Broken rules are reported and
	// skipped; the others still load. a_source names the file in rules and warnings.
	[[nodiscard]] AnimRulesLoadResult ParseAnimRules(std::string_view a_text, std::string_view a_source);

	// The same for attack strings: "Hit = clip, from, until" lines instead of Slot and Clip.
	[[nodiscard]] AnimRulesLoadResult ParseCombos(std::string_view a_text, std::string_view a_source);

	// Best matching rule, or nullptr when vanilla should play.
	[[nodiscard]] const AnimRule* Resolve(const std::vector<AnimRule>& a_rules, const AnimContext& a_ctx) noexcept;
}
