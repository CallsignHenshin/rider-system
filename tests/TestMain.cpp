// Minimal dependency-free test runner for the engine-free core.
#include "anim/AnimPlayer.h"
#include "anim/AnimReplacer.h"
#include "anim/AttackGate.h"
#include "anim/HeldClip.h"
#include "anim/ClipTimer.h"
#include "combo/ComboLayer.h"
#include "core/BytePattern.h"
#include "core/WorkQueue.h"
#include "core/Config.h"
#include "core/EventBus.h"
#include "core/Keys.h"
#include "core/LayerRegistry.h"
#include "core/Log.h"
#include "effects/CameraShake.h"
#include "effects/ClipEvents.h"
#include "effects/EffectsLayer.h"
#include "input/InputLayer.h"
#include "input/PressFilter.h"
#include "transform/CameraPath.h"
#include "transform/TransformScript.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
	int g_failures = 0;
	int g_checks = 0;

	void Check(bool a_ok, const char* a_expr, const char* a_file, int a_line)
	{
		++g_checks;
		if (!a_ok) {
			++g_failures;
			std::fprintf(stderr, "  FAIL %s:%d: %s\n", a_file, a_line, a_expr);
		}
	}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

	struct TestCase
	{
		const char* name;
		std::function<void()> fn;
	};

	std::vector<TestCase>& Tests()
	{
		static std::vector<TestCase> tests;
		return tests;
	}

	struct Registrar
	{
		Registrar(const char* a_name, std::function<void()> a_fn) { Tests().push_back({ a_name, std::move(a_fn) }); }
	};

#define TEST(name)                                       \
	void name();                                         \
	const Registrar name##_registrar{ #name, &name };    \
	void name()

	using namespace rcats;
	using input::Action;
	using input::ActionEvent;
	using input::Direction;

	constexpr std::uint32_t W = 0x11, S = 0x1F, A = 0x1E, D = 0x20, LMB = 0x100;

	// ---- Keys ---------------------------------------------------------------

	TEST(KeysParseNamesAndNumbers)
	{
		CHECK(keys::Parse("W") == 0x11u);
		CHECK(keys::Parse("w") == 0x11u);
		CHECK(keys::Parse(" Mouse1 ") == 0x100u);
		CHECK(keys::Parse("LMB") == 0x100u);
		CHECK(keys::Parse("PadRT") == keys::kGamepadRightTrigger);
		CHECK(keys::Parse("0x2A") == 0x2Au);
		CHECK(keys::Parse("57") == 57u);
		CHECK(!keys::Parse("NotAKey"));
		CHECK(!keys::Parse("0x999"));
		CHECK(keys::Name(0x100) == "Mouse1");
		CHECK(keys::Name(0x77) == "0x77");
	}

	TEST(KeysGamepadIdCodes)
	{
		CHECK(keys::FromGamepadIdCode(0x1000) == keys::kGamepadA);
		CHECK(keys::FromGamepadIdCode(0x0001) == keys::kGamepadDPadUp);
		CHECK(keys::FromGamepadIdCode(0x0A) == keys::kGamepadRightTrigger);
		CHECK(!keys::FromGamepadIdCode(0x0400));
	}

	TEST(KeysVirtualKeyToScanCode)
	{
		CHECK(keys::FromVirtualKey(0x57) == W);       // 'W'
		CHECK(keys::FromVirtualKey(0x41) == A);       // 'A'
		CHECK(keys::FromVirtualKey(0x53) == S);       // 'S'
		CHECK(keys::FromVirtualKey(0x44) == D);       // 'D'
		CHECK(keys::FromVirtualKey(0x26) == 0xC8u);   // VK_UP -> DIK_UP (the key seen in-game)
		CHECK(keys::FromVirtualKey(0xA1) == 0x36u);   // VK_RSHIFT -> DIK_RSHIFT
		CHECK(keys::FromVirtualKey(0x20) == 0x39u);   // Space
		CHECK(keys::FromVirtualKey(0x7B) == 0x58u);   // F12
		CHECK(!keys::FromVirtualKey(0xFF));
	}

	// ---- Config -------------------------------------------------------------

	TEST(ConfigDefaultsWhenEmpty)
	{
		const auto result = ParseConfig("");
		CHECK(result.warnings.empty());
		CHECK(result.config.IsEnabled(LayerId::kInput));
		CHECK(result.config.input.forward == KeyList{ W });
	}

	TEST(ConfigParsesSections)
	{
		const auto result = ParseConfig(
			"; comment\r\n"
			"[General]\n"
			"LogLevel = debug\n"
			"[Layers]\n"
			"Combo = 0   # inline comment\n"
			"parkour=false\n"
			"[Input]\n"
			"Attack = Mouse1, PadRB\n"
			"PowerAttack = none\n"
			"PowerAttackHoldMs = 450\n"
			"TriggerThreshold = 0.7\n"
			"LogRawInput = 1\n"
			"HoldForPowerAttack = 1\n"
			"HookPowerAttackButton = 0\n"
			"[AnimReplacer]\n"
			"Backend = idle\n"
			"IdleTemplate = SomeIdle\n"
			"HoldBackVanillaAttack = 0\n");
		CHECK(result.warnings.empty());
		CHECK(result.config.anim.backend == AnimBackendKind::kDynamicIdle);
		CHECK(result.config.anim.idleTemplate == "SomeIdle");
		CHECK(!result.config.anim.holdBackVanilla);
		CHECK(result.config.logLevel == log::Level::kDebug);
		CHECK(!result.config.IsEnabled(LayerId::kCombo));
		CHECK(!result.config.IsEnabled(LayerId::kParkour));
		CHECK(result.config.IsEnabled(LayerId::kInput));
		CHECK((result.config.input.attack == KeyList{ 0x100, keys::kGamepadRightShoulder }));
		CHECK(result.config.input.powerAttack.empty());
		CHECK(result.config.input.powerAttackHoldMs == 450.0f);
		CHECK(result.config.input.triggerThreshold == 0.7f);
		CHECK(result.config.input.logRawInput);
		CHECK(result.config.input.holdToPower);
		CHECK(!result.config.input.hookPowerButton);
		CHECK(result.config.anim.backend == AnimBackendKind::kDynamicIdle);
	}

	TEST(ConfigBadValuesWarnAndKeepDefaults)
	{
		const auto result = ParseConfig(
			"[General]\nLogLevel = loud\n"
			"[Input]\nForward = Banana\nChordWindowMs = -5\nMystery = 1\n"
			"[Layers\n");
		CHECK(result.warnings.size() == 5);
		CHECK(result.config.logLevel == log::Level::kInfo);
		CHECK(result.config.input.forward == KeyList{ W });
		CHECK(result.config.input.chordWindowMs == 120.0f);
	}

	TEST(ConfigMissingFile)
	{
		const auto result = LoadConfig("definitely/not/here.ini");
		CHECK(!result.fileFound);
		CHECK(result.warnings.size() == 1);
	}

	// ---- EventBus -----------------------------------------------------------

	struct Ping { int value; };
	struct Pong { int value; };

	TEST(EventBusRoutesByType)
	{
		EventBus bus;
		int pings = 0, pongs = 0;
		const auto token = bus.Subscribe<Ping>([&](const Ping& p) { pings += p.value; });
		bus.Subscribe<Pong>([&](const Pong& p) { pongs += p.value; });

		bus.Publish(Ping{ 2 });
		bus.Publish(Pong{ 5 });
		CHECK(pings == 2);
		CHECK(pongs == 5);

		bus.Unsubscribe(token);
		bus.Publish(Ping{ 2 });
		CHECK(pings == 2);
		CHECK(bus.SubscriberCount() == 1);
	}

	TEST(EventBusIsolatesThrowingHandlers)
	{
		EventBus bus;
		int reached = 0;
		bus.Subscribe<Ping>([](const Ping&) { throw std::runtime_error("boom"); });
		bus.Subscribe<Ping>([&](const Ping&) { ++reached; });
		bus.Publish(Ping{ 0 });
		CHECK(reached == 1);
	}

	// ---- LayerRegistry ------------------------------------------------------

	TEST(LayerRegistryFailSafe)
	{
		Config cfg;
		cfg.layers[static_cast<std::size_t>(LayerId::kCombo)] = false;

		LayerRegistry reg;
		reg.Register(LayerId::kInput, [] { return true; });
		reg.Register(LayerId::kCombo, [] { return true; });
		reg.Register(LayerId::kHitDetect, [] { return false; });
		reg.Register(LayerId::kImpact, []() -> bool { throw std::runtime_error("address not found"); });
		reg.InstallAll(cfg);

		CHECK(reg.GetState(LayerId::kInput) == LayerState::kActive);
		CHECK(reg.GetState(LayerId::kCombo) == LayerState::kDisabledByConfig);
		CHECK(reg.GetState(LayerId::kHitDetect) == LayerState::kFailed);
		CHECK(reg.GetState(LayerId::kImpact) == LayerState::kFailed);
		CHECK(reg.GetState(LayerId::kParkour) == LayerState::kNotRegistered);
	}

	// ---- InputLayer ---------------------------------------------------------

	// Most tests cover the optional hold-to-power mode, where one button means two attacks.
	InputConfig HoldConfig()
	{
		InputConfig cfg;
		cfg.holdToPower = true;
		return cfg;
	}

	struct InputFixture
	{
		EventBus bus;
		std::vector<ActionEvent> events;
		std::vector<input::BlockEvent> blocks;
		input::InputLayer layer;

		explicit InputFixture(InputConfig a_cfg = HoldConfig()) :
			layer(std::move(a_cfg), bus)
		{
			bus.Subscribe<ActionEvent>([this](const ActionEvent& e) { events.push_back(e); });
			bus.Subscribe<input::BlockEvent>([this](const input::BlockEvent& e) { blocks.push_back(e); });
		}
	};

	TEST(InputTapIsLightAttack)
	{
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.OnButton(LMB, false, 1.10);
		CHECK(f.events.size() == 1);
		CHECK(f.events[0].action == Action::kLightAttack);
		CHECK(f.events[0].direction == Direction::kNeutral);
	}

	TEST(InputHoldIsPowerAttackOnce)
	{
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.OnButton(LMB, true, 1.20);  // held repeat, below threshold
		CHECK(f.events.empty());
		f.layer.OnButton(LMB, true, 1.31);  // held repeat crosses 300 ms
		f.layer.OnButton(LMB, true, 1.40);
		f.layer.OnButton(LMB, false, 1.50); // release swallowed
		CHECK(f.events.size() == 1);
		CHECK(f.events[0].action == Action::kPowerAttack);
	}

	TEST(InputDirectionalChords)
	{
		InputFixture f;
		const std::pair<std::uint32_t, Direction> cases[] = {
			{ W, Direction::kForward }, { S, Direction::kBack },
			{ A, Direction::kLeft }, { D, Direction::kRight },
		};
		double t = 0.0;
		for (const auto& [key, dir] : cases) {
			t += 10.0;
			f.layer.OnButton(key, true, t);
			f.layer.OnButton(LMB, true, t + 0.01);
			f.layer.OnButton(LMB, true, t + 0.40);  // held repeat past 300 ms
			f.layer.OnButton(LMB, false, t + 0.45);
			f.layer.OnButton(key, false, t + 0.50);
		}
		CHECK(f.events.size() == 4);
		for (std::size_t i = 0; i < f.events.size() && i < 4; ++i) {
			CHECK(f.events[i].action == Action::kPowerAttack);
			CHECK(f.events[i].direction == cases[i].second);
		}
	}

	TEST(InputMostRecentDirectionWins)
	{
		InputFixture f;
		f.layer.OnButton(W, true, 1.0);
		f.layer.OnButton(D, true, 1.2);
		CHECK(f.layer.CurrentDirection(1.3) == Direction::kRight);
		f.layer.OnButton(D, false, 1.4);
		CHECK(f.layer.CurrentDirection(1.5) == Direction::kForward);
	}

	TEST(InputChordWindowLeniency)
	{
		InputFixture f;
		f.layer.OnButton(S, true, 1.00);
		f.layer.OnButton(S, false, 1.05);
		CHECK(f.layer.CurrentDirection(1.10) == Direction::kBack);   // 50 ms after release
		CHECK(f.layer.CurrentDirection(1.30) == Direction::kNeutral); // 250 ms, outside 120 ms
	}

	TEST(InputLeftStickDirection)
	{
		InputFixture f;
		f.layer.OnLeftStick(0.1f, 0.2f, 1.0);
		CHECK(f.layer.CurrentDirection(1.0) == Direction::kNeutral);
		f.layer.OnLeftStick(0.2f, -0.9f, 1.0);
		CHECK(f.layer.CurrentDirection(1.0) == Direction::kBack);
		f.layer.OnLeftStick(-0.8f, 0.3f, 1.0);
		CHECK(f.layer.CurrentDirection(1.0) == Direction::kLeft);
	}

	TEST(InputStickFlickChordLeniency)
	{
		InputFixture f;
		f.layer.OnLeftStick(0.0f, 0.9f, 1.00);
		f.layer.OnLeftStick(0.0f, 0.0f, 1.05);  // let go
		CHECK(f.layer.CurrentDirection(1.10) == Direction::kForward);  // 50 ms after
		CHECK(f.layer.CurrentDirection(1.30) == Direction::kNeutral);  // outside 120 ms
	}

	TEST(InputGamepadTriggerThreshold)
	{
		constexpr auto RT = keys::kGamepadRightTrigger;
		InputFixture f;
		f.layer.OnAnalogButton(RT, 0.2f, 1.00);  // resting finger: not a press
		f.layer.OnAnalogButton(RT, 0.0f, 1.05);
		CHECK(f.events.empty());

		f.layer.OnAnalogButton(RT, 0.6f, 2.00);  // press
		f.layer.OnAnalogButton(RT, 0.4f, 2.05);  // dips below threshold, above half: still held
		f.layer.OnAnalogButton(RT, 0.6f, 2.08);
		f.layer.OnAnalogButton(RT, 0.1f, 2.10);  // release
		CHECK(f.events.size() == 1);              // no chatter into a second attack
		CHECK(f.events.size() == 1 && f.events[0].action == Action::kLightAttack);
	}

	TEST(InputGamepadHoldAndStickIsDirectionalPower)
	{
		constexpr auto RT = keys::kGamepadRightTrigger;
		InputFixture f;
		f.layer.OnLeftStick(0.0f, -1.0f, 1.00);  // stick back
		f.layer.OnAnalogButton(RT, 1.0f, 1.01);
		f.layer.OnAnalogButton(RT, 1.0f, 1.20);  // held repeats from the engine
		f.layer.OnAnalogButton(RT, 1.0f, 1.35);  // past 300 ms
		f.layer.OnAnalogButton(RT, 0.0f, 1.50);
		CHECK(f.events.size() == 1);
		CHECK(f.events.size() == 1 && f.events[0].action == Action::kPowerAttack);
		CHECK(f.events.size() == 1 && f.events[0].direction == Direction::kBack);
	}

	TEST(InputGamePowerButton)
	{
		InputFixture f{ InputConfig{} };  // defaults: the game's button, no hold-to-power
		f.layer.OnButton(W, true, 1.0);
		f.layer.OnPowerAttack(1.1);
		CHECK(f.events.size() == 1 && f.events[0].action == Action::kPowerAttack);
		CHECK(f.events[0].direction == Direction::kForward);
		CHECK(f.layer.PeekBuffered(1.2).has_value());
		// A long hold of Attack is vanilla's power attack: we report nothing, not a light attack.
		f.layer.OnButton(LMB, true, 2.0);
		f.layer.OnButton(LMB, true, 2.31);
		f.layer.OnButton(LMB, false, 2.4);
		CHECK(f.events.size() == 1);
		f.layer.OnButton(LMB, true, 3.0);
		f.layer.OnButton(LMB, false, 3.1);
		CHECK(f.events.size() == 2 && f.events[1].action == Action::kLightAttack);
	}

	TEST(InputDedicatedPowerKey)
	{
		InputConfig cfg;
		cfg.powerAttack = { 0x38 };  // LAlt
		InputFixture f(cfg);

		f.layer.OnButton(0x38, true, 1.0);
		f.layer.OnButton(0x38, true, 1.1);  // repeat does not re-fire
		f.layer.OnButton(0x38, false, 1.2);
		CHECK(f.events.size() == 1);
		CHECK(f.events[0].action == Action::kPowerAttack);

		// With a dedicated key, holding Attack stays a light attack.
		for (double t = 2.0; t <= 3.0; t += 0.1) {
			f.layer.OnButton(LMB, true, t);  // the engine repeats a held button every frame
		}
		f.layer.Update(3.0);
		f.layer.OnButton(LMB, false, 3.1);
		CHECK(f.events.size() == 2);
		CHECK(f.events[1].action == Action::kLightAttack);
	}

	TEST(InputLostReleaseExpiresWithoutAttack)
	{
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.OnButton(W, true, 1.00);
		// No repeats and no release (e.g. a menu opened). Much later:
		f.layer.Update(60.0);
		CHECK(f.events.empty());  // no bogus power attack
		CHECK(f.layer.CurrentDirection(60.0) == Direction::kNeutral);
		f.layer.OnButton(LMB, false, 60.1);  // the stray release is ignored too
		CHECK(f.events.empty());
	}

	TEST(InputBlockHoldStartsAndEnds)
	{
		constexpr auto LT = keys::kGamepadLeftTrigger;
		InputFixture f;
		f.layer.OnLeftStick(0.0f, -0.9f, 1.00);
		f.layer.OnAnalogButton(LT, 0.2f, 1.00);  // light touch: below TriggerThreshold
		CHECK(f.blocks.empty());
		f.layer.OnAnalogButton(LT, 0.8f, 1.02);
		f.layer.OnAnalogButton(LT, 0.8f, 1.10);  // held repeats don't re-fire
		f.layer.OnAnalogButton(LT, 0.8f, 1.50);
		CHECK(f.blocks.size() == 1 && f.blocks[0].active && f.blocks[0].direction == Direction::kBack);
		CHECK(f.layer.IsBlocking());
		f.layer.OnAnalogButton(LT, 0.0f, 1.60);
		CHECK(f.blocks.size() == 2 && !f.blocks[1].active);
		CHECK(!f.layer.IsBlocking());
		CHECK(f.events.empty());  // blocking is not an attack and never enters the buffer
		CHECK(!f.layer.PeekBuffered(1.60).has_value());

		const auto parsed = ParseConfig("[Input]\nBlock = Mouse2\n");
		CHECK(parsed.config.input.block == KeyList{ 0x101 });
	}

	TEST(InputLostBlockReleaseEndsBlock)
	{
		InputFixture f;
		f.layer.OnButton(0x101, true, 1.00);  // Mouse2
		CHECK(f.layer.IsBlocking());
		f.layer.Update(5.0);  // repeats stopped without a release
		CHECK(!f.layer.IsBlocking());
		CHECK(f.blocks.size() == 2 && !f.blocks[1].active);
	}

	TEST(InputLostReleaseNeverBecomesPowerAttack)
	{
		// In-game 2026-12-04: Mouse1 pressed at the main menu, release and repeats lost.
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.Update(1.31);  // per-frame ticks past the hold time, but no held repeats
		f.layer.Update(1.45);
		CHECK(f.events.empty());
		f.layer.Update(1.60);  // and then the hold expires
		f.layer.OnButton(LMB, false, 1.70);
		CHECK(f.events.empty());
	}

	TEST(InputLateReleaseIsPowerAttack)
	{
		// In-game 2026-12-21: held 0.34 s, but no held repeat arrived after the 0.3 s mark.
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.OnButton(LMB, true, 1.28);
		f.layer.OnButton(LMB, false, 1.34);
		CHECK(f.events.size() == 1 && f.events[0].action == Action::kPowerAttack);
	}

	TEST(InputBufferExpiresAndConsumes)
	{
		InputFixture f;
		f.layer.OnButton(LMB, true, 1.00);
		f.layer.OnButton(LMB, false, 1.05);
		CHECK(f.layer.PeekBuffered(1.10).has_value());
		CHECK(!f.layer.PeekBuffered(1.40).has_value());  // 350 ms > 250 ms window

		f.layer.OnButton(LMB, true, 2.00);
		f.layer.OnButton(LMB, false, 2.05);
		const auto first = f.layer.ConsumeBuffered(2.10);
		CHECK(first.has_value() && first->action == Action::kLightAttack);
		CHECK(!f.layer.ConsumeBuffered(2.11).has_value());
	}

	// ---- AnimReplacer -------------------------------------------------------

	using anim::AnimContext;
	using anim::Slot;
	using anim::State;
	using anim::WeaponClass;

	constexpr std::string_view kRules = R"(
; comment
[PunchAny]
Slot = LightAttack
Clip = a/any.hkx

[PunchForward]
Slot      = LightAttack
Direction = Forward, Left
Weapon    = Unarmed
Priority  = 5
Clip      = fwd.hkx

[PunchForwardTie]
Slot      = LightAttack
Direction = Forward
Priority  = 5
Clip      = tie.hkx

[SneakPower]
Slot     = PowerAttack
State    = Sneaking, !InAir
Form     = Rider
Clip     = sneak.hkx

[Off]
Enabled = 0
Slot    = Block
Clip    = off.hkx
)";

	AnimContext Ctx(Slot a_slot, Direction a_dir, WeaponClass a_weapon = WeaponClass::kUnarmed)
	{
		AnimContext ctx;
		ctx.slot = a_slot;
		ctx.direction = a_dir;
		ctx.weapon = a_weapon;
		ctx.suited = true;
		return ctx;
	}

	TEST(BytePatternMatches)
	{
		const std::uint8_t code[] = { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x55 };
		CHECK(PatternLength("48 89 5C 24 10 55") == 6);
		CHECK(MatchesPattern(code, "48 89 5C 24 10 55"));
		CHECK(MatchesPattern(code, "48 89 5c 24"));      // prefix, lower case
		CHECK(MatchesPattern(code, "48 ?? 5C ? 10"));    // wildcards
		CHECK(MatchesPattern(code, "  48  89 "));        // extra spaces
		CHECK(!MatchesPattern(code, "48 89 5C 24 11"));  // one byte off
		CHECK(!MatchesPattern(code, "48 89 5C 24 10 55 00"));  // longer than the code
	}

	TEST(BytePatternHooked)
	{
		constexpr std::string_view kPattern = "48 89 5C 24 10 44 89 44 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E9 48 81 EC B0 00 00 00";
		std::vector<std::uint8_t> code{ 0x48, 0x89, 0x5C, 0x24, 0x10, 0x44, 0x89, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
			0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0xE9, 0x48, 0x81, 0xEC, 0xB0, 0x00, 0x00, 0x00 };
		CHECK(MatchesPattern(code, kPattern));
		CHECK(!MatchesHookedPattern(code, kPattern));  // not hooked

		auto near = code;  // as found in the log, 2026-12-24
		std::ranges::copy(std::vector<std::uint8_t>{ 0xE9, 0x3E, 0x5C, 0x29, 0xFF }, near.begin());
		CHECK(!MatchesPattern(near, kPattern));
		CHECK(MatchesHookedPattern(near, kPattern));
		near[6] ^= 1;  // some other function behind the jump
		CHECK(!MatchesHookedPattern(near, kPattern));

		auto far = code;
		std::ranges::copy(std::vector<std::uint8_t>{ 0xFF, 0x25, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x90 }, far.begin());
		CHECK(MatchesHookedPattern(far, kPattern));
		far.back() ^= 1;
		CHECK(!MatchesHookedPattern(far, kPattern));

		CHECK(!MatchesHookedPattern(near, "48 89 5C 24 10 44"));  // too little left to compare
		CHECK(!MatchesHookedPattern({}, kPattern));
	}

	TEST(BytePatternRejectsMalformed)
	{
		const std::uint8_t code[] = { 0x48, 0x89 };
		CHECK(PatternLength("") == 0);
		CHECK(PatternLength("4") == 0);
		CHECK(PatternLength("489") == 0);
		CHECK(PatternLength("48 GG") == 0);
		CHECK(!MatchesPattern(code, ""));
		CHECK(!MatchesPattern(code, "48 8"));
		CHECK(!MatchesPattern(code, "48 zz"));
	}

	TEST(AnimRulesParse)
	{
		const auto r = anim::ParseAnimRules(kRules, "test.ini");
		CHECK(r.warnings.empty());
		CHECK(r.rules.size() == 4);  // [Off] is disabled
		CHECK(r.rules[0].clip == R"(a\any.hkx)");  // slashes normalised for the engine
		CHECK(r.rules[1].directions.size() == 2);
		CHECK(r.rules[3].requiredStates == anim::Bit(State::kSneaking));
		CHECK(r.rules[3].forbiddenStates == anim::Bit(State::kInAir));
		CHECK(r.rules[3].source == "test.ini");
	}

	TEST(AnimRulesResolvePriorityAndTies)
	{
		const auto rules = anim::ParseAnimRules(kRules, "test.ini").rules;
		// Forward unarmed: PunchForward and PunchForwardTie both priority 5, first defined wins.
		auto* rule = anim::Resolve(rules, Ctx(Slot::kLightAttack, Direction::kForward));
		CHECK(rule && rule->name == "PunchForward");
		// Forward with an unknown weapon: PunchForward needs Unarmed, so the tie rule wins.
		rule = anim::Resolve(rules, Ctx(Slot::kLightAttack, Direction::kForward, WeaponClass::kUnknown));
		CHECK(rule && rule->name == "PunchForwardTie");
		// Back: only the catch-all matches.
		rule = anim::Resolve(rules, Ctx(Slot::kLightAttack, Direction::kBack));
		CHECK(rule && rule->name == "PunchAny");
		// No block rule is enabled: vanilla.
		CHECK(anim::Resolve(rules, Ctx(Slot::kBlock, Direction::kNeutral)) == nullptr);
	}

	TEST(AnimRulesStatesAndTags)
	{
		const auto rules = anim::ParseAnimRules(kRules, "test.ini").rules;
		auto ctx = Ctx(Slot::kPowerAttack, Direction::kNeutral);
		ctx.form = "rider";  // tags compare case-insensitively
		CHECK(anim::Resolve(rules, ctx) == nullptr);  // not sneaking
		ctx.states = anim::Bit(State::kSneaking);
		CHECK(anim::Resolve(rules, ctx) != nullptr);
		ctx.states |= anim::Bit(State::kInAir);
		CHECK(anim::Resolve(rules, ctx) == nullptr);  // forbidden state
		ctx.states = anim::Bit(State::kSneaking);
		ctx.form.clear();
		CHECK(anim::Resolve(rules, ctx) == nullptr);  // wrong form
	}

	TEST(AnimRulesBadInputWarnsAndSkips)
	{
		const auto r = anim::ParseAnimRules(R"(
stray = 1
[NoSlot]
Clip = x.hkx
[NoClip]
Slot = Idle
[BadDir]
Slot = Idle
Direction = Up
Clip = x.hkx
[Good]
Slot = Idle
Clip = good.hkx
Colour = red
)", "bad.ini");
		CHECK(r.rules.size() == 1 && r.rules[0].name == "Good");  // unknown keys only warn
		CHECK(r.warnings.size() == 6);  // stray, NoSlot, NoClip, BadDir value + skip, Colour
	}

	struct FakeBackend final : anim::AnimBackend
	{
		std::vector<std::string>* calls;
		bool accept{ true };
		bool replaces{ true };

		explicit FakeBackend(std::vector<std::string>& a_calls) :
			calls(&a_calls)
		{}

		std::string_view Name() const noexcept override { return "fake"; }
		bool ReplacesVanilla() const noexcept override { return replaces; }
		bool Play(const anim::PlayRequest& a_request) override
		{
			calls->push_back("play " + a_request.clip);
			return accept;
		}
		void Stop() override { calls->push_back("stop"); }
		void Reset() override { calls->push_back("reset"); }
	};

	TEST(AnimPlayerPlaysAndStopsHeldClips)
	{
		const auto rules = anim::ParseAnimRules(R"(
[Jab]
Slot = LightAttack
Suit = Any
Clip = jab.hkx
[Guard]
Slot = Block
Suit = Any
Clip = guard.hkx
)", "test.ini").rules;

		EventBus bus;
		std::vector<std::string> calls;
		auto backend = std::make_unique<FakeBackend>(calls);
		auto* fake = backend.get();
		anim::AnimReplacer replacer(rules, bus, {});
		anim::AnimPlayer player(std::move(backend), bus);
		input::InputLayer layer(HoldConfig(), bus);

		layer.OnButton(LMB, true, 1.00);
		layer.OnButton(LMB, false, 1.10);
		CHECK((calls == std::vector<std::string>{ "play jab.hkx" }));
		CHECK(player.Playing() == Slot::kLightAttack);

		layer.OnButton(0x101, true, 2.0);   // block start plays the guard clip
		layer.OnButton(0x101, false, 2.5);  // and releasing block stops it
		CHECK((calls == std::vector<std::string>{ "play jab.hkx", "play guard.hkx", "stop" }));
		CHECK(!player.Playing());

		// A block release while an attack clip plays leaves the attack alone.
		layer.OnButton(LMB, true, 3.00);
		layer.OnButton(LMB, false, 3.10);
		bus.Publish(input::BlockEvent{ false, Direction::kNeutral, 3.2 });
		CHECK(calls.back() == "play jab.hkx");

		// A block held across a save load is forgotten: its release must not stop anything.
		layer.OnButton(0x101, true, 3.5);
		CHECK(calls.back() == "play guard.hkx");
		player.Reset();
		CHECK(!player.Playing());
		layer.OnButton(0x101, false, 3.7);
		CHECK(calls.back() == "reset");

		// An attack clip takes over from a held block: letting go of block leaves it alone.
		layer.OnButton(0x101, true, 3.75);
		layer.OnButton(LMB, true, 3.80);
		layer.OnButton(LMB, false, 3.85);
		layer.OnButton(0x101, false, 3.90);
		CHECK(calls.back() == "play jab.hkx");

		// A backend that refuses: nothing counts as playing, vanilla takes over.
		fake->accept = false;
		layer.OnButton(LMB, true, 4.00);
		layer.OnButton(LMB, false, 4.10);
		CHECK(!player.Playing());
	}

	struct GateFixture
	{
		using Verdict = anim::AttackGate::Verdict;

		EventBus bus;
		std::vector<std::string> calls;
		AnimContext ctx;
		FakeBackend* fake;
		anim::AnimReplacer replacer;
		anim::AnimPlayer player;
		input::InputLayer layer;
		anim::AttackGate gate;

		GateFixture() :
			replacer(anim::ParseAnimRules("[P]\nSlot = PowerAttack\nDirection = Forward\nWeapon = Unarmed\n"
										  "State = !Sneaking\nClip = p.hkx\n", "t.ini").rules, bus, [this]() { return ctx; }),
			player(MakeBackend(), bus),
			layer(HoldConfig(), bus),
			gate(bus, [this]() { return fake->replaces && replacer.CouldReplace(Slot::kPowerAttack); }, 0.5)
		{
			ctx.suited = true;
			ctx.weapon = WeaponClass::kUnarmed;
		}

		std::unique_ptr<anim::AnimBackend> MakeBackend()
		{
			auto backend = std::make_unique<FakeBackend>(calls);
			fake = backend.get();
			return backend;
		}

		// Same order as in-game: Input sees the sample first, then the attack handler hook.
		Verdict Sample(bool a_down, double a_now, bool a_new = false)
		{
			layer.OnButton(LMB, a_down, a_now);
			return gate.OnAttackSample(a_down, a_new, a_now);
		}
	};

	// Input -> AnimReplacer / ComboLayer -> AnimPlayer -> gate, wired as in Main.cpp.
	struct ComboFixture
	{
		using Verdict = anim::AttackGate::Verdict;

		EventBus bus;
		std::vector<std::string> calls;
		AnimContext ctx;
		bool paused{ false };
		double now{ 1.0 };
		FakeBackend* fake;
		anim::AnimReplacer replacer;
		anim::AnimPlayer player;
		input::InputLayer layer;
		combo::ComboLayer combo;
		anim::AttackGate gate;

		ComboFixture() :
			replacer(anim::ParseAnimRules("[J]\nSlot = LightAttack\nClip = jab.hkx\n"
										  "[P]\nSlot = PowerAttack\nClip = p.hkx\n", "t.ini").rules, bus, [this]() { return ctx; }),
			player(MakeBackend(), bus),
			layer({}, bus),
			combo(anim::ParseCombos("[S]\nWeapon = Unarmed\nState = !Sneaking\nHit = 1.hkx, 1.0, 1.5\nHit = 2.hkx, 0.8, 1.3\n"
									"Hit = 3.hkx, 0.6, 1.2\n", "t.ini").rules, bus, [this]() { return ctx; }, [this]() { return paused; }),
			gate(bus, [this]() { return combo.CouldClaim() || replacer.CouldReplace(Slot::kLightAttack); }, 0.35)
		{
			ctx.suited = true;
			ctx.weapon = WeaponClass::kUnarmed;
			replacer.SetClaim([this](const ActionEvent& a_event) { return combo.Claim(a_event); });
		}
		std::unique_ptr<anim::AnimBackend> MakeBackend()
		{
			auto backend = std::make_unique<FakeBackend>(calls);
			fake = backend.get();
			return backend;
		}
		void Wait(double a_seconds)
		{
			for (int frames = static_cast<int>(a_seconds * 100.0 + 0.5); frames > 0; --frames) layer.Update(now += 0.01);
		}
		// A quick tap; what the game gets to see of its release.
		Verdict Tap()
		{
			layer.OnButton(LMB, true, now);
			gate.OnAttackSample(true, true, now);
			layer.OnButton(LMB, false, now);
			return gate.OnAttackSample(false, false, now);
		}
		bool Played(std::initializer_list<const char*> a_clips)
		{
			std::vector<std::string> wanted;
			for (const auto* clip : a_clips) wanted.push_back(std::string("play ") + clip);
			return std::exchange(calls, {}) == wanted;
		}
	};

	TEST(ComboChains)
	{
		ComboFixture f;
		using V = ComboFixture::Verdict;
		CHECK(f.Tap() == V::kSwallow && f.Played({ "1.hkx" }) && f.combo.CurrentHit() == 1);
		f.Wait(0.5);
		CHECK(f.Tap() == V::kSwallow && f.Played({}));  // early: remembered, and vanilla stays out
		f.Wait(0.4);
		CHECK(f.Played({}));
		f.Wait(0.15);
		CHECK(f.Played({ "2.hkx" }));
		f.Wait(0.6);
		CHECK(f.Tap() == V::kSwallow && f.Played({}));  // a little early: waits for the window
		f.Wait(0.15);
		CHECK(f.Played({}));
		f.Wait(0.1);
		CHECK(f.Played({ "3.hkx" }) && f.combo.CurrentHit() == 3);
		f.Wait(0.5);
		(void)f.Tap();
		f.Wait(0.2);
		CHECK(f.Played({ "1.hkx" }) && f.combo.CurrentHit() == 1);  // and round again
	}

	TEST(ComboMashing)
	{
		// The pace from the 2026-12-23 log, where most of these were thrown away.
		ComboFixture f;
		for (int i = 0; i < 12; ++i) {
			CHECK(f.Tap() == ComboFixture::Verdict::kSwallow);
			f.Wait(0.2);
		}
		CHECK(f.Played({ "1.hkx", "2.hkx", "3.hkx" }));
		f.Wait(0.2);  // the last presses still count once
		CHECK(f.Played({ "1.hkx" }));
		f.Wait(3.0);
		CHECK(f.Played({}) && f.combo.CurrentHit() == 0);
	}

	TEST(ComboHeld)
	{
		ComboFixture f;
		using V = ComboFixture::Verdict;
		// Starts on the press, and carries on with nothing leaking to vanilla.
		f.layer.OnButton(LMB, true, f.now);
		CHECK(f.Played({ "1.hkx" }));
		CHECK(f.gate.OnAttackSample(true, true, f.now) == V::kSwallow);
		const auto hold = [&](double a_seconds) {
			bool quiet = true;
			for (int frames = static_cast<int>(a_seconds * 100.0 + 0.5); frames > 0; --frames) {
				f.layer.OnButton(LMB, true, f.now + 0.01);
				f.Wait(0.01);
				quiet &= f.gate.OnAttackSample(true, false, f.now) == V::kSwallow;
			}
			return quiet;
		};
		CHECK(hold(2.6) && f.Played({ "2.hkx", "3.hkx", "1.hkx" }));
		f.layer.OnButton(LMB, false, f.now);
		CHECK(f.gate.OnAttackSample(false, false, f.now) == V::kSwallow);
		f.Wait(2.0);
		CHECK(f.Played({}) && f.combo.CurrentHit() == 0);

		// A power attack ends it, and the button still being down doesn't restart it.
		f.layer.OnButton(LMB, true, f.now);
		(void)f.gate.OnAttackSample(true, true, f.now);
		f.layer.OnPowerAttack(f.now);
		CHECK(hold(2.0) && f.Played({ "1.hkx", "p.hkx" }));
		f.layer.OnButton(LMB, false, f.now);
		CHECK(f.gate.OnAttackSample(false, false, f.now) == V::kSwallow && f.Played({}));

		// A slow trigger pull: the game counts the press before Input does.
		CHECK(f.gate.OnAttackSample(true, true, f.now) == V::kSwallow);
		f.Wait(0.05);
		f.layer.OnButton(LMB, true, f.now);
		CHECK(f.Played({ "1.hkx" }) && f.gate.OnAttackSample(true, false, f.now) == V::kSwallow);
		CHECK(f.gate.OnAttackSample(true, false, f.now + 1.0) == V::kSwallow);

		// A lost release doesn't keep it going.
		f.Wait(4.0);
		CHECK(f.combo.CurrentHit() == 0);
	}

	TEST(ComboStartsOver)
	{
		ComboFixture f;
		(void)f.Tap();
		f.Wait(1.6);
		CHECK(f.combo.CurrentHit() == 0);
		(void)f.Tap();
		CHECK(f.Played({ "1.hkx", "1.hkx" }));
		// Menus stop the clock.
		f.paused = true;
		f.Wait(5.0);
		f.paused = false;
		f.Wait(1.1);
		(void)f.Tap();
		CHECK(f.Played({ "2.hkx" }));
	}

	TEST(ComboEndsWhenInterrupted)
	{
		ComboFixture f;
		(void)f.Tap();
		f.layer.OnPowerAttack(f.now);  // cuts in with its own rule
		CHECK(f.Played({ "1.hkx", "p.hkx" }) && f.combo.CurrentHit() == 0);

		(void)f.Tap();
		f.ctx.canPlay = false;  // staggered
		f.Wait(0.02);
		CHECK(f.combo.CurrentHit() == 0 && f.Played({ "1.hkx" }));
		CHECK(f.Tap() == ComboFixture::Verdict::kPass && f.Played({}));
		f.ctx.canPlay = true;

		(void)f.Tap();
		f.Wait(0.8);
		(void)f.Tap();          // queued,
		f.ctx.canPlay = false;  // but then hit
		f.Wait(0.3);
		CHECK(f.Played({ "1.hkx" }));
		f.ctx.canPlay = true;

		(void)f.Tap();
		f.combo.SetCombos({});
		CHECK(f.combo.CurrentHit() == 0 && f.Tap() == ComboFixture::Verdict::kSwallow);
		CHECK(f.Played({ "1.hkx", "jab.hkx" }));  // without strings the single rules are back
	}

	TEST(ComboFallsBack)
	{
		ComboFixture f;
		f.ctx.weapon = WeaponClass::kOneHandMelee;
		(void)f.Tap();
		CHECK(f.Played({ "jab.hkx" }) && f.combo.CurrentHit() == 0);
		f.ctx.weapon = WeaponClass::kUnarmed;
		f.fake->accept = false;
		CHECK(f.Tap() == ComboFixture::Verdict::kReplayPress);  // no clip: vanilla gets its attack
		CHECK(f.Played({ "1.hkx", "jab.hkx" }) && f.combo.CurrentHit() == 0);
	}

	TEST(CombatNeedsSuit)
	{
		ComboFixture f;
		f.ctx.suited = false;  // the game's own attacks, light and power
		CHECK(f.Tap() == ComboFixture::Verdict::kPass && f.Played({}) && f.combo.CurrentHit() == 0);
		f.bus.Publish(ActionEvent{ Action::kPowerAttack, Direction::kNeutral, f.now });
		CHECK(f.Played({}));
		f.Wait(0.1);
		f.ctx.suited = true;
		CHECK(f.Tap() == ComboFixture::Verdict::kSwallow && f.Played({ "1.hkx" }));
		f.Wait(0.2);
		(void)f.Tap();
		f.ctx.suited = false;  // the suit came off: the kept press must not go on with the string
		f.Wait(1.5);
		CHECK(f.Played({}) && f.combo.CurrentHit() == 0);
	}

	TEST(SuitCondition)
	{
		const auto suitOf = [](std::string a_lines) {
			const auto result = anim::ParseAnimRules("[R]\nClip = a.hkx\n" + a_lines, "t.ini");
			return result.rules.empty() ? std::nullopt : std::optional{ result.rules[0].suit };
		};
		using anim::Suit;
		CHECK(suitOf("Slot = LightAttack\n") == Suit::kOn && suitOf("Slot = Block\n") == Suit::kOn);
		CHECK(suitOf("Slot = Idle\n") == Suit::kAny && suitOf("Suit = On\nSlot = Idle\n") == Suit::kOn);
		CHECK(suitOf("Slot = PowerAttack\nSuit = any\n") == Suit::kAny && suitOf("Slot = Block\nSuit = Off\n") == Suit::kOff);
		CHECK(!suitOf("Slot = Block\nSuit = maybe\n"));
		const auto combos = anim::ParseCombos("[A]\nHit = a.hkx, 1, 2\n[B]\nSuit = Any\nHit = b.hkx, 1, 2\n", "t.ini").rules;
		CHECK(combos.size() == 2 && combos[0].suit == Suit::kOn && combos[1].suit == Suit::kAny);
		auto ctx = Ctx(Slot::kLightAttack, Direction::kNeutral);
		ctx.suited = false;
		const auto* rule = anim::Resolve(combos, ctx);
		CHECK(rule && rule->name == "B");
	}

	TEST(ClipTimerEndsOnce)
	{
		anim::ClipTimer timer;
		double now = 5.0;
		const auto wait = [&](double a_seconds, bool a_paused = false) {
			int ended = 0;
			for (int i = static_cast<int>(a_seconds * 100.0 + 0.5); i > 0; --i) ended += timer.OnFrame(now += 0.01, a_paused);
			return ended;
		};
		CHECK(wait(1.0) == 0);
		timer.Start(1.0);
		CHECK(wait(0.9) == 0 && wait(5.0, true) == 0 && timer.Active());  // paused: the clip stands still
		CHECK(wait(0.3) == 1 && !timer.Active() && wait(3.0) == 0);
		timer.Start(1.0);
		now += 60.0;  // a hitch counts as one short frame
		CHECK(wait(0.5) == 0 && timer.Active());
		timer.Start(1.0);  // the next clip starts it over
		CHECK(wait(0.9) == 0 && wait(0.2) == 1);
		timer.Start(0.5);
		timer.Cancel();
		CHECK(wait(1.0) == 0);
	}

	TEST(CombosParse)
	{
		const auto parse = [](std::string a_lines) { return anim::ParseCombos("[S]\n" + a_lines, "t.ini"); };
		const auto good = parse("Weapon = Unarmed\nHit = a/b.hkx, 0.5, 1\nHit = c.hkx, 0, 2\n");
		CHECK(good.warnings.empty() && good.rules.size() == 1 && good.rules[0].hits.size() == 2);
		CHECK(good.rules[0].hits[0].clip == "a\\b.hkx" && good.rules[0].hits[0].from == 0.5 && good.rules[0].hits[0].until == 1.0);
		CHECK(good.rules[0].slot == Slot::kLightAttack);
		for (const auto* bad : { "", "Hit = a.hkx\n", "Hit = a.hkx, 1, 1\n", "Hit = a.hkx, -1, 1\n", "Hit = a.hkx, x, 1\n", "Hit = a.hkx, 1, 2, 3\n" }) {
			const auto result = parse(bad);
			CHECK(result.rules.empty() && !result.warnings.empty());
		}
		CHECK(parse("Clip = a.hkx\nHit = a.hkx, 1, 2\n").warnings.size() == 1);
		CHECK(!anim::ParseAnimRules("[S]\nSlot = LightAttack\nHit = a.hkx, 1, 2\n", "t.ini").warnings.empty());
	}

	// The smallest file ReadClipEvents takes, laid out as the game's are.
	std::string MakeClip(const std::vector<std::pair<float, std::string>>& a_events)
	{
		constexpr std::size_t kNames = 0x110, kData = 0x140;
		std::string file(kData + 0x100 + a_events.size() * 0x40, '\0');
		const auto put = [&](std::size_t a_at, auto a_value) { std::memcpy(file.data() + a_at, &a_value, sizeof(a_value)); };
		const auto text = [&](std::size_t a_at, std::string_view a_text) { std::memcpy(file.data() + a_at, a_text.data(), a_text.size()); };
		put(0, 0x57E0E057u);
		put(4, 0x10C0C010u);
		put(0x10, std::uint8_t{ 8 });
		put(0x14, std::int32_t{ 3 });
		put(0x3E, std::int16_t{ 0x10 });
		text(kNames + 5, "hkaSplineCompressedAnimation");

		// Animation at 0, its one track at 0x40, annotations at 0x60, texts after them.
		std::vector<std::pair<std::uint32_t, std::uint32_t>> fixups{ { 0x28, 0x40 }, { 0x48, 0x60 } };
		put(kData + 0x14, 2.5f);
		put(kData + 0x30, std::int32_t{ 1 });
		put(kData + 0x50, static_cast<std::int32_t>(a_events.size()));
		const auto texts = 0x60 + a_events.size() * 0x10;
		for (std::size_t i = 0; i < a_events.size(); ++i) {
			put(kData + 0x60 + i * 0x10, a_events[i].first);
			text(kData + texts + i * 0x20, a_events[i].second);
			fixups.push_back({ static_cast<std::uint32_t>(0x68 + i * 0x10), static_cast<std::uint32_t>(texts + i * 0x20) });
		}
		const auto local = static_cast<std::uint32_t>(texts + a_events.size() * 0x20);
		for (std::size_t i = 0; i < fixups.size(); ++i) put(kData + local + i * 8, fixups[i]);
		const auto global = static_cast<std::uint32_t>(local + fixups.size() * 8);
		put(kData + global, std::array<std::int32_t, 3>{ 0, 0, 5 });
		const char* names[]{ "__classnames__", "__types__", "__data__" };
		for (std::size_t i = 0; i < 3; ++i) text(0x50 + i * 0x40, names[i]);
		put(0x50 + 0x14, static_cast<std::uint32_t>(kNames));
		put(0x50 + 0x80 + 0x14, std::array<std::uint32_t, 5>{ static_cast<std::uint32_t>(kData), local, global, global, global + 12 });
		return file;
	}

	TEST(ClipEventsRead)
	{
		const auto file = MakeClip({ { 0.5f, "SoundPlay.Whoosh" }, { 0.1f, "Flash" } });
		const auto events = effects::ReadClipEvents(file);
		CHECK(events && events->size() == 2);
		if (events && events->size() == 2) {
			CHECK((*events)[0].name == "Flash" && (*events)[1].name == "SoundPlay.Whoosh");
			CHECK(std::abs((*events)[1].time - 0.5) < 1e-6);
		}
		const auto info = effects::ReadClip(file);
		CHECK(info && info->length == 2.5 && info->events.size() == 2);
		const auto none = effects::ReadClipEvents(MakeClip({}));
		CHECK(none && none->empty());
		CHECK(!effects::ReadClipEvents("") && !effects::ReadClipEvents("not a clip at all, but long enough to have a header in it, perhaps"));
		// Cut short or damaged anywhere: no crash, no endless loop.
		for (std::size_t size = 0; size < file.size(); ++size) (void)effects::ReadClipEvents(std::string_view(file).substr(0, size));
		for (std::size_t at = 0; at < file.size(); ++at) {
			auto broken = file;
			broken[at] = '\x7F';
			(void)effects::ReadClipEvents(broken);
		}
		CHECK(true);
	}

	TEST(EffectRulesParse)
	{
		const auto r = effects::ParseEffectRules("[Sounds]\nEvent = SoundPlay.*\nDo = Sound, Sound\\x\\*.wav\n"
												 "[Shake]\nEvent = Shake|1|*\nEvent = Shake|2|*\nDo = Shake, *, 0.2\n"
												 "[Flash]\nEvent = Flash ; comment\nDo = Mesh, fx\\a.nif, 2\nDo = Shader, Fallout4.esm:0x6F122\nAgain = 1.5\n");
		CHECK(r.warnings.empty() && r.rules.size() == 3 && r.rules[2].again == 1.5);
		const auto sound = effects::Apply(r.rules[0], "soundplay.Whoosh");
		CHECK(sound && sound->size() == 1 && (*sound)[0].file == "Sound\\x\\Whoosh.wav");
		const auto shake = effects::Apply(r.rules[1], "Shake|2|0.4");
		CHECK(shake && shake->size() == 1 && std::abs((*shake)[0].strength - 0.4f) < 1e-6f);
		CHECK(effects::Apply(r.rules[1], "Shake|1|loud")->empty());  // ours, but unreadable
		CHECK(!effects::Apply(r.rules[1], "Shake|3|0.4"));
		CHECK(effects::Apply(r.rules[2], "FLASH")->size() == 2 && !effects::Apply(r.rules[2], "Flash2"));

		// Fixed times, one clip only.
		const auto at = effects::ParseEffectRules("[A]\nClip = X\\Punch.hkx\nAt = 0.5, 2\nDo = Body, red, 2\n[Body Red]\nColor = ff8001\nEdge = 000000\n"
												  "Scroll = 0.5, -1\nTile = 2\nBrightness = 6\nBlend = Glow\n");
		CHECK(at.warnings.empty() && at.rules.size() == 1 && at.rules[0].at.size() == 2 && at.looks.size() == 1);
		CHECK(effects::AppliesTo(at.rules[0], "a/x/punch.HKX") && !effects::AppliesTo(at.rules[0], "a\\bigx\\Punch.hkx") && !effects::AppliesTo(at.rules[0], "Punch.hkx"));
		CHECK(effects::AppliesTo({}, "anything"));
		const auto& look = at.looks[0];
		CHECK(look.name == "Red" && look.color.r == 255 && look.color.g == 128 && look.color.b == 1 && look.glow && look.edgeOpacity == 1.0f);
		CHECK(look.scrollU == 0.5f && look.scrollV == -1.0f && look.tileU == 2.0f && look.tileV == 2.0f && look.brightness == 6.0f);
		CHECK(effects::ParseEffectRules("[A]\nEvent = a\nDo = Body, none\n").warnings.size() == 1);
		for (const auto* bad : { "Color = red", "Color = FF00", "Scroll = 1, x", "Tile = 1, 2, 3", "Brightness = -1", "Blend = Maybe", "Shine = 1" }) {
			CHECK(effects::ParseEffectRules(std::string("[Body B]\n") + bad).warnings.size() == 1);
		}

		// Lights: read like looks, fade in from where the last one was, hold, fade out.
		const auto lit = effects::ParseEffectRules("[A]\nEvent = a\nDo = Light, red, 2\n[Light Red]\nColor = ff8001\nRadius = 450\nBrightness = 4\nFadeIn = 0.5\nFadeOut = 1\n");
		CHECK(lit.warnings.empty() && lit.lights.size() == 1 && lit.lights[0].color.g == 128 && lit.lights[0].radius == 450.0f);
		const auto level = [&](double a_time, float a_start = 0.0f, double a_seconds = 2.0) { return effects::LightLevel(lit.lights[0], a_start, a_time, a_seconds).value_or(-1.0f); };
		CHECK(level(0) == 0.0f && level(0, 6.0f) == 6.0f && level(0.25) == 2.0f && level(0.25, 6.0f) == 5.0f && level(2) == 4.0f && level(2.5) == 2.0f && level(3) == -1.0f);
		CHECK(level(0.25, 0.0f, 0.25) == 2.0f && level(0.75, 0.0f, 0.25) == 1.0f);  // over before it was fully on
		CHECK(effects::ParseEffectRules("[A]\nEvent = a\nDo = Light, none\n[Body None]\n").warnings.size() == 1);
		for (const auto* bad : { "Color = red", "Radius = -1", "Radius = 9999", "Brightness = x", "Edge = FF0000" }) {
			CHECK(effects::ParseEffectRules(std::string("[Light B]\n") + bad).warnings.size() == 1);
		}
		CHECK(effects::LightLevel({ .fadeIn = 0.0f, .fadeOut = 0.0f }, 0.0f, 0.0, 1.0) == 3.0f && !effects::LightLevel({ .fadeIn = 0.0f, .fadeOut = 0.0f }, 0.0f, 1.01, 1.0));

		// The same marker can do one thing early in a clip and another late.
		const auto timed = effects::ParseEffectRules("[Late]\nEvent = a\nDo = Sound, late\nFrom = 9.5\n[Early]\nEvent = a\nDo = Sound, early\nUntil = 2\n");
		CHECK(timed.warnings.empty() && timed.rules.size() == 2);
		CHECK(!effects::Apply(timed.rules[0], "a", 9.4) && effects::Apply(timed.rules[0], "a", 9.5));
		CHECK(effects::Apply(timed.rules[1], "a", 1.9) && !effects::Apply(timed.rules[1], "a", 2.0));

		for (const auto* bad : { "At = 1\nDo = Sound, x", "Clip = a\nAt = -1\nDo = Sound, x", "Event = a\nDo = Sound, x\nFrom = 3\nUntil = 3", "Do = Sound, a.wav", "Event = a", "Event = a*b*\nDo = Sound, a.wav", "Event = a\nDo = Dance, x",
				 "Event = a\nDo = Shake, -1", "Event = a\nDo = Mesh, a.nif, -1", "Event = a\nDo = Art, nothing" }) {
			const auto result = effects::ParseEffectRules(std::string("[S]\n") + bad);
			CHECK(result.rules.empty() && !result.warnings.empty());
		}
	}

	TEST(EffectsAtFixedTimes)
	{
		EventBus bus;
		std::vector<std::string> ran;
		double now = 1.0;
		effects::EffectsLayer layer(
			effects::ParseEffectRules("[S]\nEvent = M\nDo = Sound, marker\n[A]\nClip = b.hkx\nAt = 0.1, 0.5\nDo = Sound, at\n[O]\nClip = other.hkx\nEvent = M\nAt = 0.2\nDo = Sound, never\n").rules, bus,
			{ [&](std::string_view a_clip) -> std::optional<std::vector<effects::ClipEvent>> {
				 if (a_clip == "x\\b.hkx") return std::vector<effects::ClipEvent>{ { 0.3, "M" } };
				 return std::nullopt;  // packed: no markers to read
			 },
				[&](const effects::Action& a_action) { ran.push_back(a_action.file); }, []() { return false; }, []() { return false; } });
		const auto play = [&](std::string_view a_clip) {
			bus.Publish(anim::ReplacementStarted{ Slot::kIdle, a_clip, now });
			for (int i = 0; i < 100; ++i) bus.Publish(input::FrameEvent{ now += 0.01 });
			return std::exchange(ran, {});
		};
		using Ran = std::vector<std::string>;
		CHECK((play("x\\b.hkx") == Ran{ "at", "marker", "at" }));  // in order of time
		CHECK((play("packed\\b.hkx") == Ran{ "at", "at" }));
		CHECK(play("x\\c.hkx").empty());
	}
	TEST(EffectsPlayOnTime)
	{
		EventBus bus;
		std::vector<std::string> ran;
		bool paused = false;
		bool interrupted = false;
		int loads = 0;
		double now = 1.0;
		effects::EffectsLayer layer(
			effects::ParseEffectRules("[S]\nEvent = S.*\nDo = Sound, *\nDo = Sound, *2\n[M]\nEvent = Smoke\nDo = Mesh, smoke\nAgain = 1\n").rules, bus,
			{ [&](std::string_view a_clip) -> std::optional<std::vector<effects::ClipEvent>> {
				 ++loads;
				 if (a_clip != "a") return std::nullopt;
				 return std::vector<effects::ClipEvent>{ { 0.0, "S.x" }, { 0.2, "Smoke" }, { 0.4, "Unknown" }, { 0.5, "Smoke" }, { 1.3, "Smoke" }, { 1.5, "S.y" } };
			 },
				[&](const effects::Action& a_action) { ran.push_back(a_action.file); }, [&]() { return paused; }, [&]() { return interrupted; } });
		const auto wait = [&](double a_seconds) {
			for (int frames = static_cast<int>(a_seconds * 100.0 + 0.5); frames > 0; --frames) bus.Publish(input::FrameEvent{ now += 0.01 });
		};
		const auto start = [&](std::string_view a_clip, Slot a_slot = Slot::kLightAttack) { bus.Publish(anim::ReplacementStarted{ a_slot, a_clip, now }); };
		using Ran = std::vector<std::string>;
		const auto got = [&](const Ran& a_wanted) { return std::exchange(ran, {}) == a_wanted; };

		wait(0.1);
		start("a");
		CHECK(got({}));
		wait(0.1);
		CHECK(got({ "x", "x2" }));  // every action of the marker
		wait(0.15);
		CHECK(got({ "smoke" }));
		paused = true;
		wait(5.0);
		paused = false;
		wait(0.5);
		CHECK(got({}));  // the clip stood still, and the second smoke came too soon
		wait(1.0);
		CHECK(got({ "smoke", "y", "y2" }));

		start("a");  // cut off by the next clip, which has none
		wait(0.05);
		start("b");
		wait(2.0);
		CHECK(got({ "x", "x2" }));
		start("a");
		wait(0.05);
		interrupted = true;
		wait(0.05);
		interrupted = false;
		wait(2.0);
		CHECK(got({ "x", "x2" }) && loads == 2);  // and files are read once

		// The press that started the clip doesn't cancel it; a later vanilla power attack does.
		start("a", Slot::kPowerAttack);
		bus.Publish(ActionEvent{ Action::kPowerAttack, Direction::kNeutral, now });
		wait(0.3);
		CHECK(got({ "x", "x2", "smoke" }));
		bus.Publish(ActionEvent{ Action::kPowerAttack, Direction::kNeutral, now });
		wait(2.0);
		CHECK(got({}));
		// Letting go of block ends a block clip only.
		start("a");
		bus.Publish(input::BlockEvent{ false, Direction::kNeutral, now });
		wait(0.05);
		CHECK(got({ "x", "x2" }));
		start("a", Slot::kBlock);
		bus.Publish(input::BlockEvent{ false, Direction::kNeutral, now });
		wait(2.0);
		CHECK(got({}));
	}

	TEST(CameraShakeDies)
	{
		effects::CameraShake shake;
		CHECK(!shake.Active() && shake.Current().right == 0.0f);
		shake.Add(0.4f, 0.3f);
		shake.Add(0.1f, 5.0f);  // weaker: ignored
		float early = 0.0f, late = 0.0f;
		for (int i = 0; i < 30; ++i) {
			shake.Advance(0.0095);
			const auto o = shake.Current();
			const float size = std::max(std::abs(o.right), std::abs(o.up));
			CHECK(size <= 4.0f);
			(i < 15 ? early : late) = std::max(i < 15 ? early : late, size);
		}
		CHECK(early > 1.0f && late < early);
		shake.Advance(0.05);
		CHECK(!shake.Active() && shake.Current().up == 0.0f);
	}

	TEST(AttackGateSwallowsReplacedAttack)
	{
		GateFixture f;
		using V = GateFixture::Verdict;
		f.layer.OnButton(W, true, 1.00);
		CHECK(f.Sample(true, 1.00, true) == V::kSwallow);
		f.layer.OnButton(W, true, 1.20);
		CHECK(f.Sample(true, 1.20) == V::kSwallow);
		f.layer.OnButton(W, true, 1.31);
		CHECK(f.Sample(true, 1.31) == V::kSwallow);  // recognised, clip taken
		CHECK((f.calls == std::vector<std::string>{ "play p.hkx" }));
		CHECK(f.Sample(true, 1.60) == V::kSwallow);  // rest of the hold stays hidden
		CHECK(f.Sample(false, 1.70) == V::kSwallow);
		CHECK(f.Sample(false, 1.72) == V::kPass);
	}

	TEST(AttackGateHandsBackWhatNoClipTakes)
	{
		GateFixture f;
		using V = GateFixture::Verdict;
		// A tap: the game gets press and release together.
		CHECK(f.Sample(true, 1.00, true) == V::kSwallow);
		CHECK(f.Sample(false, 1.10) == V::kReplayPress);
		// A neutral power attack has no rule: handed back as soon as it's recognised.
		CHECK(f.Sample(true, 2.00, true) == V::kSwallow);
		CHECK(f.Sample(true, 2.31) == V::kReplayPress);
		CHECK(f.Sample(true, 2.40) == V::kPass);
		CHECK(f.Sample(false, 2.50) == V::kPass);
		CHECK(f.calls.empty());
		// The backend refuses the clip: vanilla gets its attack.
		f.fake->accept = false;
		f.layer.OnButton(W, true, 3.00);
		CHECK(f.Sample(true, 3.00, true) == V::kSwallow);
		f.layer.OnButton(W, true, 3.31);
		CHECK(f.Sample(true, 3.31) == V::kReplayPress);
		CHECK(f.Sample(false, 3.40) == V::kPass);
	}

	TEST(AttackGateLeavesOtherAttacksAlone)
	{
		GateFixture f;
		using V = GateFixture::Verdict;
		const auto passes = [&](double a_at) {
			const bool press = f.Sample(true, a_at, true) == V::kPass;
			return f.Sample(false, a_at + 0.1) == V::kPass && press;
		};
		f.ctx.weapon = WeaponClass::kRanged;
		CHECK(passes(1.0));
		f.ctx.weapon = WeaponClass::kUnarmed;
		f.ctx.states = anim::Bit(anim::State::kSneaking);
		CHECK(passes(2.0));
		f.ctx.states = 0;
		f.ctx.canPlay = false;  // e.g. first person or power armor
		CHECK(passes(3.0));
		f.layer.OnButton(W, true, 3.5);  // and no clip plays then either
		f.layer.OnButton(LMB, true, 3.5);
		f.layer.OnButton(LMB, true, 3.9);
		f.layer.OnButton(LMB, false, 3.95);
		CHECK(f.calls.empty());
		f.ctx.canPlay = true;
		f.fake->replaces = false;  // log backend
		CHECK(passes(5.0));
	}

	TEST(AttackGateRecovers)
	{
		GateFixture f;
		using V = GateFixture::Verdict;
		// Input never recognises anything (e.g. a half-pulled trigger): give up in time.
		CHECK(f.gate.OnAttackSample(true, true, 1.0) == V::kSwallow);
		CHECK(f.gate.OnAttackSample(true, false, 1.4) == V::kSwallow);
		CHECK(f.gate.OnAttackSample(true, false, 1.5) == V::kReplayPress);
		CHECK(f.gate.OnAttackSample(true, false, 1.6) == V::kPass);
		// Release lost to a menu: the next real press starts over.
		CHECK(f.gate.OnAttackSample(true, true, 9.0) == V::kSwallow);
		CHECK(f.gate.OnAttackSample(false, false, 9.1) == V::kReplayPress);
	}

	TEST(AnimReplacerFollowsInputEvents)
	{
		EventBus bus;
		std::vector<std::string> played;
		bus.Subscribe<anim::AnimRequest>([&](const anim::AnimRequest& e) { played.emplace_back(e.clip); });

		int providerCalls = 0;
		{
			anim::AnimReplacer replacer(anim::ParseAnimRules(kRules, "test.ini").rules, bus, [&]() {
				++providerCalls;
				AnimContext ctx;
				ctx.suited = true;
				ctx.weapon = WeaponClass::kUnarmed;
				ctx.direction = Direction::kBack;  // must be overwritten by the event's direction
				return ctx;
			});

			input::InputLayer layer(HoldConfig(), bus);
			layer.OnButton(W, true, 1.00);
			layer.OnButton(LMB, true, 1.00);
			layer.OnButton(LMB, false, 1.10);  // forward light attack
			CHECK(played.size() == 1 && played.back() == "fwd.hkx");

			layer.OnButton(0x101, true, 2.0);   // block start: no enabled rule, vanilla
			layer.OnButton(0x101, false, 2.2);  // block end never requests
			CHECK(played.size() == 1);
			CHECK(providerCalls == 2);
		}
		// Destroyed: no longer subscribed.
		bus.Publish(ActionEvent{ Action::kLightAttack, Direction::kForward, 3.0 });
		CHECK(played.size() == 1);
	}

	TEST(HeldClip_ReplacedOnlyWhenSure)
	{
		using namespace std::chrono_literals;
		CHECK(!anim::HeldClipReplaced(true, 3000ms));          // still looping: stop it
		CHECK(anim::HeldClipReplaced(false, 3000ms));          // a stimpak took over: leave it
		CHECK(!anim::HeldClipReplaced(false, 100ms));          // quick tap, may still be loading
		CHECK(!anim::HeldClipReplaced(std::nullopt, 3000ms));  // unknown: don't risk getting stuck
	}

	TEST(ClipOverClipSwitchesState)
	{
		CHECK(!anim::UseSecondState(false, true));   // the second state is the busy one, or neither
		CHECK(anim::UseSecondState(true, true));     // hit 2 over hit 1
		CHECK(!anim::UseSecondState(true, false));   // the last clip is over
		CHECK(anim::UseSecondState(true, std::nullopt));  // can't tell: the free one is always safe
	}

	TEST(WorkQueueOrder)
	{
		WorkQueue queue;
		std::vector<int> ran;
		queue.Drain();
		queue.Push([&]() { ran.push_back(1); queue.Push([&]() { ran.push_back(3); }); });
		queue.Push([&]() { ran.push_back(2); });
		CHECK(ran.empty());
		queue.Drain();
		CHECK((ran == std::vector{ 1, 2 }));  // what the work itself pushed waits a turn
		queue.Drain();
		CHECK((ran == std::vector{ 1, 2, 3 }));
		queue.Drain();
		CHECK(ran.size() == 3);

		std::atomic<int> sum{ 0 };
		std::vector<std::jthread> threads;
		for (int t = 0; t < 4; ++t) threads.emplace_back([&]() { for (int i = 0; i < 500; ++i) queue.Push([&]() { ++sum; }); });
		for (int i = 0; i < 50; ++i) queue.Drain();
		threads.clear();
		queue.Drain();
		CHECK(sum == 2000);
	}

	TEST(BodyLookDark)
	{
		const auto r = effects::ParseEffectRules("[Body A]\nColor = FF0000\nDark = 0.7\nRise = 0.4\n[Body B]\nColor = FF0000\n");
		CHECK(r.warnings.empty() && r.looks.size() == 2);
		CHECK(r.looks[0].dark == 0.7f && r.looks[0].rise == 0.4f && r.looks[1].dark == 0.0f);
		CHECK(!effects::ParseEffectRules("[Body A]\nDark = -1\n").warnings.empty());
	}

	TEST(DiagnosticsConfig)
	{
		CHECK(ParseConfig("").config.mainThread && !ParseConfig("[General]\nMainThread = 0\n").config.mainThread);
		CHECK(ParseConfig("").config.crashTrace && ParseConfig("").config.effectsShake && ParseConfig("").config.effectsLight);
		const auto off = ParseConfig("[General]\nCrashTrace = 0\n[Effects]\nCameraShake = 0\nLights = 0\n");
		CHECK(off.warnings.empty() && !off.config.crashTrace && !off.config.effectsShake && !off.config.effectsLight);
		CHECK(ParseConfig("[General]\nCrashTrace = maybe\n").warnings.size() == 1);
	}

	TEST(TransformBeltOverSuit)
	{
		const std::string items = "[Items]\nBelt = A.esp:0x802\nSuit = A.esp:0x800\n";
		const std::string steps = "[Henshin]\nStep = 1, SuitOn\n[Revert]\nStep = 1, SuitOff\n";
		const auto without = transform::ParseTransformSetup(items + steps);
		CHECK(without.warnings.empty() && without.setup.Usable() && !without.setup.beltOverSuit);
		const auto with = transform::ParseTransformSetup(items + "BeltOverSuit = A.esp:0x804\n" + steps);
		CHECK(with.warnings.empty() && with.setup.beltOverSuit && with.setup.beltOverSuit->id == 0x804 && with.setup.belt->id == 0x802);
		const auto empty = transform::ParseTransformSetup(items + "BeltOverSuit =\n" + steps);
		CHECK(empty.warnings.empty() && !empty.setup.beltOverSuit);
	}

	TEST(SuitBuffParses)
	{
		const auto none = transform::ParseTransformSetup("");
		CHECK(none.setup.buff == transform::SuitBuff{});  // on unless changed
		const auto set = transform::ParseTransformSetup("[Buff]\nAttack = 2\nhealth = 1.25\nStamina = 3\nToughness = 50\nResistances = 0\nCarryAnything = 0\n");
		CHECK(set.warnings.empty());
		CHECK((set.setup.buff == transform::SuitBuff{ 2.0f, 1.25f, 3.0f, 50.0f, 0.0f, false }));
		// Zero health would be death, and nothing could be divided by it.
		const auto bad = transform::ParseTransformSetup("[Buff]\nHealth = 0\nStamina = -1\nAttack = lots\nToughness = -5\nCarryAnything = 2\nLuck = 3\n");
		CHECK(bad.warnings.size() == 6 && bad.setup.buff == transform::SuitBuff{});
		CHECK(!ParseConfig("[Transform]\nBuff = 0\n").config.transformBuff && ParseConfig("").config.transformBuff);
	}

	TEST(SuitBuffKeepsShare)
	{
		// As the engine does it: stored maximum and damage, shown through the buff.
		const transform::StatChange health{ .scale = 1.5f };
		const float maximum = 100.0f;
		float damage = 0.0f;
		const auto shown = [&]() { return health.Shown(maximum + damage); };
		CHECK(shown() == 150.0f);
		damage += health.Stored(-120.0f);
		CHECK(std::abs(shown() - 30.0f) < 0.01f);
		CHECK(maximum + damage > 0.0f && std::abs(maximum + damage - 20.0f) < 0.01f);  // suit off: still alive, still 20%
		damage += health.Stored(15.0f);
		CHECK(std::abs(shown() - 45.0f) < 0.01f);
		damage += health.Stored(-45.0f);
		CHECK(shown() <= 0.01f && maximum + damage <= 0.01f);  // dead with the suit is dead without
		const transform::StatChange resist{ .add = 100.0f };
		CHECK(resist.Shown(25.0f) == 125.0f && transform::StatChange{}.Shown(7.0f) == 7.0f && transform::StatChange{}.Stored(7.0f) == 7.0f);
	}

	TEST(TransformFormRefs)
	{
		using transform::ParseFormRef;
		const auto ref = ParseFormRef(" My Mod.esp : 0x800 ");
		CHECK(ref && ref->plugin == "My Mod.esp" && ref->id == 0x800);
		CHECK(ParseFormRef("Fallout4.esm:1E55D6")->id == 0x1E55D6);
		CHECK(!ParseFormRef("Fallout4.esm"));
		CHECK(!ParseFormRef("Fallout4.esm:0xZZ"));
		CHECK(!ParseFormRef("Fallout4.esm:0x01001234"));  // has a load order part
		CHECK(!ParseFormRef(":0x800"));
	}

	TEST(TransformSetupParses)
	{
		using namespace transform;
		const auto r = ParseTransformSetup(
			"[Items]\nBelt = A.esp:0x802\nSuit = A.esp:0x800\n"
			"[Henshin]\nClip = a\\b.hkx\nStep = 3.0, SuitOn\nStep = 0.5, Sound, Sound\\x.wav ; note\n"
			"Step = 2, Shader, Fallout4.esm:0x6F122, 1.5\nStep = 2, Screen, Fallout4.esm:0x64C26\n"
			"Step = 1, Shader, Fallout4.esm:0x6F122, -1\nStep = 1, Dance\n"
			"[Revert]\nStep = 1, Sound, Sound\\y.wav\n");
		CHECK(r.setup.Usable());
		CHECK(r.setup.henshin.clip == "a\\b.hkx");
		const auto& steps = r.setup.henshin.steps;
		CHECK(steps.size() == 4);
		CHECK(steps[0].kind == StepKind::kSound && steps[0].file == "Sound\\x.wav");
		CHECK(steps[1].kind == StepKind::kShader && steps[1].seconds == 1.5f);
		CHECK(steps[2].kind == StepKind::kScreen);  // same time: file order kept
		CHECK(steps[3].kind == StepKind::kSuitOn);
		CHECK(r.setup.revert.steps.size() == 2 && r.setup.revert.steps[1].kind == StepKind::kSuitOff);  // added
		CHECK(r.warnings.size() == 3);  // endless shader, unknown kind, missing SuitOff
		CHECK(!ParseTransformSetup("[Items]\nBelt =\nSuit =\n").setup.Usable());
		CHECK(ParseTransformSetup("[Items]\nBelt =\nSuit =\n").warnings.empty());
	}

	TEST(TransformSequencerRunsOnTime)
	{
		using namespace transform;
		Sequence seq;
		seq.steps = { { 0.0, StepKind::kSound }, { 1.0, StepKind::kShader }, { 1.0, StepKind::kSuitOn }, { 2.0, StepKind::kArt } };
		std::vector<StepKind> ran;
		const auto run = [&](const Step& a_step) { ran.push_back(a_step.kind); };
		Sequencer s;
		s.Advance(5.0, run);
		CHECK(ran.empty() && !s.Active());
		s.Start(seq);
		s.Advance(0.0, run);
		CHECK(ran.size() == 1);
		s.Advance(0.9, run);
		CHECK(ran.size() == 1);
		s.Advance(0.2, run);
		CHECK(ran.size() == 3 && ran.back() == StepKind::kSuitOn);
		s.Cancel();
		s.Advance(5.0, run);
		CHECK(ran.size() == 3 && !s.Active());
		s.Start(seq);
		s.Advance(9.0, run);
		CHECK(ran.size() == 7 && !s.Active());
	}

	TEST(TransformChordGate)
	{
		using transform::ChordGate;
		using V = ChordGate::Verdict;
		bool claim = false;
		int asked = 0;
		const auto claims = [&]() { ++asked; return claim; };
		ChordGate gate;
		std::uint32_t time = 0;
		const auto next = [&](bool a_down) { return ChordGate::Sample{ a_down, 0.0f, ++time }; };
		// Not ours on the press: still not ours if block is added while it's down.
		CHECK(gate.OnSample(next(true), claims) == V::kPass);
		claim = true;
		CHECK(gate.OnSample(next(true), claims) == V::kPass);
		CHECK(gate.OnSample(next(false), claims) == V::kPass);
		CHECK(asked == 1);
		// Ours on the press: the game sees nothing of it, even if block is let go first.
		CHECK(gate.OnSample(next(true), claims) == V::kTrigger);
		claim = false;
		CHECK(gate.OnSample(next(true), claims) == V::kSwallow);
		CHECK(gate.OnSample(next(false), claims) == V::kSwallow);
		CHECK(gate.OnSample(next(true), claims) == V::kPass);
	}

	TEST(TransformChordGateSharedByReceivers)
	{
		using transform::ChordGate;
		using V = ChordGate::Verdict;
		bool claim = true;
		int asked = 0;
		const auto claims = [&]() { ++asked; return claim; };
		ChordGate gate;
		// Favorites and the menus each get the same press and release: one trigger, no leaks.
		CHECK(gate.OnSample({ true, 0.0f, 10 }, claims) == V::kTrigger);
		CHECK(gate.OnSample({ true, 0.0f, 10 }, claims) == V::kSwallow);
		CHECK(gate.OnSample({ true, 0.1f, 20 }, claims) == V::kSwallow);
		CHECK(gate.OnSample({ true, 0.1f, 20 }, claims) == V::kSwallow);
		CHECK(gate.OnSample({ false, 0.2f, 30 }, claims) == V::kSwallow);
		CHECK(gate.OnSample({ false, 0.2f, 30 }, claims) == V::kSwallow);
		CHECK(asked == 1);
		// Not ours: both see all of it, even if the answer would change in between.
		claim = false;
		CHECK(gate.OnSample({ true, 0.0f, 40 }, claims) == V::kPass);
		claim = true;
		CHECK(gate.OnSample({ true, 0.0f, 40 }, claims) == V::kPass);
		CHECK(gate.OnSample({ false, 0.1f, 50 }, claims) == V::kPass);
		CHECK(gate.OnSample({ false, 0.1f, 50 }, claims) == V::kPass);
		CHECK(asked == 2);
		CHECK(gate.OnSample({ true, 0.0f, 60 }, claims) == V::kTrigger);
	}

	TEST(TransformPicksSequence)
	{
		using namespace transform;
		const std::string items = "[Items]\nBelt = A.esp:0x802\nSuit = A.esp:0x800\n[Henshin]\nStep = 1, SuitOn\n[Revert]\nStep = 1, SuitOff\n";
		const auto quick = ParseTransformSetup(items);
		CHECK(quick.warnings.empty());
		CHECK(&quick.setup.Pick(false, false) == &quick.setup.henshin);  // no full one: always the quick one
		const auto both = ParseTransformSetup(items + "[HenshinFull]\nClip = long.hkx\n");
		CHECK(both.warnings.size() == 1 && both.setup.henshinFull.steps.size() == 1);  // SuitOn added
		CHECK(&both.setup.Pick(false, false) == &both.setup.henshinFull);
		CHECK(&both.setup.Pick(false, true) == &both.setup.henshin);
		CHECK(&both.setup.Pick(true, false) == &both.setup.revert);
	}

	TEST(CameraKeysParse)
	{
		using namespace transform;
		const auto cut = ParseCameraKey("2.5, cut, -30, 90, 110, 105");
		CHECK(cut && cut->time == 2.5 && cut->move == CameraMove::kCut);
		CHECK(cut && cut->pose.angle == -30.0f && cut->pose.distance == 90.0f && cut->pose.height == 110.0f && cut->pose.look == 105.0f);
		CHECK(ParseCameraKey("4, MOVE, 0, 50, 70, 70")->move == CameraMove::kMove);
		CHECK(ParseCameraKey("9, end")->move == CameraMove::kEnd);
		for (const auto bad : { "", "1", "1, cut", "1, cut, 0, 90, 110", "1, cut, 0, 90, 110, 105, 3", "1, spin, 0, 90, 110, 105",
				 "-1, end", "1, cut, 0, 0, 110, 105", "1, cut, x, 90, 110, 105", "1, end, 5" }) {
			CHECK(!ParseCameraKey(bad));
		}
		const auto r = ParseTransformSetup("[HenshinFull]\nClip = a.hkx\nCamera = 5, end\nCamera = 1, cut, 0, 90, 110, 105\nCamera = 2, cut\n");
		CHECK(r.warnings.size() == 1);
		CHECK(r.setup.henshinFull.camera.size() == 2 && r.setup.henshinFull.camera[0].time == 1.0);
	}

	TEST(CameraTrackPlays)
	{
		using namespace transform;
		CameraTrack track;
		CHECK(!track.Active() && !track.Current());
		track.Start({ *ParseCameraKey("1, cut, 0, 100, 100, 100"), *ParseCameraKey("2, cut, 90, 50, 70, 70"),
			*ParseCameraKey("4, move, 270, 150, 30, 90"), *ParseCameraKey("5, end") });
		CHECK(track.Active() && !track.Current());  // the game's camera until the first shot
		track.Advance(1.5);
		CHECK(track.Current()->distance == 100.0f);  // holds until the cut
		track.Advance(0.5);
		CHECK(track.Current()->angle == 90.0f);
		track.Advance(1.0);
		CHECK(track.Current()->angle == 180.0f && track.Current()->distance == 100.0f);  // halfway
		track.Advance(1.5);
		CHECK(track.Current()->angle == 270.0f);
		track.Advance(0.5);
		CHECK(!track.Active() && !track.Current());
		track.Start({ *ParseCameraKey("0, cut, 0, 100, 100, 100"), *ParseCameraKey("5, end") });
		CHECK(track.Current().has_value());
		track.Cancel();
		CHECK(!track.Active() && !track.Current());
		track.Start({});
		CHECK(!track.Active() && !track.Current());
	}

	TEST(CameraPlacement)
	{
		using namespace transform;
		const auto near = [](const Vec3& a_v, float a_x, float a_y, float a_z) {
			return std::abs(a_v.x - a_x) < 0.01f && std::abs(a_v.y - a_y) < 0.01f && std::abs(a_v.z - a_z) < 0.01f;
		};
		// Player faces north (+Y); a camera in front of them looks south, so its right is west.
		const auto front = PlaceCamera({ 0.0f, 100.0f, 90.0f, 90.0f }, { 10.0f, 20.0f, 30.0f }, 0.0f);
		CHECK(near(front.position, 10.0f, 120.0f, 120.0f));
		CHECK(near(front.forward, 0.0f, -1.0f, 0.0f) && near(front.right, -1.0f, 0.0f, 0.0f) && near(front.up, 0.0f, 0.0f, 1.0f));
		// 90 = the player's right: east when they face north, south when they face east.
		CHECK(near(PlaceCamera({ 90.0f, 100.0f, 0.0f, 0.0f }, {}, 0.0f).position, 100.0f, 0.0f, 0.0f));
		CHECK(near(PlaceCamera({ 90.0f, 100.0f, 0.0f, 0.0f }, {}, 1.5707963f).position, 0.0f, -100.0f, 0.0f));
		// From below: looks up, and the axes stay square.
		const auto low = PlaceCamera({ 30.0f, 100.0f, 20.0f, 120.0f }, {}, 1.0f);
		CHECK(low.forward.z > 0.6f && low.up.z > 0.6f && std::abs(low.right.z) < 0.001f);
		CHECK(std::abs(low.forward.x * low.up.x + low.forward.y * low.up.y + low.forward.z * low.up.z) < 0.001f);

		CHECK(near(*KeepClear(front, 1.0f), 10.0f, 108.0f, 120.0f));  // always a little inside
		CHECK(near(*KeepClear(front, 0.6f), 10.0f, 68.0f, 120.0f));
		CHECK(!KeepClear(front, 0.3f));  // no room
	}

	TEST(PressFilterHoldsBackNewPresses)
	{
		input::PressFilter filter;
		CHECK(!filter.Hides(1, true, false));   // block, held from before
		CHECK(!filter.Hides(1, true, true));
		CHECK(filter.Hides(2, true, true));     // new press
		CHECK(!filter.Hides(1, false, true));   // the old one's release still arrives
		CHECK(filter.Hides(1, true, true));     // pressed again: hidden
		CHECK(filter.Hides(1, false, true));
		CHECK(filter.Hides(2, true, false));    // still held when the block ends: hidden to the end
		CHECK(filter.Hides(2, false, false));
		CHECK(!filter.Hides(2, true, false));
		CHECK(!filter.Hides(2, false, true));
		CHECK(!filter.Hides(3, false, true));   // a release out of nowhere
	}

	constexpr std::string_view kPathJson = R"({
		"name": "Te\"st", "extra": [1, {"a": null, "b": [true, false]}], "duration": 3.0,
		"camera_start": 0.5, "camera_end": 2.0,
		"frames": [
			{"t": 0.0, "pos": [0, -100, 120], "rot": [0, 0, 0, 1], "yaw": 0.0},
			{"t": 1.0, "pos": [0, -50, 100.0], "rot": [0, 0, 0, -1]},
			{"t": 2.0, "pos": [100, 0, 1e2], "rot": [0, 0, 0.70710678, 0.70710678]}
		]
	})";

	TEST(CameraPathParses)
	{
		using namespace transform;
		const auto path = ParseCameraPath(kPathJson);
		CHECK(path && path->frames.size() == 3 && path->duration == 3.0 && path->start == 0.5 && path->end == 2.0);

		const auto frames = [](std::string a_frames) { return ParseCameraPath("{\"frames\": [" + a_frames + "]}"); };
		const std::string a = R"({"t": 0, "pos": [0, 0, 0], "rot": [0, 0, 0, 1]})";
		const std::string b = R"({"t": 1, "pos": [0, 0, 0], "rot": [0, 0, 0, 1]})";
		CHECK(frames(a + "," + b) && frames(a + "," + b)->end == 1.0);
		CHECK(!frames(""));
		CHECK(!frames(a));                                                   // no time to show it
		CHECK(!frames(b + "," + a));                                         // out of order
		CHECK(!frames(a + "," + b + ","));                                   // broken JSON
		CHECK(!frames(a + R"(,{"t": 1, "pos": [0, 0, 0]})"));                // no rotation
		CHECK(!frames(a + R"(,{"t": 1, "pos": [0, 0], "rot": [0, 0, 0, 1]})"));
		CHECK(!frames(a + R"(,{"t": 1, "pos": [0, 0, 0], "rot": [0, 0, 0, 0]})"));
		CHECK(!ParseCameraPath(""));
		CHECK(!ParseCameraPath(kPathJson.substr(0, kPathJson.size() / 2)));  // cut off
		CHECK(!ParseCameraPath(std::string(kPathJson) + "x"));
		CHECK(!ParseCameraPath("{\"x\": " + std::string(100000, '[')));      // must not run out of stack
	}

	bool Near(const transform::Vec3& a_v, float a_x, float a_y, float a_z)
	{
		return std::abs(a_v.x - a_x) < 0.01f && std::abs(a_v.y - a_y) < 0.01f && std::abs(a_v.z - a_z) < 0.01f;
	}

	TEST(PathTrackPlays)
	{
		using namespace transform;
		PathTrack track;
		CHECK(!track.Active() && !track.Current());
		track.Start(std::make_shared<const CameraPath>(*ParseCameraPath(kPathJson)));
		CHECK(track.Active() && !track.Current());  // before camera_start
		track.Advance(0.5);
		CHECK(Near(track.Current()->frame.position, 0.0f, -75.0f, 110.0f));
		CHECK(std::abs(track.Current()->frame.rotation.w) > 0.999f);  // q and -q: no turn between them
		track.Advance(1.0);
		const auto turning = PlacePathFrame(track.Current()->frame, {}, 0.0f);
		CHECK(Near(turning.forward, -0.7071f, 0.7071f, 0.0f));  // half of a quarter turn left
		track.Advance(0.6);  // 0.1 s past the end: half way back, holding the last frame
		CHECK(std::abs(track.Current()->weight - 0.5f) < 0.01f);
		CHECK(Near(track.Current()->frame.position, 100.0f, 0.0f, 100.0f));
		track.Advance(0.11);
		CHECK(!track.Active() && !track.Current());
		track.Start(nullptr);
		CHECK(!track.Active());
	}

	TEST(PathFrameToWorld)
	{
		using namespace transform;
		const PathFrame behind{ 0.0, { 10.0f, -100.0f, 120.0f }, {} };
		const auto north = PlacePathFrame(behind, { 1.0f, 2.0f, 3.0f }, 0.0f);
		CHECK(Near(north.position, 11.0f, -98.0f, 123.0f));
		CHECK(Near(north.right, 1.0f, 0.0f, 0.0f) && Near(north.forward, 0.0f, 1.0f, 0.0f) && Near(north.up, 0.0f, 0.0f, 1.0f));
		// Facing east (+X): behind is west, the player's right is south.
		const auto east = PlacePathFrame(behind, {}, 1.5707963f);
		CHECK(Near(east.position, -100.0f, -10.0f, 120.0f));
		CHECK(Near(east.forward, 1.0f, 0.0f, 0.0f) && Near(east.right, 0.0f, -1.0f, 0.0f));
		// The same place described both ways.
		const auto shot = PlaceCamera({ 180.0f, 100.0f, 90.0f, 90.0f }, {}, 0.7f);
		const auto path = PlacePathFrame({ 0.0, { 0.0f, -100.0f, 90.0f }, {} }, {}, 0.7f);
		CHECK(Near(path.position, shot.position.x, shot.position.y, shot.position.z));
		CHECK(Near(path.forward, shot.forward.x, shot.forward.y, shot.forward.z));
		CHECK(Near(path.right, shot.right.x, shot.right.y, shot.right.z));

		const auto half = BlendViews(north, east, 0.5f);
		CHECK(Near(half.forward, 0.7071f, 0.7071f, 0.0f) && Near(half.right, 0.7071f, -0.7071f, 0.0f) && Near(half.up, 0.0f, 0.0f, 1.0f));
		const auto opposite = PlacePathFrame(behind, {}, 3.1415927f);
		CHECK(Near(BlendViews(north, opposite, 0.5f).up, 0.0f, 0.0f, 1.0f));  // no in-between, still usable
	}

	TEST(SequenceDuration)
	{
		using namespace transform;
		const auto parse = [](std::string a_lines) { return ParseTransformSetup("[Henshin]\nClip = a.hkx\n" + a_lines); };
		CHECK(parse("").setup.henshin.Duration() == 0.0);
		CHECK(parse("Step = 3, SuitOn\n").setup.henshin.Duration() == 3.0);
		CHECK(parse("Step = 3, SuitOn\nCamera = 0, cut, 0, 90, 90, 90\nCamera = 4, end\n").setup.henshin.Duration() == 4.0);
		CHECK(parse("Length = 5\nStep = 3, SuitOn\n").setup.henshin.Duration() == 5.0);
		CHECK(parse("Length = -1\n").warnings.size() == 1);
		CHECK(parse("CameraPath = b.json\n").setup.henshin.cameraPath == "b.json");
		CHECK(!ParseConfig("[Transform]\nInvulnerable = 0\n").config.transformInvulnerable);
		CHECK(ParseConfig("").config.transformInvulnerable);
	}

	TEST(TransformCameraConfig)
	{
		CHECK(ParseConfig("").config.transformCamera);
		CHECK(!ParseConfig("[Transform]\nCamera = 0\n").config.transformCamera);
		CHECK(ParseConfig("[Transform]\nNope = 0\n").warnings.size() == 1);
	}

	TEST(TransformKeyConfig)
	{
		CHECK(ParseConfig("").config.input.transform == KeyList{ *keys::Parse("PadDPadUp") });
		CHECK(ParseConfig("[Input]\nTransform = none\n").config.input.transform.empty());
	}
}

int main()
{
	log::SetLevel(log::Level::kOff);  // keep test output to failures only

	for (const auto& test : Tests()) {
		const int before = g_failures;
		test.fn();
		std::printf("%s %s\n", g_failures == before ? "[ ok ]" : "[FAIL]", test.name);
	}
	std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
