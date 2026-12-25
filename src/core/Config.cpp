#include "core/Config.h"

#include "core/Keys.h"
#include "core/Text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <fstream>
#include <sstream>

namespace rcats
{
	namespace
	{
		using text::EqualsIgnoreCase;
		using text::ParseBool;
		using text::ParseFloat;
		using text::Trim;

		constexpr std::array<std::string_view, kLayerCount> kLayerNames{
			"Input", "AnimReplacer", "Combo", "HitDetect", "Impact",
			"Movement", "Parkour", "Skills", "Transform", "Effects"
		};

		std::optional<KeyList> ParseKeyList(std::string_view a_text)
		{
			KeyList keys;
			if (EqualsIgnoreCase(a_text, "none") || a_text.empty()) {
				return keys;
			}
			while (!a_text.empty()) {
				const auto comma = a_text.find(',');
				const auto item = Trim(a_text.substr(0, comma));
				const auto code = keys::Parse(item);
				if (!code) {
					return std::nullopt;
				}
				keys.push_back(*code);
				a_text = comma == std::string_view::npos ? std::string_view{} : a_text.substr(comma + 1);
			}
			return keys;
		}

		class Parser
		{
		public:
			explicit Parser(ConfigLoadResult& a_result) :
				_result(a_result)
			{}

			void Line(std::size_t a_lineNo, std::string_view a_line)
			{
				_lineNo = a_lineNo;

				// ';' and '#' start a comment anywhere on the line.
				const auto comment = a_line.find_first_of(";#");
				auto line = Trim(a_line.substr(0, comment));
				if (line.empty()) {
					return;
				}

				if (line.front() == '[') {
					if (line.back() != ']') {
						Warn(std::format("malformed section header '{}'", line));
						return;
					}
					_section = std::string(Trim(line.substr(1, line.size() - 2)));
					return;
				}

				const auto eq = line.find('=');
				if (eq == std::string_view::npos) {
					Warn(std::format("expected key=value, got '{}'", line));
					return;
				}
				Value(Trim(line.substr(0, eq)), Trim(line.substr(eq + 1)));
			}

		private:
			void Warn(std::string a_message)
			{
				_result.warnings.push_back(std::format("line {}: {}", _lineNo, a_message));
			}

			void BadValue(std::string_view a_key, std::string_view a_value)
			{
				Warn(std::format("[{}] {}: invalid value '{}', keeping default", _section, a_key, a_value));
			}

			void Value(std::string_view a_key, std::string_view a_value)
			{
				auto& cfg = _result.config;

				if (EqualsIgnoreCase(_section, "General")) {
					if (EqualsIgnoreCase(a_key, "LogLevel")) {
						if (const auto level = log::ParseLevel(a_value)) cfg.logLevel = *level;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "CrashTrace")) {
						if (const auto on = ParseBool(a_value)) cfg.crashTrace = *on;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "MainThread")) {
						if (const auto on = ParseBool(a_value)) cfg.mainThread = *on;
						else BadValue(a_key, a_value);
						return;
					}
				} else if (EqualsIgnoreCase(_section, "Layers")) {
					if (const auto id = ParseLayerId(a_key)) {
						if (const auto on = ParseBool(a_value)) cfg.layers[static_cast<std::size_t>(*id)] = *on;
						else BadValue(a_key, a_value);
						return;
					}
				} else if (EqualsIgnoreCase(_section, "AnimReplacer")) {
					if (EqualsIgnoreCase(a_key, "Backend")) {
						if (EqualsIgnoreCase(a_value, "log")) cfg.anim.backend = AnimBackendKind::kLog;
						else if (EqualsIgnoreCase(a_value, "idle")) cfg.anim.backend = AnimBackendKind::kDynamicIdle;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "IdleTemplate")) {
						cfg.anim.idleTemplate = std::string(a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "HoldBackVanillaAttack")) {
						if (const auto on = ParseBool(a_value)) cfg.anim.holdBackVanilla = *on;
						else BadValue(a_key, a_value);
						return;
					}
				} else if (EqualsIgnoreCase(_section, "Transform")) {
					if (EqualsIgnoreCase(a_key, "Invulnerable")) {
						if (const auto on = ParseBool(a_value)) cfg.transformInvulnerable = *on;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "Buff")) {
						if (const auto on = ParseBool(a_value)) cfg.transformBuff = *on;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "Camera")) {
						if (const auto on = ParseBool(a_value)) cfg.transformCamera = *on;
						else BadValue(a_key, a_value);
						return;
					}
				} else if (EqualsIgnoreCase(_section, "Effects")) {
					if (EqualsIgnoreCase(a_key, "CameraShake")) {
						if (const auto on = ParseBool(a_value)) cfg.effectsShake = *on;
						else BadValue(a_key, a_value);
						return;
					}
					if (EqualsIgnoreCase(a_key, "Lights")) {
						if (const auto on = ParseBool(a_value)) cfg.effectsLight = *on;
						else BadValue(a_key, a_value);
						return;
					}
				} else if (EqualsIgnoreCase(_section, "Input")) {
					auto& in = cfg.input;
					const std::array<std::pair<std::string_view, KeyList*>, 8> bindings{ {
						{ "Forward", &in.forward }, { "Back", &in.back },
						{ "Left", &in.left }, { "Right", &in.right },
						{ "Attack", &in.attack }, { "PowerAttack", &in.powerAttack },
						{ "Block", &in.block }, { "Transform", &in.transform },
					} };
					for (const auto& [name, list] : bindings) {
						if (EqualsIgnoreCase(a_key, name)) {
							if (auto keys = ParseKeyList(a_value)) *list = std::move(*keys);
							else BadValue(a_key, a_value);
							return;
						}
					}

					const std::array<std::pair<std::string_view, float*>, 5> numbers{ {
						{ "PowerAttackHoldMs", &in.powerAttackHoldMs },
						{ "ChordWindowMs", &in.chordWindowMs },
						{ "BufferWindowMs", &in.bufferWindowMs },
						{ "StickDeadzone", &in.stickDeadzone },
						{ "TriggerThreshold", &in.triggerThreshold },
					} };
					const std::array<std::pair<std::string_view, bool*>, 4> flags{ {
						{ "LogRawInput", &in.logRawInput },
						{ "HookPlayerControls", &in.hookPlayerControls },
						{ "HoldForPowerAttack", &in.holdToPower },
						{ "HookPowerAttackButton", &in.hookPowerButton },
					} };
					for (const auto& [name, field] : flags) {
						if (EqualsIgnoreCase(a_key, name)) {
							if (const auto on = ParseBool(a_value)) *field = *on;
							else BadValue(a_key, a_value);
							return;
						}
					}

					for (const auto& [name, field] : numbers) {
						if (EqualsIgnoreCase(a_key, name)) {
							const auto value = ParseFloat(a_value);
							if (value && *value >= 0.0f) *field = *value;
							else BadValue(a_key, a_value);
							return;
						}
					}
				}

				Warn(std::format("unknown setting [{}] {}", _section, a_key));
			}

			ConfigLoadResult& _result;
			std::string _section;
			std::size_t _lineNo{ 0 };
		};
	}

	std::string_view ToString(LayerId a_id) noexcept
	{
		const auto index = static_cast<std::size_t>(a_id);
		return index < kLayerCount ? kLayerNames[index] : "?";
	}

	std::optional<LayerId> ParseLayerId(std::string_view a_text) noexcept
	{
		for (std::size_t i = 0; i < kLayerCount; ++i) {
			if (EqualsIgnoreCase(kLayerNames[i], a_text)) {
				return static_cast<LayerId>(i);
			}
		}
		return std::nullopt;
	}

	ConfigLoadResult ParseConfig(std::string_view a_text)
	{
		ConfigLoadResult result;
		result.fileFound = true;
		Parser parser(result);

		text::ForEachLine(a_text, [&](std::size_t a_lineNo, std::string_view a_line) { parser.Line(a_lineNo, a_line); });
		return result;
	}

	ConfigLoadResult LoadConfig(const std::filesystem::path& a_path)
	{
		std::ifstream file(a_path, std::ios::binary);
		if (!file) {
			ConfigLoadResult result;
			result.warnings.push_back(std::format("{} not found, using defaults", a_path.string()));
			return result;
		}
		std::stringstream buffer;
		buffer << file.rdbuf();
		return ParseConfig(buffer.str());
	}
}
