#ifndef PEDAL_FIRMWARE_I2S_BACKEND_HPP
#define PEDAL_FIRMWARE_I2S_BACKEND_HPP

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "Shared.hpp"
#include "pedal/Controls.hpp"
#include "pedal/Convert.hpp"
#include "rp2040/board/Pico.hpp"
#include "rp2040/hal/Adc.hpp"
#include "rp2040/hal/Gpio.hpp"
#include "rp2040/hal/I2s.hpp"
#include "rp2040/hal/Resets.hpp"
#include "rp2040/regs/types/Resets.hpp"

namespace pedal::firmware {

// An external codec as I2S slave, 48 kHz, 32-bit slots (64 bit clocks per frame, which converters such as the PCM1808
// need): BCLK GP2, LRCLK GP3, data to the codec GP20, data from it GP21, master clock (256 fs) GP22. The guitar is the
// left input and both outputs carry the result. The knobs stay on the built-in ADC, GP27 and GP28.
class I2sBackend {
 public:
  using Audio = rp2040::board::pico::I2s0;
  using MasterClock = rp2040::board::pico::I2s0MasterClock;
  static constexpr auto kPins =
      std::array{Audio::kPins[0], Audio::kPins[1], Audio::kPins[2], Audio::kPins[3], MasterClock::kPins[0], 27u, 28u};
  static constexpr auto kSampleRate = std::uint32_t{48'000u};
  static constexpr auto kName = std::string_view{"I2S codec"};

  // --- Core 0 ---
  void init() noexcept {
    rp2040::hal::Resets{}.reset_unreset_block_blocking<rp2040::hal::ResetBlock::Adc>();
    rp2040::hal::Resets{}.reset_unreset_block_blocking<rp2040::hal::ResetBlock::Dma>();
    rp2040::hal::Resets{}.reset_unreset_block_blocking<rp2040::hal::ResetBlock::Pio0>();
    adc_.enable();
    adc_.init_analog_pin(knob_a_);
    adc_.init_analog_pin(knob_b_);
  }
  void read_knobs(PanelInputs& inputs) noexcept {
    inputs.knob_a = adc_.read_input(rp2040::hal::AdcInput::Ch1);
    inputs.knob_b = adc_.read_input(rp2040::hal::AdcInput::Ch2);
  }

  // --- Core 1 ---
  bool start() noexcept {
    constexpr auto kConfig = rp2040::hal::I2sConfig{.sample_rate = kSampleRate, .bits = 24u};
    if (!clock_.start(kConfig).has_value() || !audio_.init(kConfig).has_value()) {
      return false;
    }
    audio_.start(buffers_);
    return true;
  }

  // The DMA interrupt stays disabled in the NVIC: this core has nothing else to do, so it asks.
  bool poll() noexcept {
    (void)audio_.handle_irq();
    half_ = audio_.take();
    return half_.has_value();
  }

  void read(std::span<Sample, kFrames> samples) noexcept {
    for (auto i = std::size_t{0u}; i < kFrames; ++i) {
      samples[i] = blocker_.process(from_i2s(half_->in[2u * i]));
    }
  }

  void write(std::span<const Sample, kFrames> samples) noexcept {
    for (auto i = std::size_t{0u}; i < kFrames; ++i) {
      const auto word = to_i2s(samples[i]);
      half_->out[2u * i] = word;
      half_->out[2u * i + 1u] = word;
    }
    audio_.release();
  }

  [[nodiscard]] std::uint32_t missed_blocks() const noexcept { return audio_.missed_blocks(); }

 private:
  static inline constinit rp2040::hal::I2sBuffers<2u * kFrames> buffers_{};

  Audio audio_{};
  MasterClock clock_{};
  std::optional<rp2040::hal::I2sHalf> half_{};
  DcBlocker blocker_{};
  rp2040::hal::Adc<rp2040::HwAtomicOps> adc_{};
  rp2040::hal::GpioPin<27> knob_a_{};
  rp2040::hal::GpioPin<28> knob_b_{};
};

}  // namespace pedal::firmware

#endif
