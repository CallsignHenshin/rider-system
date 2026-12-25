#pragma once

#include "core/Log.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rcats
{
	enum class LayerId : std::uint8_t
	{
		kInput,
		kAnimReplacer,
		kCombo,
		kHitDetect,
		kImpact,
		kMovement,
		kParkour,
		kSkills,
		kTransform,
		kEffects,

		kCount
	};

	inline constexpr std::size_t kLayerCount = static_cast<std::size_t>(LayerId::kCount);

	[[nodiscard]] std::string_view ToString(LayerId a_id) noexcept;
	[[nodiscard]] std::optional<LayerId> ParseLayerId(std::string_view a_text) noexcept;

	using KeyList = std::vector<std::uint32_t>;

	struct InputConfig
	{
		// Each binding accepts several keys so keyboard and gamepad can coexist.
		KeyList forward{ 0x11 };  // W
		KeyList back{ 0x1F };     // S
		KeyList left{ 0x1E };     // A
		KeyList right{ 0x20 };    // D
		KeyList attack{ 0x100, 0x119 };  // Mouse1, PadRT
		// Extra dedicated key. Empty: use the game's own power attack button (PowerButtonHook).
		KeyList powerAttack{};
		// Also count holding Attack as a power attack. Off by default: a press is then never
		// ambiguous, so vanilla light attacks needn't wait for the release.
		bool holdToPower{ false };
		bool hookPowerButton{ true };
		KeyList block{ 0x101, 0x118 };  // Mouse2, PadLT (vanilla's block / aim buttons)
		KeyList transform{ 0x10A };  // PadDPadUp; only counts while Block is held

		float powerAttackHoldMs{ 300.0f };  // Attack held this long is no longer a light attack
		float chordWindowMs{ 120.0f };      // a direction released this recently still counts
		float bufferWindowMs{ 250.0f };     // how long an action waits for Combo to consume it
		float stickDeadzone{ 0.35f };       // left stick magnitude below this is neutral
		// Gamepad triggers are analog (0-1) and report a non-zero value at the lightest touch,
		// so a trigger counts as pressed at this value and released below half of it.
		float triggerThreshold{ 0.5f };
		bool logRawInput{ false };          // log every press/release and stick move (diagnostics)
		bool hookPlayerControls{ true };    // read input via the PlayerControls hook (else MenuControls)
	};

	// How AnimReplacer gets clips into the engine.
	enum class AnimBackendKind : std::uint8_t
	{
		kLog,          // play nothing, log what would play
		kDynamicIdle,  // FO4's dyn_ idle events (Phase 2)
	};

	struct AnimConfig
	{
		AnimBackendKind backend{ AnimBackendKind::kDynamicIdle };
		// Editor ID of the vanilla dyn_ idle whose event and graph runtime idles copy.
		// Empty = pick one automatically at game data ready.
		std::string idleTemplate;
		// Keep an attack press from the game while a clip may replace it (see AttackGate).
		bool holdBackVanilla{ true };
	};

	struct Config
	{
		log::Level logLevel{ log::Level::kInfo };
		bool crashTrace{ true };  // log the caller when the C runtime ends the game (CrashTrace)
		bool mainThread{ true };  // do engine work on the main thread (Main::OnIdle hook)
		std::array<bool, kLayerCount> layers{ []() {
			std::array<bool, kLayerCount> all{};
			all.fill(true);
			return all;
		}() };
		InputConfig input{};
		AnimConfig anim{};
		bool transformInvulnerable{ true };  // no damage, stagger or knockdown during a henshin (hit hooks)
		bool effectsLight{ true };  // real lights from clip markers
		bool effectsShake{ true };  // camera shake from clip markers (ThirdPersonState hook)
		bool transformBuff{ true };  // stronger while suited (stat, hit and overencumbered hooks)
		bool transformCamera{ true };  // camera shots during a transformation (ThirdPersonState hook)

		[[nodiscard]] bool IsEnabled(LayerId a_id) const noexcept { return layers[static_cast<std::size_t>(a_id)]; }
	};

	struct ConfigLoadResult
	{
		Config config{};
		bool fileFound{ false };
		std::vector<std::string> warnings{};  // logged by the caller once logging is up
	};

	// Unknown keys and bad values are reported as warnings and fall back to defaults;
	// a broken INI never stops the plugin from loading.
	[[nodiscard]] ConfigLoadResult ParseConfig(std::string_view a_text);
	[[nodiscard]] ConfigLoadResult LoadConfig(const std::filesystem::path& a_path);
}
