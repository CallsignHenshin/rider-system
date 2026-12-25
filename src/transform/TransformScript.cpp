#include "transform/TransformScript.h"

#include "core/Text.h"

#include <algorithm>
#include <format>

namespace rcats::transform
{
	namespace
	{
		using text::EqualsIgnoreCase;
		using text::ParseFloat;
		using text::Trim;

		std::string_view NextField(std::string_view& a_rest)
		{
			const auto comma = a_rest.find(',');
			const auto field = Trim(a_rest.substr(0, comma));
			a_rest = comma == std::string_view::npos ? std::string_view{} : a_rest.substr(comma + 1);
			return field;
		}

		std::optional<StepKind> ParseKind(std::string_view a_text) noexcept
		{
			for (const auto kind : { StepKind::kSound, StepKind::kShader, StepKind::kArt, StepKind::kScreen, StepKind::kSuitOn, StepKind::kSuitOff }) {
				if (EqualsIgnoreCase(a_text, ToString(kind))) return kind;
			}
			return std::nullopt;
		}

		// "time, kind[, file or form[, seconds]]"
		std::optional<Step> ParseStep(std::string_view a_text)
		{
			Step step;
			const auto time = ParseFloat(NextField(a_text));
			const auto kind = ParseKind(NextField(a_text));
			if (!time || *time < 0.0f || !kind) return std::nullopt;
			step.time = *time;
			step.kind = *kind;
			if (step.kind == StepKind::kSuitOn || step.kind == StepKind::kSuitOff) return step;

			const auto target = NextField(a_text);
			if (step.kind == StepKind::kSound) {
				if (target.empty()) return std::nullopt;
				step.file = std::string(target);
				return step;
			}
			auto form = ParseFormRef(target);
			if (!form) return std::nullopt;
			step.form = std::move(*form);
			if (const auto seconds = NextField(a_text); !seconds.empty()) {
				const auto value = ParseFloat(seconds);
				// Negative means "forever" to the engine; a test effect should never get stuck on.
				if (!value || *value <= 0.0f) return std::nullopt;
				step.seconds = *value;
			}
			return step;
		}
	}

	std::string_view ToString(StepKind a_kind) noexcept
	{
		switch (a_kind) {
		case StepKind::kSound: return "Sound";
		case StepKind::kShader: return "Shader";
		case StepKind::kArt: return "Art";
		case StepKind::kScreen: return "Screen";
		case StepKind::kSuitOn: return "SuitOn";
		case StepKind::kSuitOff: return "SuitOff";
		}
		return "?";
	}

	TransformLoadResult ParseTransformSetup(std::string_view a_text)
	{
		TransformLoadResult result;
		std::string section;
		text::ForEachLine(a_text, [&](std::size_t a_lineNo, std::string_view a_line) {
			const auto line = Trim(a_line.substr(0, a_line.find_first_of(";#")));
			if (line.empty()) return;
			const auto warn = [&](std::string_view a_what) {
				result.warnings.push_back(std::format("line {}: {} '{}'", a_lineNo, a_what, line));
			};
			if (line.front() == '[') {
				section = line.back() == ']' ? std::string(Trim(line.substr(1, line.size() - 2))) : std::string{};
				if (section.empty()) warn("malformed section header");
				return;
			}
			const auto eq = line.find('=');
			if (eq == std::string_view::npos) {
				warn("expected key=value, got");
				return;
			}
			const auto key = Trim(line.substr(0, eq));
			const auto value = Trim(line.substr(eq + 1));

			auto& setup = result.setup;
			if (EqualsIgnoreCase(section, "Items")) {
				auto* target = EqualsIgnoreCase(key, "Belt") ? &setup.belt :
				               EqualsIgnoreCase(key, "BeltOverSuit") ? &setup.beltOverSuit :
				               EqualsIgnoreCase(key, "Suit") ? &setup.suit : nullptr;
				if (!target) {
					warn("unknown setting");
				} else if (!value.empty() && !(*target = ParseFormRef(value))) {
					warn("expected Plugin.esp:0xID, got");
				}
				return;
			}
			if (EqualsIgnoreCase(section, "Buff")) {
				if (EqualsIgnoreCase(key, "CarryAnything")) {
					if (const auto on = text::ParseBool(value)) setup.buff.carryAnything = *on;
					else warn("expected 1 or 0, got");
					return;
				}
				struct Field { std::string_view name; float* value; float min; float max; };
				for (const auto& field : { Field{ "Attack", &setup.buff.attack, 0.1f, 100.0f }, Field{ "Health", &setup.buff.health, 0.1f, 100.0f },
						 Field{ "Stamina", &setup.buff.stamina, 0.1f, 100.0f }, Field{ "Toughness", &setup.buff.toughness, 0.0f, 10000.0f },
						 Field{ "Resistances", &setup.buff.resistances, 0.0f, 10000.0f } }) {
					if (!EqualsIgnoreCase(key, field.name)) continue;
					if (const auto number = ParseFloat(value); number && *number >= field.min && *number <= field.max) *field.value = *number;
					else warn(std::format("expected {} to {}, got", field.min, field.max));
					return;
				}
				warn("unknown setting");
				return;
			}
			auto* sequence = EqualsIgnoreCase(section, "Henshin") ? &setup.henshin :
			                 EqualsIgnoreCase(section, "HenshinFull") ? &setup.henshinFull :
			                 EqualsIgnoreCase(section, "Revert") ? &setup.revert : nullptr;
			if (sequence && EqualsIgnoreCase(key, "Clip")) {
				sequence->clip = std::string(value);
			} else if (sequence && EqualsIgnoreCase(key, "CameraPath")) {
				sequence->cameraPath = std::string(value);
			} else if (sequence && EqualsIgnoreCase(key, "Length")) {
				if (const auto length = ParseFloat(value); length && *length > 0.0f && *length < 600.0f) sequence->length = *length;
				else warn("can't read length");
			} else if (sequence && EqualsIgnoreCase(key, "Step")) {
				if (auto step = ParseStep(value)) sequence->steps.push_back(std::move(*step));
				else warn("can't read step");
			} else if (sequence && EqualsIgnoreCase(key, "Camera")) {
				if (const auto shot = ParseCameraKey(value)) sequence->camera.push_back(*shot);
				else warn("can't read camera shot");
			} else {
				warn("unknown setting");
			}
		});

		const auto finish = [&](Sequence& a_sequence, StepKind a_needed, std::string_view a_name) {
			std::ranges::stable_sort(a_sequence.steps, {}, &Step::time);
			std::ranges::stable_sort(a_sequence.camera, {}, &CameraKey::time);
			// Without it the button would play the show and change nothing.
			if (result.setup.Usable() && std::ranges::find(a_sequence.steps, a_needed, &Step::kind) == a_sequence.steps.end()) {
				a_sequence.steps.push_back({ a_sequence.steps.empty() ? 0.0 : a_sequence.steps.back().time, a_needed });
				result.warnings.push_back(std::format("[{}] has no {} step; added one at the end", a_name, ToString(a_needed)));
			}
		};
		finish(result.setup.henshin, StepKind::kSuitOn, "Henshin");
		if (!result.setup.henshinFull.Empty()) finish(result.setup.henshinFull, StepKind::kSuitOn, "HenshinFull");
		finish(result.setup.revert, StepKind::kSuitOff, "Revert");
		return result;
	}

	double Sequence::Duration() const noexcept
	{
		return std::max({ length, steps.empty() ? 0.0 : steps.back().time, camera.empty() ? 0.0 : camera.back().time });
	}

	const Sequence& TransformSetup::Pick(bool a_suitWorn, bool a_enemiesNear) const noexcept
	{
		if (a_suitWorn) return revert;
		return a_enemiesNear || henshinFull.Empty() ? henshin : henshinFull;
	}

	void Sequencer::Start(Sequence a_sequence)
	{
		_sequence = std::move(a_sequence);
		_next = 0;
		_elapsed = 0.0;
	}

	void Sequencer::Cancel() noexcept
	{
		_next = _sequence.steps.size();
	}

	void Sequencer::Advance(double a_seconds, const std::function<void(const Step&)>& a_run)
	{
		if (!Active()) return;
		_elapsed += a_seconds;
		while (Active() && _sequence.steps[_next].time <= _elapsed) {
			a_run(_sequence.steps[_next++]);
		}
	}

	ChordGate::Verdict ChordGate::OnSample(const Sample& a_sample, const std::function<bool()>& a_claim)
	{
		const bool wasDown = _last && _last->down;
		const bool repeat = _last == a_sample;
		_last = a_sample;
		if (!repeat && !wasDown) {
			_ours = a_sample.down && a_claim();
			return _ours ? Verdict::kTrigger : Verdict::kPass;
		}
		return _ours ? Verdict::kSwallow : Verdict::kPass;
	}
}
