#ifndef PEDAL_DSP_FIXED_HPP
#define PEDAL_DSP_FIXED_HPP

#include <cstdint>

// Fixed-point helpers. The Cortex-M0+ multiplies 32 x 32 bits into 32 in one cycle, has no divide instruction and no
// floating point, so audio is Q15 (-32768..32767 is -1..1) in 32-bit variables and every product must fit in 32 bits.

namespace pedal {

using Sample = std::int16_t;

inline constexpr std::int32_t kOne = 32'768;        // 1.0 in Q15
inline constexpr std::uint32_t kKnobFull = 4'095u;  // knobs are 12 bits

[[nodiscard]] constexpr Sample saturate(std::int32_t x) noexcept {
  return static_cast<Sample>(x > 32'767 ? 32'767 : (x < -32'768 ? -32'768 : x));
}

// |x| <= 65535 and 0 <= gain < 1, or |x| <= 32768 and gain <= 1.
[[nodiscard]] constexpr std::int32_t scale(std::int32_t x, std::int32_t gain_q15) noexcept {
  return (x * gain_q15) >> 15;
}

// Knob travel to Q15: straight, and squared for volumes, times and rates, which the ear judges by ratio.
[[nodiscard]] constexpr std::int32_t knob_linear(std::uint32_t knob) noexcept {
  return static_cast<std::int32_t>(knob * 8u + (knob >> 9u));
}
[[nodiscard]] constexpr std::int32_t knob_squared(std::uint32_t knob) noexcept {
  const auto x = knob_linear(knob);
  return (x * x) >> 15;
}

// First-order low-pass. `Shift` extra bits of state keep it accurate at low cut-offs; `coefficient` is a fraction of
// 2^Shift, about 2 pi fc / fs. The step is at most 2^17 * coefficient, which must stay below 2^31.
template <unsigned Shift>
class LowPass {
 public:
  constexpr explicit LowPass(std::int32_t coefficient) noexcept : coefficient_(coefficient) {}

  constexpr std::int32_t process(std::int32_t x) noexcept {
    state_ += (x - (state_ >> Shift)) * coefficient_;
    return state_ >> Shift;
  }
  constexpr void reset() noexcept { state_ = 0; }

 private:
  std::int32_t coefficient_;
  std::int32_t state_ = 0;
};

// Low-frequency oscillator: a 32-bit phase, one turn per cycle.
class Lfo {
 public:
  constexpr void set_increment(std::uint32_t increment) noexcept { increment_ = increment; }
  constexpr void reset() noexcept { phase_ = 0u; }

  // The next value, 0..32767, on a smooth curve close to a raised sine (3t^2 - 2t^3 over a triangle). Starts at 0.
  constexpr std::int32_t next() noexcept {
    phase_ += increment_;
    const auto ramp = phase_ >> 16u;
    const auto t = ramp < 32'768u ? ramp : 65'535u - ramp;
    const auto squared = (t * t) >> 15u;
    return static_cast<std::int32_t>((squared * (3u * 32'768u - 2u * t)) >> 15u);
  }

 private:
  std::uint32_t phase_ = 0u;
  std::uint32_t increment_ = 0u;
};

// The Lfo increment for `rate_q8` / 256 Hz. `per_q8_hz` comes from lfo_unit(), worked out once per sample rate.
[[nodiscard]] constexpr std::uint32_t lfo_unit(std::uint32_t sample_rate) noexcept {
  return static_cast<std::uint32_t>((std::uint64_t{1u} << 24u) / sample_rate);
}

}  // namespace pedal

#endif
