#include "anim/AnimRules.h"

#include "core/Text.h"

#include <algorithm>
#include <array>
#include <format>

namespace rcats::anim
{
	namespace
	{
		using text::EqualsIgnoreCase;

		constexpr std::array<std::string_view, static_cast<std::size_t>(Slot::kCount)> kSlotNames{
			"Idle", "LightAttack", "PowerAttack", "Block"
		};
		constexpr std::array<std::string_view, static_cast<std::size_t>(WeaponClass::kCount)> kWeaponNames{
			"Unknown", "Unarmed", "OneHandMelee", "TwoHandMelee", "Ranged"
		};
		constexpr std::array<std::pair<std::string_view, State>, 4> kStateNames{ {
			{ "Sneaking", State::kSneaking },
			{ "Sprinting", State::kSprinting },
			{ "InAir", State::kInAir },
			{ "Blocking", State::kBlocking },
		} };

		template <class E, std::size_t N>
		std::optional<E> ParseNamed(const std::array<std::string_view, N>& a_names, std::string_view a_text) noexcept
		{
			for (std::size_t i = 0; i < N; ++i) {
				if (EqualsIgnoreCase(a_names[i], a_text)) {
					return static_cast<E>(i);
				}
			}
			return std::nullopt;
		}

		template <class T>
		bool AnyOrContains(const std::vector<T>& a_list, const T& a_value) noexcept
		{
			return a_list.empty() || std::ranges::find(a_list, a_value) != a_list.end();
		}

		bool AnyOrContainsTag(const std::vector<std::string>& a_list, std::string_view a_value) noexcept
		{
			return a_list.empty() || std::ranges::any_of(a_list, [&](const std::string& a_tag) {
				return EqualsIgnoreCase(a_tag, a_value);
			});
		}

		class Parser
		{
		public:
			Parser(AnimRulesLoadResult& a_result, std::string_view a_source, bool a_combos = false) :
				_result(a_result),
				_source(a_source),
				_combos(a_combos)
			{}

			void Line(std::size_t a_lineNo, std::string_view a_line)
			{
				_lineNo = a_lineNo;
				const auto comment = a_line.find_first_of(";#");
				const auto line = text::Trim(a_line.substr(0, comment));
				if (line.empty()) {
					return;
				}
				if (line.front() == '[') {
					Finish();
					if (line.back() != ']' || line.size() < 3) {
						Warn(std::format("malformed rule header '{}'", line));
						_skipping = true;
						return;
					}
					_current = AnimRule{};
					_current->name = std::string(text::Trim(line.substr(1, line.size() - 2)));
					_current->source = std::string(_source);
					if (_combos) _current->slot = Slot::kLightAttack;
					_hasSlot = false;
					_hasSuit = false;
					_skipping = false;
					return;
				}
				if (_skipping) {
					return;
				}
				if (!_current) {
					Warn(std::format("'{}' is outside any [rule] section", line));
					return;
				}
				const auto eq = line.find('=');
				if (eq == std::string_view::npos) {
					Warn(std::format("expected key=value, got '{}'", line));
					return;
				}
				Value(text::Trim(line.substr(0, eq)), text::Trim(line.substr(eq + 1)));
			}

			void Finish()
			{
				if (!_current) {
					return;
				}
				auto rule = std::move(*_current);
				_current.reset();
				if (_bad) {
					_bad = false;
					Warn(std::format("rule [{}] skipped because of the errors above", rule.name));
					return;
				}
				if (_combos ? rule.hits.empty() : rule.clip.empty()) {
					Warn(std::format("rule [{}] has no {}, skipped", rule.name, _combos ? "Hit" : "Clip"));
					return;
				}
				if (!_combos && !_hasSlot) {
					Warn(std::format("rule [{}] has no Slot, skipped", rule.name));
					return;
				}
				if (!_hasSuit && rule.slot == Slot::kIdle) rule.suit = Suit::kAny;
				if (rule.requiredStates & rule.forbiddenStates) {
					Warn(std::format("rule [{}] both requires and forbids the same state, so it can never match", rule.name));
				}
				if (rule.enabled) {
					_result.rules.push_back(std::move(rule));
				}
			}

		private:
			void Warn(std::string a_message)
			{
				_result.warnings.push_back(std::format("{} line {}: {}", _source, _lineNo, a_message));
			}

			void BadValue(std::string_view a_key, std::string_view a_value)
			{
				Warn(std::format("[{}] {}: invalid value '{}'", _current->name, a_key, a_value));
				_bad = true;
			}

			static bool IsAny(std::string_view a_value) { return EqualsIgnoreCase(a_value, "Any") || a_value.empty(); }

			template <class E, class ParseFn>
			void ParseList(std::string_view a_key, std::string_view a_value, std::vector<E>& a_out, ParseFn a_parse)
			{
				a_out.clear();
				if (IsAny(a_value)) {
					return;
				}
				text::ForEachListItem(a_value, [&](std::string_view a_item) {
					if (const auto parsed = a_parse(a_item)) a_out.push_back(*parsed);
					else BadValue(a_key, a_item);
				});
			}

			void ParseTags(std::string_view a_value, std::vector<std::string>& a_out)
			{
				a_out.clear();
				if (IsAny(a_value)) {
					return;
				}
				text::ForEachListItem(a_value, [&](std::string_view a_item) {
					// "None" is how a rule asks for "no stance/form tag set".
					a_out.emplace_back(EqualsIgnoreCase(a_item, "None") ? std::string_view{} : a_item);
				});
			}

			// "clip, from, until"
			void ParseHit(std::string_view a_key, std::string_view a_value)
			{
				std::vector<std::string_view> fields;
				text::ForEachListItem(a_value, [&](std::string_view a_item) { fields.push_back(a_item); });
				const auto from = fields.size() == 3 ? text::ParseFloat(fields[1]) : std::nullopt;
				const auto until = fields.size() == 3 ? text::ParseFloat(fields[2]) : std::nullopt;
				if (!from || !until || !(*from >= 0.0f) || !(*until > *from)) {
					BadValue(a_key, a_value);
					return;
				}
				ComboHit hit{ std::string(fields[0]), *from, *until };
				std::ranges::replace(hit.clip, '/', '\\');
				_current->hits.push_back(std::move(hit));
			}

			void Value(std::string_view a_key, std::string_view a_value)
			{
				auto& rule = *_current;
				if (_combos && EqualsIgnoreCase(a_key, "Hit")) {
					ParseHit(a_key, a_value);
				} else if (_combos && (EqualsIgnoreCase(a_key, "Slot") || EqualsIgnoreCase(a_key, "Clip"))) {
					Warn(std::format("[{}] {} has no use in a string; it needs Hit lines", rule.name, a_key));
				} else if (EqualsIgnoreCase(a_key, "Slot")) {
					if (const auto slot = ParseSlot(a_value)) {
						rule.slot = *slot;
						_hasSlot = true;
					} else {
						BadValue(a_key, a_value);
					}
				} else if (EqualsIgnoreCase(a_key, "Direction")) {
					ParseList(a_key, a_value, rule.directions, ParseDirection);
				} else if (EqualsIgnoreCase(a_key, "Weapon")) {
					ParseList(a_key, a_value, rule.weapons, ParseWeaponClass);
				} else if (EqualsIgnoreCase(a_key, "Stance")) {
					ParseTags(a_value, rule.stances);
				} else if (EqualsIgnoreCase(a_key, "Form")) {
					ParseTags(a_value, rule.forms);
				} else if (EqualsIgnoreCase(a_key, "Suit")) {
					_hasSuit = true;
					if (IsAny(a_value)) rule.suit = Suit::kAny;
					else if (EqualsIgnoreCase(a_value, "On")) rule.suit = Suit::kOn;
					else if (EqualsIgnoreCase(a_value, "Off")) rule.suit = Suit::kOff;
					else BadValue(a_key, a_value);
				} else if (EqualsIgnoreCase(a_key, "State")) {
					rule.requiredStates = 0;
					rule.forbiddenStates = 0;
					if (IsAny(a_value)) {
						return;
					}
					text::ForEachListItem(a_value, [&](std::string_view a_item) {
						const bool negate = a_item.front() == '!';
						const auto state = ParseState(negate ? text::Trim(a_item.substr(1)) : a_item);
						if (!state) {
							BadValue(a_key, a_item);
							return;
						}
						(negate ? rule.forbiddenStates : rule.requiredStates) |= Bit(*state);
					});
				} else if (EqualsIgnoreCase(a_key, "Priority")) {
					if (const auto value = text::ParseInt(a_value)) rule.priority = *value;
					else BadValue(a_key, a_value);
				} else if (EqualsIgnoreCase(a_key, "Clip")) {
					rule.clip = std::string(a_value);
					std::ranges::replace(rule.clip, '/', '\\');
				} else if (EqualsIgnoreCase(a_key, "Enabled")) {
					if (const auto on = text::ParseBool(a_value)) rule.enabled = *on;
					else BadValue(a_key, a_value);
				} else {
					Warn(std::format("[{}] unknown setting '{}'", rule.name, a_key));
				}
			}

			AnimRulesLoadResult& _result;
			std::string_view _source;
			std::optional<AnimRule> _current;
			std::size_t _lineNo{ 0 };
			bool _combos;  // reading attack strings
			bool _hasSlot{ false };
			bool _hasSuit{ false };
			bool _bad{ false };
			bool _skipping{ false };
		};
	}

	std::string_view ToString(Slot a_slot) noexcept
	{
		const auto i = static_cast<std::size_t>(a_slot);
		return i < kSlotNames.size() ? kSlotNames[i] : "?";
	}

	std::string_view ToString(WeaponClass a_weapon) noexcept
	{
		const auto i = static_cast<std::size_t>(a_weapon);
		return i < kWeaponNames.size() ? kWeaponNames[i] : "?";
	}

	std::optional<Slot> ParseSlot(std::string_view a_text) noexcept
	{
		return ParseNamed<Slot>(kSlotNames, a_text);
	}

	std::optional<WeaponClass> ParseWeaponClass(std::string_view a_text) noexcept
	{
		// "Unknown" isn't something a rule should ask for; it's what "Any" is for.
		const auto weapon = ParseNamed<WeaponClass>(kWeaponNames, a_text);
		return weapon == WeaponClass::kUnknown ? std::nullopt : weapon;
	}

	std::optional<Direction> ParseDirection(std::string_view a_text) noexcept
	{
		for (auto dir : { Direction::kNeutral, Direction::kForward, Direction::kBack, Direction::kLeft, Direction::kRight }) {
			if (EqualsIgnoreCase(input::ToString(dir), a_text)) {
				return dir;
			}
		}
		return std::nullopt;
	}

	std::optional<State> ParseState(std::string_view a_text) noexcept
	{
		for (const auto& [name, state] : kStateNames) {
			if (EqualsIgnoreCase(name, a_text)) {
				return state;
			}
		}
		return std::nullopt;
	}

	bool AnimRule::Matches(const AnimContext& a_ctx) const noexcept
	{
		return slot == a_ctx.slot &&
		       (suit == Suit::kAny || (suit == Suit::kOn) == a_ctx.suited) &&
		       AnyOrContains(directions, a_ctx.direction) &&
		       AnyOrContains(weapons, a_ctx.weapon) &&
		       AnyOrContainsTag(stances, a_ctx.stance) &&
		       AnyOrContainsTag(forms, a_ctx.form) &&
		       (a_ctx.states & requiredStates) == requiredStates &&
		       (a_ctx.states & forbiddenStates) == 0;
	}

	AnimRulesLoadResult ParseAnimRules(std::string_view a_text, std::string_view a_source)
	{
		AnimRulesLoadResult result;
		Parser parser(result, a_source);
		text::ForEachLine(a_text, [&](std::size_t a_lineNo, std::string_view a_line) { parser.Line(a_lineNo, a_line); });
		parser.Finish();
		return result;
	}

	AnimRulesLoadResult ParseCombos(std::string_view a_text, std::string_view a_source)
	{
		AnimRulesLoadResult result;
		Parser parser(result, a_source, true);
		text::ForEachLine(a_text, [&](std::size_t a_lineNo, std::string_view a_line) { parser.Line(a_lineNo, a_line); });
		parser.Finish();
		return result;
	}

	const AnimRule* Resolve(const std::vector<AnimRule>& a_rules, const AnimContext& a_ctx) noexcept
	{
		const AnimRule* best = nullptr;
		for (const auto& rule : a_rules) {
			// Strictly greater: on a tie the earlier rule keeps the win.
			if (rule.Matches(a_ctx) && (!best || rule.priority > best->priority)) {
				best = &rule;
			}
		}
		return best;
	}
}
