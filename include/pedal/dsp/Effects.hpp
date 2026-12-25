#ifndef PEDAL_DSP_EFFECTS_HPP
#define PEDAL_DSP_EFFECTS_HPP

#include <algorithm>
#include <cstdint>
#include <span>

#include "pedal/dsp/DelayLine.hpp"
#include "pedal/dsp/Fixed.hpp"

// The effects. Each has two knobs (0..4095), set once per block, and one sample in, one sample out.

namespace pedal {

// Knob A: drive (1x to 65x). Knob B: level, up to half of full scale: a driven signal is close to a square wave, far
// louder than a clean one with the same peak.
class Distortion {
 public:
  constexpr void set(std::uint32_t knob_a, std::uint32_t knob_b) noexcept {
    drive_q8_ = 256 + (knob_squared(knob_a) >> 1);
    level_ = knob_squared(knob_b) / 2;
  }
  constexpr void reset() noexcept { tone_.reset(); }

  constexpr Sample process(Sample in) noexcept {
    const auto x = std::int32_t{saturate((in * drive_q8_) >> 8)};
    // Soft clip, (3x - x^3) / 2: full scale in gives full scale out, with no corner on the way.
    const auto cubed = (((x * x) >> 15) * x) >> 15;
    const auto clipped = std::int32_t{saturate((3 * x - cubed) >> 1)};
    return saturate(scale(tone_.process(clipped), level_));
  }

 private:
  std::int32_t drive_q8_ = 256;
  std::int32_t level_ = 0;
  LowPass<12> tone_{2'000};  // about 5 kHz, as a guitar speaker rolls off the harshest harmonics
};

// Knob A: time (20 ms to all the memory holds). Knob B: feedback, up to 95%.
class Delay {
 public:
  constexpr Delay(std::span<Sample> memory, std::uint32_t sample_rate) noexcept
      : line_(memory), min_q8_(sample_rate / 50u * 256u), range_q8_(line_.max_delay_q8() - min_q8_) {}

  constexpr void set(std::uint32_t knob_a, std::uint32_t knob_b) noexcept {
    // range * squared / 2^15 with the range cut down first, so that the product fits.
    target_q8_ = min_q8_ + (range_q8_ >> 10u) * static_cast<std::uint32_t>(knob_squared(knob_a)) / 32u;
    feedback_ = scale(knob_linear(knob_b), 31'130);
  }
  constexpr void reset() noexcept {
    line_.reset();
    tone_.reset();
    delay_q8_ = target_q8_;
  }

  constexpr Sample process(Sample in) noexcept {
    glide();
    const auto echo = line_.read(delay_q8_);
    line_.push(saturate(in + scale(tone_.process(echo), feedback_)));
    return saturate(in + scale(echo, kWet));
  }

  [[nodiscard]] constexpr std::uint32_t delay_q8() const noexcept { return delay_q8_; }

 private:
  static constexpr std::int32_t kWet = 22'938;     // 0.7
  static constexpr std::int32_t kMaxStepQ8 = 128;  // half a sample per sample: an octave down or a fifth up

  // Moves the read position towards the knob, as a tape head would: a jump would click.
  constexpr void glide() noexcept {
    const auto distance = static_cast<std::int32_t>(target_q8_ - delay_q8_);
    if (distance != 0) {
      const auto step = std::clamp(distance >> 10, -kMaxStepQ8, kMaxStepQ8);
      delay_q8_ += static_cast<std::uint32_t>(step == 0 ? 1 : step);
    }
  }

  DelayLine line_;
  LowPass<12> tone_{2'000};  // each repeat a little darker, which also tames long feedback
  std::uint32_t min_q8_;
  std::uint32_t range_q8_;
  std::uint32_t target_q8_ = 0u;
  std::uint32_t delay_q8_ = 0u;
  std::int32_t feedback_ = 0;
};

// Knob A: rate (0.5 to 12 Hz). Knob B: depth.
class Tremolo {
 public:
  constexpr explicit Tremolo(std::uint32_t sample_rate) noexcept : unit_(lfo_unit(sample_rate)) {}

  constexpr void set(std::uint32_t knob_a, std::uint32_t knob_b) noexcept {
    lfo_.set_increment((128u + ((static_cast<std::uint32_t>(knob_squared(knob_a)) * 2'944u) >> 15u)) * unit_);
    depth_ = knob_linear(knob_b);
  }
  constexpr void reset() noexcept { lfo_.reset(); }

  constexpr Sample process(Sample in) noexcept { return saturate(scale(in, kOne - scale(lfo_.next(), depth_))); }

 private:
  std::uint32_t unit_;
  std::int32_t depth_ = 0;
  Lfo lfo_{};
};

// Knob A: rate (0.1 to 5 Hz). Knob B: depth, up to 5 ms each way around 12 ms.
class Chorus {
 public:
  static constexpr std::uint32_t memory_for(std::uint32_t sample_rate) noexcept { return sample_rate / 50u; }  // 20 ms

  constexpr Chorus(std::span<Sample> memory, std::uint32_t sample_rate) noexcept
      : line_(memory),
        unit_(lfo_unit(sample_rate)),
        centre_q8_(static_cast<std::int32_t>(sample_rate * 12u / 1'000u * 256u)),
        swing_(static_cast<std::int32_t>(sample_rate * 5u / 1'000u)) {}

  constexpr void set(std::uint32_t knob_a, std::uint32_t knob_b) noexcept {
    lfo_.set_increment((26u + ((static_cast<std::uint32_t>(knob_squared(knob_a)) * 1'254u) >> 15u)) * unit_);
    depth_q8_ = (swing_ * knob_linear(knob_b)) >> 7;  // swing in samples, times 256
  }
  constexpr void reset() noexcept {
    line_.reset();
    lfo_.reset();
    smooth_depth_q8_ = depth_q8_;
  }

  constexpr Sample process(Sample in) noexcept {
    line_.push(in);
    smooth_depth_q8_ += (depth_q8_ > smooth_depth_q8_) - (depth_q8_ < smooth_depth_q8_);
    // smooth_depth is below 2^17, so half the LFO's bits are dropped to keep the product in range.
    const auto sweep = (lfo_.next() - 16'384) >> 1;  // +-2^13
    const auto delay = centre_q8_ + ((smooth_depth_q8_ * sweep) >> 13);
    return saturate(scale(in, kMix) + scale(line_.read(static_cast<std::uint32_t>(delay)), kMix));
  }

 private:
  static constexpr std::int32_t kMix = 23'170;  // 0.707 of each

  DelayLine line_;
  std::uint32_t unit_;
  std::int32_t centre_q8_;
  std::int32_t swing_;
  std::int32_t depth_q8_ = 0;
  std::int32_t smooth_depth_q8_ = 0;
  Lfo lfo_{};
};

}  // namespace pedal

#endif
