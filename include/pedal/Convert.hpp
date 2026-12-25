#ifndef PEDAL_CONVERT_HPP
#define PEDAL_CONVERT_HPP

#include <cstdint>

#include "pedal/dsp/Fixed.hpp"

// Between samples and what the converters use.

namespace pedal {

// Two 12-bit conversions of the guitar input, added (which halves the noise power), to one sample around zero.
[[nodiscard]] constexpr Sample from_adc_pair(std::uint32_t first, std::uint32_t second) noexcept {
  return static_cast<Sample>((static_cast<std::int32_t>(first + second) - 4'096) * 8);
}

// Removes the input stage's mid-supply bias, whatever it really is: a high-pass at about 8 Hz.
class DcBlocker {
 public:
  constexpr Sample process(Sample x) noexcept { return saturate(x - bias_.process(x)); }

 private:
  LowPass<14> bias_{16};
};

// Sample to PWM compare level, 0..Steps. The part of the sample that the ~11-bit PWM cannot show is carried into the
// next one (first-order noise shaping), which moves the rounding noise up to where a guitar has little and the output
// filter cuts.
template <std::uint32_t Steps>
class PwmQuantizer {
  static_assert(Steps < 65'536u, "the product must fit in 32 bits");

 public:
  constexpr std::uint16_t process(Sample x) noexcept {
    const auto exact = static_cast<std::uint32_t>(x + 32'768) * Steps + error_;
    error_ = exact & 0xffffu;
    return static_cast<std::uint16_t>(exact >> 16u);
  }

 private:
  std::uint32_t error_ = 0u;
};

// 24-bit I2S slots carry the sample in the upper bits, so the same words work for 16-, 20- and 24-bit codecs.
[[nodiscard]] constexpr Sample from_i2s(std::uint32_t word) noexcept { return static_cast<Sample>(word >> 16u); }
[[nodiscard]] constexpr std::uint32_t to_i2s(Sample x) noexcept {
  return std::uint32_t{static_cast<std::uint16_t>(x)} << 16u;
}

}  // namespace pedal

#endif
