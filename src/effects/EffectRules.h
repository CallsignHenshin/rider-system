#pragma once

#include "core/FormRef.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What a clip's markers do, from R-CATS_Effects.ini.
namespace rcats::effects
{
	enum class ActionKind : std::uint8_t
	{
		kSound,   // a sound file under Data
		kMesh,    // a mesh attached to the player
		kArt,     // ARTO attached to the player
		kShader,  // EFSH on the player's body
		kBody,    // one of the file's own [Body name] looks, on the player's body
		kScreen,  // IMAD on the screen
		kShake    // camera shake
	};
	[[nodiscard]] std::string_view ToString(ActionKind a_kind) noexcept;

	struct Action
	{
		ActionKind kind{ ActionKind::kSound };
		std::string file;         // kSound, kMesh; kBody: the look's name
		FormRef form;             // kArt, kShader, kScreen
		float seconds{ 1.0f };    // how long it lasts
		float strength{ 0.0f };   // kShake
	};
	// "Sound, file" / "Mesh, file, seconds" / "Art|Shader, form[, seconds]" / "Body, look[, seconds]" /
	// "Screen, form" / "Shake, strength[, seconds]"
	[[nodiscard]] std::optional<Action> ParseAction(std::string_view a_text);

	struct EffectRule
	{
		std::string name;
		std::vector<std::string> events;   // marker names; one * in a name stands for any text
		std::vector<double> at;            // or fixed times into the clip; needs clip
		std::string clip;                  // only this clip: its path or the end of it; empty = any
		std::vector<std::string> actions;  // as text: a * in them becomes what the event's * was
		double again{ 0.0 };               // seconds during which repeats of it are skipped
		double from{ 0.0 };                // only markers this far into their clip, in seconds...
		double until{ std::numeric_limits<double>::infinity() };  // ...and before this
	};

	// The actions of a_rule for a marker a_time seconds into its clip; nothing if it isn't one of the rule's.
	[[nodiscard]] std::optional<std::vector<Action>> Apply(const EffectRule& a_rule, std::string_view a_event, double a_time = 0.0);

	// Does this rule apply to the clip at a_path (under Data\Meshes)?
	[[nodiscard]] bool AppliesTo(const EffectRule& a_rule, std::string_view a_path);

	struct Color
	{
		std::uint8_t r{ 0 };
		std::uint8_t g{ 0 };
		std::uint8_t b{ 0 };
	};

	// [Body name]: how to cover the player's body. Turned into an effect shader record when used, so
	// it needs no plugin. The body shows one at a time; a new one replaces the last.
	struct BodyLook
	{
		std::string name;
		std::string texture{ "R-CATS\\BodyFlow.dds" };  // under Data\Textures; its bright parts take the color
		Color color{ 255, 255, 255 };
		float brightness{ 1.0f };   // above 1 glows
		Color edge;                 // the outline, where the body turns away from the camera
		float edgeOpacity{ 0.0f };  // 1 once Edge is set
		float edgePower{ 3.0f };    // higher = thinner
		float scrollU{ 0.0f };      // texture widths / heights a second
		float scrollV{ 0.0f };
		float tileU{ 1.0f };        // repeats across the body
		float tileV{ 1.0f };
		float opacity{ 1.0f };
		float fadeIn{ 0.0f };       // seconds until it covers the body
		float rise{ 0.0f };         // seconds until the color is at full brightness; black before
		float fadeOut{ 0.5f };      // seconds, after the action's own
		bool glow{ false };         // add light instead of covering: black parts show the body
	};

	struct EffectLoadResult
	{
		std::vector<BodyLook> looks;
		std::vector<EffectRule> rules;
		std::vector<std::string> warnings;
	};
	[[nodiscard]] EffectLoadResult ParseEffectRules(std::string_view a_text);
}
