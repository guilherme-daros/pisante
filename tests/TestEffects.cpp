#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "Signals.hpp"
#include "pedal/dsp/Effects.hpp"

namespace {

using pedal::Sample;
using signals::kRate;

std::vector<Sample> run(auto& effect, std::span<const Sample> in) {
  auto out = std::vector<Sample>{};
  for (const auto x : in) {
    out.push_back(effect.process(x));
  }
  return out;
}

// Gets past the fade-in of a freshly reset delay line.
void warm_up(auto& effect) { (void)run(effect, std::vector<Sample>(pedal::DelayLine::kFadeIn)); }

// Every knob corner with the worst input; the undefined-behaviour sanitizer is what fails this.
void survives_extremes(auto& effect) {
  const auto in = signals::harsh(20'000);
  for (const auto a : {0u, 2'048u, 4'095u}) {
    for (const auto b : {0u, 2'048u, 4'095u}) {
      effect.set(a, b);
      (void)run(effect, in);
    }
  }
}

}  // namespace

TEST(Knobs, CoverTheWholeRange) {
  EXPECT_EQ(pedal::knob_linear(0u), 0);
  EXPECT_EQ(pedal::knob_linear(4'095u), 32'767);
  EXPECT_EQ(pedal::knob_squared(0u), 0);
  EXPECT_GE(pedal::knob_squared(4'095u), 32'760);
}

TEST(Lfo, SweepsBetweenZeroAndOneAtItsRate) {
  auto lfo = pedal::Lfo{};
  lfo.set_increment(2u * 256u * pedal::lfo_unit(kRate));  // 2 Hz
  auto low = 40'000;
  auto high = -1;
  auto turns = 0;
  auto above = false;
  for (auto i = 0u; i < kRate; ++i) {
    const auto x = lfo.next();
    low = std::min(low, x);
    high = std::max(high, x);
    turns += (x > 16'384 && !above) ? 1 : 0;
    above = x > 16'384;
  }
  EXPECT_LE(low, 2);
  EXPECT_GE(high, 32'760);
  EXPECT_LE(high, 32'768);
  EXPECT_EQ(turns, 2);
}

TEST(DelayLine, ReadsBetweenSamplesAndSilenceBeforeTheFirst) {
  auto memory = std::vector<Sample>(8, Sample{999});  // left over from earlier
  auto line = pedal::DelayLine{memory};
  line.push(100);
  EXPECT_EQ(line.read(0u), 0);         // fading in
  EXPECT_EQ(line.read(5u * 256u), 0);  // not the 999
  for (auto i = 0u; i < pedal::DelayLine::kFadeIn; ++i) {
    line.push(0);
  }
  line.push(100);
  line.push(200);
  EXPECT_EQ(line.read(0u), 200);
  EXPECT_EQ(line.read(128u), 150);
  EXPECT_EQ(line.read(256u), 100);
  EXPECT_EQ(line.read(2u * 256u), 0);
  for (auto i = 0; i < 20; ++i) {
    line.push(static_cast<Sample>(i));
  }
  EXPECT_EQ(line.read(line.max_delay_q8()), 13);  // six behind 19
  line.reset();
  EXPECT_EQ(line.read(0u), 0);
}

TEST(Distortion, DriveFlattensTheWaveAndLevelSetsTheVolume) {
  const auto in = signals::sine(200.0, 3'000.0, 10'000);
  auto effect = pedal::Distortion{};
  effect.set(0u, 4'095u);
  const auto clean = run(effect, in);
  effect.reset();
  effect.set(4'095u, 4'095u);
  const auto driven = run(effect, in);
  // Crest factor: a sine has 1.41, a square wave 1.
  const auto crest = [](const auto& x) { return *std::max_element(x.begin(), x.end()) / signals::rms(x); };
  EXPECT_NEAR(crest(clean), 1.41, 0.05);
  EXPECT_LT(crest(driven), 1.15);
  EXPECT_GT(signals::rms(driven), 5.0 * signals::rms(clean));

  effect.set(4'095u, 0u);
  EXPECT_LE(signals::rms(run(effect, in)), 1.0);
  survives_extremes(effect);
}

TEST(Delay, RepeatsAfterTheSetTimeAndFadesWithFeedback) {
  auto memory = std::vector<Sample>(20'000);
  auto effect = pedal::Delay{memory, kRate};
  effect.set(0u, 2'048u);  // 20 ms, about half
  effect.reset();
  warm_up(effect);
  auto in = std::vector<Sample>(4'000);
  std::fill_n(in.begin(), 100, Sample{10'000});  // a 2 ms burst
  const auto out = run(effect, in);
  EXPECT_EQ(out[50], 10'000);
  EXPECT_EQ(out[500], 0);
  EXPECT_NEAR(out[1'051], 7'000, 10);           // 1000 samples later, at the 0.7 mix
  EXPECT_NEAR(out[2'090], 0.475 * 7'000, 150);  // and again, by the feedback
  EXPECT_NEAR(out[1'500], 0, 2);
}

TEST(Delay, LongestTimeFitsTheMemory) {
  auto memory = std::vector<Sample>(96'000);
  auto effect = pedal::Delay{memory, kRate};
  effect.set(4'095u, 0u);
  effect.reset();
  EXPECT_GT(effect.delay_q8(), 95'000u * 256u);
  EXPECT_LE(effect.delay_q8(), 95'998u * 256u);
  survives_extremes(effect);
}

TEST(Delay, TimeGlidesToANewSettingWithoutAJump) {
  auto memory = std::vector<Sample>(20'000);
  auto effect = pedal::Delay{memory, kRate};
  effect.set(0u, 0u);
  effect.reset();
  const auto start = effect.delay_q8();
  effect.set(2'048u, 0u);
  auto previous = start;
  for (auto i = 0; i < 30'000; ++i) {
    (void)effect.process(0);
    ASSERT_LE(effect.delay_q8() - previous, 128u);
    previous = effect.delay_q8();
  }
  const auto arrived = effect.delay_q8();
  EXPECT_GT(arrived, start);
  (void)effect.process(0);
  EXPECT_EQ(effect.delay_q8(), arrived);
}

TEST(Delay, FullFeedbackStillDiesAway) {
  auto memory = std::vector<Sample>(20'000);
  auto effect = pedal::Delay{memory, kRate};
  effect.set(0u, 4'095u);
  effect.reset();
  (void)run(effect, signals::harsh(5'000));
  (void)run(effect, std::vector<Sample>(500'000));
  EXPECT_LE(signals::rms(run(effect, std::vector<Sample>(1'000))), 40.0);
}

TEST(Tremolo, DepthSetsHowFarTheVolumeDrops) {
  const auto in = signals::sine(1'000.0, 20'000.0, 50'000);  // two turns at 2 Hz and more
  auto effect = pedal::Tremolo{kRate};
  const auto quietest = [&](std::uint32_t depth) {
    effect.set(4'095u, depth);
    effect.reset();
    const auto out = run(effect, in);
    auto lowest = 1e9;
    for (auto i = std::size_t{0u}; i + 100u <= out.size(); i += 50u) {
      lowest = std::min(lowest, signals::rms(std::span{out}.subspan(i, 100u)));
    }
    return lowest;
  };
  EXPECT_NEAR(quietest(0u), 20'000.0 / 1.414, 50.0);
  EXPECT_NEAR(quietest(2'048u), 0.5 * 20'000.0 / 1.414, 100.0);
  EXPECT_LT(quietest(4'095u), 100.0);
  survives_extremes(effect);
}

TEST(Chorus, MixesInACopyWhoseDelayMoves) {
  auto memory = std::vector<Sample>(pedal::Chorus::memory_for(kRate));
  auto effect = pedal::Chorus{memory, kRate};
  auto click = std::vector<Sample>(2'000);
  click[0] = 20'000;
  effect.set(0u, 0u);
  effect.reset();
  warm_up(effect);
  const auto still = run(effect, click);
  EXPECT_NEAR(still[0], 14'142, 5);
  EXPECT_NEAR(still[600], 14'142, 5);  // 12 ms

  effect.set(0u, 4'095u);
  effect.reset();
  warm_up(effect);
  const auto swept = run(effect, click);
  const auto copy = std::max_element(swept.begin() + 1, swept.end()) - swept.begin();
  EXPECT_NEAR(static_cast<double>(copy), 350.0, 10.0);  // the slowest sweep is still 5 ms short of the centre
  survives_extremes(effect);
}
