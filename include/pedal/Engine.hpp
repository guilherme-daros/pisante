#ifndef PEDAL_ENGINE_HPP
#define PEDAL_ENGINE_HPP

#include <cstddef>
#include <cstdint>
#include <span>

#include "pedal/Controls.hpp"
#include "pedal/dsp/Effects.hpp"
#include "pedal/dsp/Fixed.hpp"

namespace pedal {

// Runs the selected effect and makes every switch silent. Bypassing fades to the dry signal over about 10 ms, and
// changing program fades out, swaps and fades back in. Bypassed, the samples come out exactly as they went in.
class Engine {
 public:
  constexpr Engine(std::span<Sample> delay_memory, std::span<Sample> chorus_memory, std::uint32_t sample_rate) noexcept
      : delay_(delay_memory, sample_rate), tremolo_(sample_rate), chorus_(chorus_memory, sample_rate) {}

  // `in` and `out` have the same size and may be the same memory.
  constexpr void process(std::span<const Sample> in, std::span<Sample> out, const Controls& controls) noexcept {
    const auto wanted = controls.active && controls.program == program_;
    if (wet_ == 0) {
      if (!controls.active) {
        copy(in, out);
        return;
      }
      // Silent at this point, and the only place an effect starts: nothing from an earlier use is heard.
      program_ = controls.program;
      with_effect([&](auto& effect) {
        effect.set(controls.knob_a, controls.knob_b);
        effect.reset();
      });
      run(in, out, kStep);
      return;
    }
    // While fading out to another program the knobs still belong to this one; leave them where they were.
    if (controls.program == program_) {
      with_effect([&](auto& effect) { effect.set(controls.knob_a, controls.knob_b); });
    }
    run(in, out, wanted ? kStep : -kStep);
  }

  [[nodiscard]] constexpr Program program() const noexcept { return program_; }
  [[nodiscard]] constexpr bool is_dry() const noexcept { return wet_ == 0; }

 private:
  static constexpr std::int32_t kStep = 64;  // 512 samples from one end to the other

  static constexpr void copy(std::span<const Sample> in, std::span<Sample> out) noexcept {
    for (auto i = std::size_t{0u}; i < in.size(); ++i) {
      out[i] = in[i];
    }
  }

  template <typename Fn>
  constexpr void with_effect(Fn&& fn) noexcept {
    switch (program_) {
      case Program::Distortion:
        return fn(distortion_);
      case Program::Delay:
        return fn(delay_);
      case Program::Tremolo:
        return fn(tremolo_);
      case Program::Chorus:
        return fn(chorus_);
    }
  }

  constexpr void run(std::span<const Sample> in, std::span<Sample> out, std::int32_t step) noexcept {
    with_effect([&](auto& effect) {
      for (auto i = std::size_t{0u}; i < in.size(); ++i) {
        const auto dry = in[i];
        const auto effected = effect.process(dry);
        wet_ += step;
        wet_ = wet_ > kOne ? kOne : (wet_ < 0 ? 0 : wet_);
        out[i] = wet_ == kOne ? effected : saturate(scale(dry, kOne - wet_) + scale(effected, wet_));
      }
    });
  }

  Distortion distortion_{};
  Delay delay_;
  Tremolo tremolo_;
  Chorus chorus_;
  Program program_ = Program::Distortion;
  std::int32_t wet_ = 0;  // 0 is dry, kOne fully the effect
};

}  // namespace pedal

#endif
