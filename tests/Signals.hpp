#ifndef PEDAL_TESTS_SIGNALS_HPP
#define PEDAL_TESTS_SIGNALS_HPP

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "pedal/dsp/Fixed.hpp"

namespace signals {

inline constexpr std::uint32_t kRate = 50'000u;

inline std::vector<pedal::Sample> sine(double hz, double amplitude, std::size_t count) {
  auto out = std::vector<pedal::Sample>(count);
  for (auto i = std::size_t{0u}; i < count; ++i) {
    out[i] = static_cast<pedal::Sample>(
        std::lround(amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate)));
  }
  return out;
}

// Full-scale square wave and extremes: what overflows first.
inline std::vector<pedal::Sample> harsh(std::size_t count) {
  auto out = std::vector<pedal::Sample>(count);
  for (auto i = std::size_t{0u}; i < count; ++i) {
    out[i] = (i / 37u) % 2u == 0u ? pedal::Sample{32'767} : pedal::Sample{-32'768};
  }
  return out;
}

template <typename Range>
double rms(const Range& samples) {
  auto sum = 0.0;
  for (const auto x : samples) {
    sum += static_cast<double>(x) * x;
  }
  return std::sqrt(sum / static_cast<double>(samples.size()));
}

}  // namespace signals

#endif
