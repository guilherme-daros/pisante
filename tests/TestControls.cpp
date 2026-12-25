#include <gtest/gtest.h>

#include <cstdint>

#include "pedal/Controls.hpp"

using pedal::Controls;
using pedal::Program;

TEST(Controls, PackIntoOneWordAndBack) {
  for (const auto program : {Program::Distortion, Program::Delay, Program::Tremolo, Program::Chorus}) {
    for (const auto active : {false, true}) {
      const auto controls = Controls{.program = program, .active = active, .knob_a = 4'095u, .knob_b = 1'234u};
      EXPECT_EQ(Controls::unpack(controls.pack()), controls);
    }
  }
}

TEST(Button, ReportsOnePressDespiteBounce) {
  auto button = pedal::Button{};
  auto presses = 0;
  auto now = std::uint64_t{0u};
  const auto hold = [&](bool closed, unsigned ms) {
    for (auto i = 0u; i < ms; ++i) {
      presses += button.pressed(closed, now += 1'000u) ? 1 : 0;
    }
  };
  hold(false, 20);
  for (auto i = 0; i < 5; ++i) {  // bouncing
    hold(true, 2);
    hold(false, 1);
  }
  EXPECT_EQ(presses, 0);
  hold(true, 100);
  EXPECT_EQ(presses, 1);
  hold(false, 2);  // bouncing on release
  hold(true, 2);
  hold(false, 100);
  EXPECT_EQ(presses, 1);
  hold(true, 10);
  EXPECT_EQ(presses, 2);
}

TEST(Button, IgnoresAGlitchAfterALongGap) {
  auto button = pedal::Button{};
  EXPECT_FALSE(button.pressed(true, 1'000'000u));  // the very first look
  EXPECT_FALSE(button.pressed(false, 1'001'000u));
  EXPECT_FALSE(button.pressed(true, 2'000'000u));
  EXPECT_FALSE(button.pressed(false, 2'001'000u));
}

TEST(BypassRelay, ClosesAtOnceAndOpensAfterTheFade) {
  auto relay = pedal::BypassRelay{};
  EXPECT_FALSE(relay.update(false, 1'000'000u));
  EXPECT_TRUE(relay.update(true, 1'001'000u));
  EXPECT_TRUE(relay.update(true, 5'000'000u));
  EXPECT_TRUE(relay.update(false, 5'001'000u));
  EXPECT_TRUE(relay.update(false, 5'015'000u));
  EXPECT_FALSE(relay.update(false, 5'020'000u));
}

TEST(ProgramKnob, KeepsASettingPerProgramUntilTurned) {
  auto knob = pedal::ProgramKnob{{100u, 200u, 300u, 400u}};
  const auto settle = [&](Program program, std::uint32_t raw) {
    for (auto i = 0; i < 200; ++i) {
      (void)knob.update(program, raw);
    }
    return knob.update(program, raw);
  };
  EXPECT_EQ(settle(Program::Distortion, 1'000u), 1'000u);  // live at power-up
  EXPECT_EQ(settle(Program::Chorus, 1'000u), 400u);
  EXPECT_EQ(settle(Program::Chorus, 1'020u), 400u);  // noise, not a turn
  EXPECT_EQ(settle(Program::Chorus, 4'095u), 4'095u);
  EXPECT_EQ(settle(Program::Distortion, 4'095u), 1'000u);  // not the chorus's maximum
}

TEST(Knob, HoldsStillThroughNoiseAndReachesBothEnds) {
  auto knob = pedal::Knob{};
  const auto rest = knob.update(2'000u);
  for (auto i = 0u; i < 500u; ++i) {
    EXPECT_EQ(knob.update(2'000u + (i * 7u) % 15u), rest);
  }
  for (auto i = 0; i < 200; ++i) {
    (void)knob.update(4'090u);
  }
  EXPECT_EQ(knob.update(4'090u), 4'095u);
  for (auto i = 0; i < 200; ++i) {
    (void)knob.update(6u);
  }
  EXPECT_EQ(knob.update(6u), 0u);
}

TEST(Panel, StartsBypassedAndFollowsTheSwitches) {
  auto panel = pedal::Panel{};
  auto now = std::uint64_t{0u};
  const auto hold = [&](const pedal::PanelInputs& in) {
    for (auto i = 0; i < 20; ++i) {
      (void)panel.update(in, now += 1'000u);
    }
  };
  hold({.knob_a = 1'000u});
  EXPECT_FALSE(panel.controls().active);
  EXPECT_EQ(panel.controls().knob_a, 1'000u);
  hold({.footswitch = true, .knob_a = 1'000u});
  EXPECT_TRUE(panel.controls().active);
  for (auto i = 0; i < 4; ++i) {
    EXPECT_EQ(static_cast<int>(panel.controls().program), i);
    hold({.program_button = true});
    hold({});
  }
  EXPECT_EQ(panel.controls().program, Program::Distortion);
  EXPECT_TRUE(panel.controls().active);
}

TEST(Led, FlashesTheProgramNumber) {
  const auto flashes = [](const Controls& controls) {
    auto count = 0;
    for (auto ms = 1u; ms <= 2'000u; ++ms) {
      count += pedal::led_on(ms, controls) != pedal::led_on(ms - 1u, controls) ? 1 : 0;
    }
    return count / 2;
  };
  EXPECT_EQ(flashes({.program = Program::Distortion}), 1);
  EXPECT_EQ(flashes({.program = Program::Chorus}), 4);
  EXPECT_EQ(flashes({.program = Program::Chorus, .active = true}), 4);
  EXPECT_FALSE(pedal::led_on(1'900u, {}));
  EXPECT_TRUE(pedal::led_on(1'900u, {.active = true}));
}
