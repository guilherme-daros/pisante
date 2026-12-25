#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

#include "Signals.hpp"
#include "pedal/Engine.hpp"

namespace {

using pedal::Controls;
using pedal::Program;
using pedal::Sample;

constexpr auto kBlock = std::size_t{64u};

struct EngineTest : testing::Test {
  std::vector<Sample> delay = std::vector<Sample>(96'000);
  std::vector<Sample> chorus = std::vector<Sample>(pedal::Chorus::memory_for(signals::kRate));
  pedal::Engine engine{delay, chorus, signals::kRate};

  std::vector<Sample> run(std::span<const Sample> in, const Controls& controls) {
    auto out = std::vector<Sample>(in.size());
    for (auto i = std::size_t{0u}; i < in.size(); i += kBlock) {
      const auto n = std::min(kBlock, in.size() - i);
      engine.process(in.subspan(i, n), std::span{out}.subspan(i, n), controls);
    }
    return out;
  }
};

int largest_step(std::span<const Sample> x) {
  auto largest = 0;
  for (auto i = std::size_t{1u}; i < x.size(); ++i) {
    largest = std::max(largest, std::abs(x[i] - x[i - 1u]));
  }
  return largest;
}

}  // namespace

TEST_F(EngineTest, BypassPassesTheInputUnchanged) {
  const auto in = signals::harsh(1'024);
  EXPECT_EQ(run(in, {.active = false}), in);
  EXPECT_TRUE(engine.is_dry());
}

TEST_F(EngineTest, SwitchingNeverClicks) {
  const auto in = signals::sine(100.0, 8'000.0, 6'400);
  const auto limit = 2 * largest_step(in) + 40;  // the fade itself adds at most 1/512 of the signal per sample
  auto all = std::vector<Sample>{};
  // 100 Hz for 6400 samples ends 12.8 cycles in, so carry the phase by using whole cycles: 6000 samples.
  const auto whole = std::span{in}.first(6'000);
  const auto play = [&](const Controls& controls) {
    const auto out = run(whole, controls);
    all.insert(all.end(), out.begin(), out.end());
  };
  play({.program = Program::Tremolo, .active = false});
  play({.program = Program::Tremolo, .active = true});
  play({.program = Program::Chorus, .active = true});
  play({.program = Program::Delay, .active = true, .knob_a = 0u, .knob_b = 0u});
  play({.program = Program::Delay, .active = false});
  EXPECT_LE(largest_step(all), limit);
}

TEST_F(EngineTest, ChangingProgramSwapsWhenDry) {
  const auto in = std::vector<Sample>(1'024, Sample{1'000});
  (void)run(in, {.program = Program::Tremolo, .active = true});
  EXPECT_EQ(engine.program(), Program::Tremolo);
  (void)run(std::span{in}.first(64), {.program = Program::Chorus, .active = true});
  EXPECT_EQ(engine.program(), Program::Tremolo);  // still fading out
  (void)run(in, {.program = Program::Chorus, .active = true});
  EXPECT_EQ(engine.program(), Program::Chorus);
}

TEST_F(EngineTest, NothingFromBeforeABypassIsHeardAfterIt) {
  const auto on = Controls{.program = Program::Delay, .active = true, .knob_a = 2'048u, .knob_b = 4'095u};
  auto off = on;
  off.active = false;
  (void)run(signals::harsh(50'000), on);
  const auto silence = std::vector<Sample>(60'032);
  (void)run(silence, off);
  const auto out = run(silence, on);
  EXPECT_EQ(std::count(out.begin(), out.end(), Sample{0}), static_cast<std::ptrdiff_t>(out.size()));
}
