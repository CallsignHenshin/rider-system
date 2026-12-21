// Minimal dependency-free test runner for the engine-free core.
#include "anim/AnimPlayer.h"
#include "anim/AnimReplacer.h"
#include "core/BytePattern.h"
#include "core/Config.h"
#include "core/EventBus.h"
#include "core/Keys.h"
#include "core/LayerRegistry.h"
#include "core/Log.h"
#include "input/InputLayer.h"

#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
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
			"[AnimReplacer]\n"
			"Backend = idle\n"
			"IdleTemplate = SomeIdle\n");
		CHECK(result.warnings.empty());
		CHECK(result.config.anim.backend == AnimBackendKind::kDynamicIdle);
		CHECK(result.config.anim.idleTemplate == "SomeIdle");
		CHECK(result.config.logLevel == log::Level::kDebug);
		CHECK(!result.config.IsEnabled(LayerId::kCombo));
		CHECK(!result.config.IsEnabled(LayerId::kParkour));
		CHECK(result.config.IsEnabled(LayerId::kInput));
		CHECK((result.config.input.attack == KeyList{ 0x100, keys::kGamepadRightShoulder }));
		CHECK(result.config.input.powerAttack.empty());
		CHECK(result.config.input.powerAttackHoldMs == 450.0f);
		CHECK(result.config.input.triggerThreshold == 0.7f);
		CHECK(result.config.input.logRawInput);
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

	struct InputFixture
	{
		EventBus bus;
		std::vector<ActionEvent> events;
		std::vector<input::BlockEvent> blocks;
		input::InputLayer layer;

		explicit InputFixture(InputConfig a_cfg = {}) :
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

		explicit FakeBackend(std::vector<std::string>& a_calls) :
			calls(&a_calls)
		{}

		std::string_view Name() const noexcept override { return "fake"; }
		bool Play(const anim::PlayRequest& a_request) override
		{
			calls->push_back("play " + a_request.clip);
			return accept;
		}
		void Stop() override { calls->push_back("stop"); }
	};

	TEST(AnimPlayerPlaysAndStopsHeldClips)
	{
		const auto rules = anim::ParseAnimRules(R"(
[Jab]
Slot = LightAttack
Clip = jab.hkx
[Guard]
Slot = Block
Clip = guard.hkx
)", "test.ini").rules;

		EventBus bus;
		std::vector<std::string> calls;
		auto backend = std::make_unique<FakeBackend>(calls);
		auto* fake = backend.get();
		anim::AnimReplacer replacer(rules, bus, {});
		anim::AnimPlayer player(std::move(backend), bus);
		input::InputLayer layer({}, bus);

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

		// A backend that refuses: nothing counts as playing, vanilla takes over.
		fake->accept = false;
		layer.OnButton(LMB, true, 4.00);
		layer.OnButton(LMB, false, 4.10);
		CHECK(!player.Playing());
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
				ctx.weapon = WeaponClass::kUnarmed;
				ctx.direction = Direction::kBack;  // must be overwritten by the event's direction
				return ctx;
			});

			input::InputLayer layer({}, bus);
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
