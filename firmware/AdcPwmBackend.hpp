#ifndef PEDAL_FIRMWARE_ADC_PWM_BACKEND_HPP
#define PEDAL_FIRMWARE_ADC_PWM_BACKEND_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "Shared.hpp"
#include "pedal/Controls.hpp"
#include "pedal/Convert.hpp"
#include "pedal/hw/AdcPwmStream.hpp"
#include "rp2040/hal/Resets.hpp"
#include "rp2040/hal/Timer.hpp"
#include "rp2040/regs/types/Resets.hpp"

namespace pedal::firmware {

// The first prototype: guitar on GP26, output on GP6 as PWM, knobs on GP27 and GP28.
class AdcPwmBackend {
 public:
  using Stream = hw::AdcPwmStream</*OutPin=*/6, kFrames>;
  static constexpr auto kPins = Stream::kPins;
  static constexpr auto kSampleRate = hw::kAdcPwmRate;
  static constexpr auto kName = std::string_view{"ADC in (GP26), PWM out (GP6)"};

  // --- Core 0 ---
  void init() noexcept {
    rp2040::hal::Resets{}.reset_unreset_block_blocking<rp2040::hal::ResetBlock::Adc>();
    rp2040::hal::Resets{}.reset_unreset_block_blocking<rp2040::hal::ResetBlock::Dma>();
    stream_.init();
  }
  // The stream converts the knobs along with the guitar.
  void read_knobs(PanelInputs& inputs) noexcept {
    const auto knobs = g_shared.knobs.load(std::memory_order_relaxed);
    inputs.knob_a = knobs & 0xffffu;
    inputs.knob_b = knobs >> 16u;
  }

  // --- Core 1 ---
  bool start() noexcept {
    // 0.25 s from 0 V to mid-supply, to charge the output capacitor quietly.
    const auto timer = rp2040::hal::Timer{};
    for (auto level = 0u; level <= hw::kPwmSteps / 2u; ++level) {
      stream_.set_idle_level(static_cast<std::uint16_t>(level));
      timer.busy_wait_us(200u);
    }
    stream_.start(buffers_);
    return true;
  }

  bool poll() noexcept {
    if (stream_.lost_step()) {
      missed_before_ += stream_.missed_blocks();
      stream_.start(buffers_);
      g_shared.restarts.store(++restarts_, std::memory_order_relaxed);
    }
    half_ = stream_.take();
    return half_.has_value();
  }

  void read(std::span<Sample, kFrames> samples) noexcept {
    auto knob_a = std::uint32_t{0u};
    auto knob_b = std::uint32_t{0u};
    for (auto i = std::size_t{0u}; i < kFrames; ++i) {
      const auto& frame = half_->in[i];
      samples[i] = blocker_.process(from_adc_pair(frame.guitar_first, frame.guitar_second));
      knob_a += frame.knob_a;
      knob_b += frame.knob_b;
    }
    g_shared.knobs.store((knob_a / kFrames) | ((knob_b / kFrames) << 16u), std::memory_order_relaxed);
  }

  void write(std::span<const Sample, kFrames> samples) noexcept {
    for (auto i = std::size_t{0u}; i < kFrames; ++i) {
      half_->out[i] = hw::both_channels(quantizer_.process(samples[i]));
    }
  }

  [[nodiscard]] std::uint32_t missed_blocks() const noexcept { return missed_before_ + stream_.missed_blocks(); }

 private:
  static inline constinit hw::AdcPwmBuffers<kFrames> buffers_{};

  Stream stream_{};
  std::optional<Stream::Half> half_{};
  DcBlocker blocker_{};
  PwmQuantizer<hw::kPwmSteps> quantizer_{};
  std::uint32_t missed_before_ = 0u;
  std::uint32_t restarts_ = 0u;
};

}  // namespace pedal::firmware

#endif
