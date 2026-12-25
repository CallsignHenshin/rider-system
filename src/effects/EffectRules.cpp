#include "effects/EffectRules.h"

#include "core/Text.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace rcats::effects
{
	namespace
	{
		using text::EqualsIgnoreCase;
		using text::ParseFloat;
		using text::Trim;

		// What the * in a_pattern stands for in a_text ("" without a *); nothing if they don't match.
		std::optional<std::string_view> Match(std::string_view a_pattern, std::string_view a_text)
		{
			const auto star = a_pattern.find('*');
			if (star == std::string_view::npos) {
				return EqualsIgnoreCase(a_pattern, a_text) ? std::optional{ std::string_view{} } : std::nullopt;
			}
			const auto before = a_pattern.substr(0, star);
			const auto after = a_pattern.substr(star + 1);
			if (a_text.size() < before.size() + after.size() || !EqualsIgnoreCase(a_text.substr(0, before.size()), before) ||
				!EqualsIgnoreCase(a_text.substr(a_text.size() - after.size()), after)) {
				return std::nullopt;
			}
			return a_text.substr(before.size(), a_text.size() - before.size() - after.size());
		}

		// RRGGBB; no #, which starts a comment here.
		std::optional<Color> ParseColor(std::string_view a_text)
		{
			std::uint32_t value = 0;
			const auto* end = a_text.data() + a_text.size();
			const auto [ptr, ec] = std::from_chars(a_text.data(), end, value, 16);
			if (a_text.size() != 6 || ec != std::errc{} || ptr != end) return std::nullopt;
			return Color{ static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value) };
		}

		// "a, b", or "a" for both.
		bool ParsePair(std::string_view a_text, float& a_first, float& a_second)
		{
			std::vector<std::optional<float>> values;
			text::ForEachListItem(a_text, [&](std::string_view a_item) { values.push_back(ParseFloat(a_item)); });
			if (values.empty() || values.size() > 2 || !values.front() || !values.back()) return false;
			a_first = *values.front();
			a_second = *values.back();
			return std::isfinite(a_first) && std::isfinite(a_second);
		}

		// False if the key or its value makes no sense.
		bool SetLook(BodyLook& a_look, std::string_view a_key, std::string_view a_value)
		{
			if (EqualsIgnoreCase(a_key, "Texture")) {
				a_look.texture = std::string(a_value);
				return !a_value.empty();
			}
			if (EqualsIgnoreCase(a_key, "Color") || EqualsIgnoreCase(a_key, "Edge")) {
				const auto color = ParseColor(a_value);
				if (!color) return false;
				if (EqualsIgnoreCase(a_key, "Color")) {
					a_look.color = *color;
				} else {
					a_look.edge = *color;
					a_look.edgeOpacity = 1.0f;
				}
				return true;
			}
			if (EqualsIgnoreCase(a_key, "Scroll")) return ParsePair(a_value, a_look.scrollU, a_look.scrollV);
			if (EqualsIgnoreCase(a_key, "Tile")) return ParsePair(a_value, a_look.tileU, a_look.tileV);
			if (EqualsIgnoreCase(a_key, "Blend")) {
				a_look.glow = EqualsIgnoreCase(a_value, "Glow");
				return a_look.glow || EqualsIgnoreCase(a_value, "Solid");
			}
			const std::pair<std::string_view, float*> numbers[]{ { "Brightness", &a_look.brightness }, { "EdgePower", &a_look.edgePower },
				{ "Opacity", &a_look.opacity }, { "FadeIn", &a_look.fadeIn }, { "Dark", &a_look.dark }, { "Rise", &a_look.rise }, { "FadeOut", &a_look.fadeOut } };
			for (const auto& [name, field] : numbers) {
				if (!EqualsIgnoreCase(a_key, name)) continue;
				const auto number = ParseFloat(a_value);
				if (!number || !std::isfinite(*number) || *number < 0.0f) return false;
				*field = *number;
				return true;
			}
			return false;
		}

		bool SetLight(LightLook& a_light, std::string_view a_key, std::string_view a_value)
		{
			if (EqualsIgnoreCase(a_key, "Color")) {
				const auto color = ParseColor(a_value);
				if (color) a_light.color = *color;
				return color.has_value();
			}
			const std::pair<std::string_view, float*> numbers[]{ { "Radius", &a_light.radius }, { "Brightness", &a_light.brightness },
				{ "FadeIn", &a_light.fadeIn }, { "FadeOut", &a_light.fadeOut } };
			for (const auto& [name, field] : numbers) {
				if (!EqualsIgnoreCase(a_key, name)) continue;
				const auto number = ParseFloat(a_value);
				// Far bigger than any vanilla light would only slow the game down.
				if (!number || !(*number >= 0.0f) || *number > 5000.0f) return false;
				*field = *number;
				return true;
			}
			return false;
		}

		std::string Fill(std::string_view a_text, std::string_view a_value)
		{
			std::string result;
			for (const char c : a_text) {
				if (c == '*') result += a_value;
				else result += c;
			}
			return result;
		}
	}

	std::string_view ToString(ActionKind a_kind) noexcept
	{
		switch (a_kind) {
		case ActionKind::kSound: return "Sound";
		case ActionKind::kMesh: return "Mesh";
		case ActionKind::kArt: return "Art";
		case ActionKind::kShader: return "Shader";
		case ActionKind::kBody: return "Body";
		case ActionKind::kLight: return "Light";
		case ActionKind::kScreen: return "Screen";
		case ActionKind::kShake: return "Shake";
		}
		return "?";
	}

	std::optional<Action> ParseAction(std::string_view a_text)
	{
		std::vector<std::string_view> fields;
		text::ForEachListItem(a_text, [&](std::string_view a_item) { fields.push_back(a_item); });
		if (fields.size() < 2 || fields.size() > 3) return std::nullopt;

		std::optional<Action> action;
		for (const auto kind : { ActionKind::kSound, ActionKind::kMesh, ActionKind::kArt, ActionKind::kShader, ActionKind::kBody, ActionKind::kLight,
				 ActionKind::kScreen, ActionKind::kShake }) {
			if (EqualsIgnoreCase(fields[0], ToString(kind))) action = Action{ .kind = kind };
		}
		if (!action) return std::nullopt;

		switch (action->kind) {
		case ActionKind::kSound:
		case ActionKind::kMesh:
		case ActionKind::kBody:
		case ActionKind::kLight:
			action->file = std::string(fields[1]);
			break;
		case ActionKind::kArt:
		case ActionKind::kShader:
		case ActionKind::kScreen:
			{
				auto form = ParseFormRef(fields[1]);
				if (!form) return std::nullopt;
				action->form = std::move(*form);
				break;
			}
		case ActionKind::kShake:
			{
				const auto strength = ParseFloat(fields[1]);
				if (!strength || !(*strength > 0.0f)) return std::nullopt;
				action->strength = *strength;
				action->seconds = 0.3f;
				break;
			}
		}
		if (fields.size() == 3) {
			// Negative means "forever" to the engine; nothing here should ever get stuck on.
			const auto seconds = ParseFloat(fields[2]);
			if (!seconds || !(*seconds > 0.0f)) return std::nullopt;
			action->seconds = *seconds;
		}
		return action;
	}

	std::optional<std::vector<Action>> Apply(const EffectRule& a_rule, std::string_view a_event, double a_time)
	{
		if (a_time < a_rule.from || a_time >= a_rule.until) return std::nullopt;
		for (const auto& pattern : a_rule.events) {
			const auto value = Match(pattern, a_event);
			if (!value) continue;
			std::vector<Action> actions;
			for (const auto& action : a_rule.actions) {
				if (auto parsed = ParseAction(Fill(action, *value))) actions.push_back(std::move(*parsed));
			}
			return actions;
		}
		return std::nullopt;
	}

	bool AppliesTo(const EffectRule& a_rule, std::string_view a_path)
	{
		const std::string_view clip = a_rule.clip;
		if (clip.empty()) return true;
		if (a_path.size() < clip.size()) return false;
		const auto start = a_path.size() - clip.size();
		// Whole file or folder names only: "Punch.hkx" is not "BigPunch.hkx".
		if (start > 0 && a_path[start - 1] != '\\' && a_path[start - 1] != '/') return false;
		return std::ranges::equal(a_path.substr(start), clip, [](char a, char b) {
			const auto same = [](char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
			return same(a) == same(b);
		});
	}

	std::optional<float> LightLevel(const LightLook& a_look, float a_start, double a_elapsed, double a_seconds) noexcept
	{
		const auto rising = [&](double a_time) {
			if (a_time >= a_look.fadeIn) return a_look.brightness;
			return a_start + (a_look.brightness - a_start) * static_cast<float>(a_time / a_look.fadeIn);
		};
		if (a_elapsed <= a_seconds) return rising(std::max(a_elapsed, 0.0));
		const double after = a_elapsed - a_seconds;
		if (after >= a_look.fadeOut) return std::nullopt;
		return rising(a_seconds) * static_cast<float>(1.0 - after / a_look.fadeOut);
	}

	EffectLoadResult ParseEffectRules(std::string_view a_text)
	{
		EffectLoadResult result;
		bool inSection = false;
		bool inLook = false;
		bool inLight = false;
		text::ForEachLine(a_text, [&](std::size_t a_lineNo, std::string_view a_line) {
			const auto line = Trim(a_line.substr(0, a_line.find_first_of(";#")));
			if (line.empty()) return;
			const auto warn = [&](std::string_view a_what) {
				result.warnings.push_back(std::format("line {}: {} '{}'", a_lineNo, a_what, line));
			};
			if (line.front() == '[') {
				inSection = line.back() == ']' && line.size() > 2;
				if (!inSection) {
					warn("malformed section header");
					return;
				}
				const auto name = Trim(line.substr(1, line.size() - 2));
				inLook = name.size() > 5 && EqualsIgnoreCase(name.substr(0, 5), "Body ");
				inLight = name.size() > 6 && EqualsIgnoreCase(name.substr(0, 6), "Light ");
				if (inLook) result.looks.push_back({ .name = std::string(Trim(name.substr(5))) });
				else if (inLight) result.lights.push_back({ .name = std::string(Trim(name.substr(6))) });
				else result.rules.push_back({ .name = std::string(name) });
				return;
			}
			const auto eq = line.find('=');
			if (eq == std::string_view::npos || !inSection) {
				warn(inSection ? "expected key=value, got" : "setting outside a section");
				return;
			}
			const auto key = Trim(line.substr(0, eq));
			const auto value = Trim(line.substr(eq + 1));
			if (inLook) {
				if (!SetLook(result.looks.back(), key, value)) warn("unknown body setting or bad value");
				return;
			}
			if (inLight) {
				if (!SetLight(result.lights.back(), key, value)) warn("unknown light setting or bad value");
				return;
			}
			auto& rule = result.rules.back();
			if (EqualsIgnoreCase(key, "Event")) {
				if (value.empty() || value.find('*') != value.rfind('*')) warn("expected a marker name with at most one *, got");
				else rule.events.emplace_back(value);
			} else if (EqualsIgnoreCase(key, "Do")) {
				// "1" can stand in for a name and for a number.
				if (ParseAction(Fill(value, "1"))) rule.actions.emplace_back(value);
				else warn("can't read action");
			} else if (EqualsIgnoreCase(key, "Clip")) {
				rule.clip = std::string(value);
			} else if (EqualsIgnoreCase(key, "At")) {
				text::ForEachListItem(value, [&](std::string_view a_item) {
					if (const auto at = ParseFloat(a_item); at && *at >= 0.0f) rule.at.push_back(*at);
					else warn("can't read seconds");
				});
			} else if (EqualsIgnoreCase(key, "Again")) {
				if (const auto again = ParseFloat(value); again && *again >= 0.0f) rule.again = *again;
				else warn("can't read seconds");
			} else if (EqualsIgnoreCase(key, "From") || EqualsIgnoreCase(key, "Until")) {
				const auto time = ParseFloat(value);
				if (!time || !(*time >= 0.0f)) warn("can't read seconds");
				else (EqualsIgnoreCase(key, "From") ? rule.from : rule.until) = *time;
			} else {
				warn("unknown setting");
			}
		});
		std::erase_if(result.rules, [&](const EffectRule& a_rule) {
			if (!a_rule.at.empty() && a_rule.clip.empty()) {
				result.warnings.push_back(std::format("[{}] has At but no Clip to count from; skipped", a_rule.name));
				return true;
			}
			const bool empty = (a_rule.events.empty() && a_rule.at.empty()) || a_rule.actions.empty();
			if (empty) result.warnings.push_back(std::format("[{}] needs a Do line and an Event or At; skipped", a_rule.name));
			if (empty) return true;
			const bool never = a_rule.from >= a_rule.until;
			if (never) result.warnings.push_back(std::format("[{}] can never run: From is not before Until; skipped", a_rule.name));
			return never;
		});
		for (const auto& rule : result.rules) {
			for (const auto& text : rule.actions) {
				const auto action = ParseAction(text);
				if (!action || action->file.contains('*')) continue;
				const auto named = [&](const auto& a_look) { return EqualsIgnoreCase(a_look.name, action->file); };
				const bool missing = (action->kind == ActionKind::kBody && !std::ranges::any_of(result.looks, named)) ||
				                     (action->kind == ActionKind::kLight && !std::ranges::any_of(result.lights, named));
				if (missing) result.warnings.push_back(std::format("[{}] uses {} '{}', but there is no [{} {}]", rule.name, ToString(action->kind), action->file, ToString(action->kind), action->file));
			}
		}
		return result;
	}
}
