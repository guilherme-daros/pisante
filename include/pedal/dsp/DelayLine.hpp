#ifndef PEDAL_DSP_DELAY_LINE_HPP
#define PEDAL_DSP_DELAY_LINE_HPP

#include <cstdint>
#include <span>

#include "pedal/dsp/Fixed.hpp"

namespace pedal {

// A circular buffer read at a fractional distance behind the newest sample. The memory is the caller's (it is most of
// the RAM) and is never cleared: what has not been written since reset() reads as silence, so reset() is instant.
// Recording fades in over the first kFadeIn samples after it: the copy would otherwise start with a click.
class DelayLine {
 public:
  static constexpr std::uint32_t kFadeIn = 512u;

  constexpr explicit DelayLine(std::span<Sample> memory) noexcept : memory_(memory) {}

  constexpr void reset() noexcept {
    head_ = 0u;
    filled_ = 0u;
    fade_ = 0u;
  }

  constexpr void push(Sample x) noexcept {
    head_ = head_ + 1u == size() ? 0u : head_ + 1u;
    if (fade_ < kFadeIn) {
      x = static_cast<Sample>(x * static_cast<std::int32_t>(fade_++) / static_cast<std::int32_t>(kFadeIn));
    }
    memory_[head_] = x;
    filled_ += filled_ < size() ? 1u : 0u;
  }

  // `delay_q8` is in 1/256 samples; 0 is the newest sample. Must not exceed max_delay_q8().
  [[nodiscard]] constexpr std::int32_t read(std::uint32_t delay_q8) const noexcept {
    const auto whole = delay_q8 >> 8u;
    const auto fraction = static_cast<std::int32_t>(delay_q8 & 0xffu);
    const auto near = at(whole);
    return near + (((at(whole + 1u) - near) * fraction) >> 8);
  }

  [[nodiscard]] constexpr std::uint32_t max_delay_q8() const noexcept { return (size() - 2u) << 8u; }

 private:
  [[nodiscard]] constexpr std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(memory_.size()); }

  [[nodiscard]] constexpr std::int32_t at(std::uint32_t age) const noexcept {
    if (age >= filled_) {
      return 0;
    }
    return memory_[head_ >= age ? head_ - age : head_ + size() - age];
  }

  std::span<Sample> memory_;
  std::uint32_t head_ = 0u;
  std::uint32_t filled_ = 0u;
  std::uint32_t fade_ = 0u;
};

}  // namespace pedal

#endif
