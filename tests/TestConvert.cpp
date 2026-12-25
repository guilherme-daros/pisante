#include <gtest/gtest.h>

#include <cstdint>

#include "pedal/Convert.hpp"

TEST(Convert, AdcPairSpansTheSampleRange) {
  EXPECT_EQ(pedal::from_adc_pair(2'048u, 2'048u), 0);
  EXPECT_EQ(pedal::from_adc_pair(0u, 0u), -32'768);
  EXPECT_EQ(pedal::from_adc_pair(4'095u, 4'095u), 32'752);
}

TEST(Convert, DcBlockerRemovesTheBias) {
  auto blocker = pedal::DcBlocker{};
  auto y = pedal::Sample{0};
  for (auto i = 0; i < 50'000; ++i) {
    y = blocker.process(5'000);
  }
  EXPECT_NEAR(y, 0, 1);
}

TEST(Convert, QuantizerStaysInRangeAndKeepsTheAverage) {
  auto quantizer = pedal::PwmQuantizer<2'500>{};
  for (const auto x : {-32'768, -12'345, 0, 7, 32'767}) {
    auto sum = std::uint64_t{0u};
    for (auto i = 0; i < 65'536; ++i) {
      const auto level = quantizer.process(static_cast<pedal::Sample>(x));
      ASSERT_LE(level, 2'500u);
      sum += level;
    }
    // One LSB is 0.04 of a step; without noise shaping the error would be up to a whole one.
    EXPECT_NEAR(static_cast<double>(sum) / 65'536.0, (x + 32'768) * 2'500.0 / 65'536.0, 0.001);
  }
}

TEST(Convert, I2sWordsCarryTheSampleOnTop) {
  EXPECT_EQ(pedal::to_i2s(-1), 0xffff'0000u);
  EXPECT_EQ(pedal::from_i2s(0x8000'1234u), -32'768);
  EXPECT_EQ(pedal::from_i2s(pedal::to_i2s(12'345)), 12'345);
}
