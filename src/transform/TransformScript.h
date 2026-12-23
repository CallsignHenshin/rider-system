#pragma once

#include "transform/CameraScript.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Transform prototype, engine-free part: what a transformation does and when. The full layer
// (movesets, powerup modes) comes in phase 9.
namespace rcats::transform
{
	// A form as "Plugin.esp:0x800": the ID without its load order part.
	struct FormRef
	{
		std::string plugin;
		std::uint32_t id{ 0 };
	};
	[[nodiscard]] std::optional<FormRef> ParseFormRef(std::string_view a_text);

	enum class StepKind : std::uint8_t
	{
		kSound,    // a sound file under Data
		kShader,   // EFSH on the player's body
		kArt,      // ARTO attached to the player
		kScreen,   // IMAD on the screen
		kSuitOn,
		kSuitOff
	};
	[[nodiscard]] std::string_view ToString(StepKind a_kind) noexcept;

	struct Step
	{
		double time{ 0.0 };  // seconds after the start
		StepKind kind{ StepKind::kSound };
		std::string file;     // kSound
		FormRef form;         // kShader, kArt, kScreen
		float seconds{ 1.0f };  // kShader, kArt: how long it stays
	};

	struct Sequence
	{
		std::string clip;         // .hkx under Data\Meshes; empty = no animation
		std::vector<Step> steps;  // sorted by time
		std::vector<CameraKey> camera;  // sorted by time; empty = the game's own camera
		std::string cameraPath;         // recorded camera file, used instead of the shots above
		double length{ 0.0 };           // seconds the clip runs; 0 = not given

		[[nodiscard]] bool Empty() const noexcept { return clip.empty() && steps.empty(); }
		// Until everything in it is over.
		[[nodiscard]] double Duration() const noexcept;
	};

	struct TransformSetup
	{
		std::optional<FormRef> belt;  // must be worn to transform
		std::optional<FormRef> suit;  // equipped and unequipped by the sequences
		Sequence henshin;      // the quick one, for fights
		Sequence henshinFull;  // optional: with no enemies around
		Sequence revert;

		[[nodiscard]] bool Usable() const noexcept { return belt && suit; }
		[[nodiscard]] const Sequence& Pick(bool a_suitWorn, bool a_enemiesNear) const noexcept;
	};

	struct TransformLoadResult
	{
		TransformSetup setup;
		std::vector<std::string> warnings;
	};
	[[nodiscard]] TransformLoadResult ParseTransformSetup(std::string_view a_text);

	// Runs one sequence's steps on time. Fed with elapsed play time, so it stands still in menus.
	class Sequencer
	{
	public:
		void Start(Sequence a_sequence);
		void Cancel() noexcept;
		// Runs every step that has come due, in order.
		void Advance(double a_seconds, const std::function<void(const Step&)>& a_run);
		[[nodiscard]] bool Active() const noexcept { return _next < _sequence.steps.size(); }

	private:
		Sequence _sequence;
		std::size_t _next{ 0 };
		double _elapsed{ 0.0 };
	};

	// Decides whether a press of the transform button is ours. Decided once, when the button goes
	// down: from then until its release the game must not see it (or, if it isn't ours, must).
	//
	// The game hands the same event to several receivers in turn, so the same sample can be asked
	// about more than once; every receiver gets the same answer, but only the first a kTrigger.
	class ChordGate
	{
	public:
		enum class Verdict : std::uint8_t
		{
			kPass,     // not ours: the game gets it
			kTrigger,  // ours, just pressed
			kSwallow   // ours, still held or being released
		};
		struct Sample
		{
			bool down{ false };
			float heldSeconds{ 0.0f };
			std::uint32_t timeCode{ 0 };

			bool operator==(const Sample&) const = default;
		};
		// a_claim is only asked on a new press.
		Verdict OnSample(const Sample& a_sample, const std::function<bool()>& a_claim);

	private:
		std::optional<Sample> _last;
		bool _ours{ false };  // the press _last belongs to
	};
}
