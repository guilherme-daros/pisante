#ifndef PEDAL_HW_ADC_PWM_STREAM_HPP
#define PEDAL_HW_ADC_PWM_STREAM_HPP

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

#include "rp2040/AtomicOps.hpp"
#include "rp2040/hal/Adc.hpp"
#include "rp2040/hal/Dma.hpp"
#include "rp2040/hal/Gpio.hpp"
#include "rp2040/hal/Pwm.hpp"

// Audio in through the ADC and out through a PWM pin, by DMA alone, at exactly 50 kHz.
//
// Why 50 kHz: the ADC runs from the 48 MHz USB PLL and the PWM from the 125 MHz system PLL. Both come from one crystal,
// so two rates that divide exactly never drift apart: 125 MHz / 2500 and 48 MHz / 960 are both 50 kHz. At 44.1 or
// 48 kHz one of them would have to be rounded, and a block would be lost or repeated every so often.
//
// Input: the ADC goes round GP26 (guitar), GP27, GP28 (knobs) and the temperature sensor at 400 ksps, so one 20 us
// frame is eight conversions with the guitar in it twice, evenly spaced. The temperature sensor is there to make the
// frame a power of two, which the DMA's address wrapping needs, and it rests the input before the guitar's turn.
//
// Each direction goes round two buffers with two chained DMA channels, each wrapping on its own buffer. A late program
// therefore repeats old audio but never writes elsewhere. Nothing uses an interrupt: call take() in a loop.

namespace pedal::hw {

inline constexpr std::uint32_t kAdcPwmRate = 50'000u;
inline constexpr std::uint32_t kAdcPerFrame = 8u;
inline constexpr std::uint32_t kPwmSteps = 125'000'000u / kAdcPwmRate;  // 2500 levels, about 11.3 bits
inline constexpr std::uint8_t kAdcInputs = 0b1'0111u;

static_assert(125'000'000u % kAdcPwmRate == 0u);
static_assert(rp2040::hal::kAdcClockHz % (kAdcPwmRate * kAdcPerFrame) == 0u);
static_assert(rp2040::hal::adc_divider_for_rate(kAdcPwmRate * kAdcPerFrame).frac == 0u);

// One 32-bit word for the compare register, which holds both pins of the slice.
[[nodiscard]] constexpr std::uint32_t both_channels(std::uint16_t level) noexcept {
  return (std::uint32_t{level} << 16u) | level;
}

// One frame as the DMA stores it.
struct AdcFrame {
  std::uint16_t guitar_first, knob_a, knob_b, temperature;
  std::uint16_t guitar_second, knob_a_again, knob_b_again, temperature_again;
};
static_assert(sizeof(AdcFrame) == kAdcPerFrame * 2u);

template <typename T, std::size_t Count>
struct alignas(sizeof(T) * Count) DmaBlock {
  static_assert(std::has_single_bit(sizeof(T) * Count), "the DMA address wraps on powers of two");
  std::array<T, Count> items{};
};

template <std::size_t Frames>
struct AdcPwmBuffers {
  std::array<DmaBlock<AdcFrame, Frames>, 2> rx{};
  std::array<DmaBlock<std::uint32_t, Frames>, 2> tx{};
};

// `out` takes PWM levels, 0..kPwmSteps, through both_channels().
template <std::size_t Frames>
struct AdcPwmHalf {
  std::span<const AdcFrame, Frames> in;
  std::span<std::uint32_t, Frames> out;
};

// Uses DMA channels FirstDma..FirstDma+3. The other pin of OutPin's PWM slice carries the same signal if it is muxed.
template <unsigned OutPin, std::size_t Frames, unsigned FirstDma = 0u, typename AtomicOps = rp2040::HwAtomicOps>
class AdcPwmStream {
  template <unsigned Offset>
  using Channel = rp2040::hal::DmaChannel<FirstDma + Offset, AtomicOps>;
  using Output = rp2040::hal::PwmOutput<OutPin, AtomicOps>;

 public:
  static constexpr auto kPins = std::array{OutPin, 26u, 27u, 28u};  // for PinPlan.hpp
  using Half = AdcPwmHalf<Frames>;

  AdcPwmStream() noexcept
    requires std::is_same_v<AtomicOps, rp2040::HwAtomicOps>
  = default;

  AdcPwmStream(rp2040::regs::svd::Adc<AtomicOps>& adc, rp2040::regs::svd::Dma<AtomicOps>& dma,
               rp2040::regs::svd::Pwm<AtomicOps>& pwm, rp2040::regs::svd::IoBank0<AtomicOps>& io,
               rp2040::regs::svd::PadsBank0<AtomicOps>& pads, rp2040::regs::svd::Sio<AtomicOps>& sio) noexcept
      : adc_(adc),
        rx0_(dma),
        rx1_(dma),
        tx0_(dma),
        tx1_(dma),
        output_(io, pads, sio, pwm),
        guitar_(io, pads, sio),
        knob_a_(io, pads, sio),
        knob_b_(io, pads, sio) {}

  ~AdcPwmStream() noexcept { stop(); }
  AdcPwmStream(const AdcPwmStream&) = delete;
  AdcPwmStream& operator=(const AdcPwmStream&) = delete;

  // Pins and converters; the ADC, DMA and PWM blocks must be out of reset. The output starts at 0 V: raise it with
  // set_idle_level() a step at a time, or the coupling capacitor passes the jump to mid-supply on as a thump.
  void init() noexcept {
    adc_.enable().set_temp_sensor_enabled(true);
    adc_.init_analog_pin(guitar_);
    adc_.init_analog_pin(knob_a_);
    adc_.init_analog_pin(knob_b_);
    output_.init({.wrap = static_cast<std::uint16_t>(kPwmSteps - 1u)});
  }

  void set_idle_level(std::uint16_t level) noexcept { output_.set_level(level); }

  // Starts streaming; mid-level goes out until the first blocks are written. `buffers` must outlive the stream.
  void start(AdcPwmBuffers<Frames>& buffers) noexcept {
    stop();
    buffers_ = &buffers;
    for (auto& block : buffers.tx) {
      block.items.fill(both_channels(kPwmSteps / 2u));
    }
    missed_ = 0u;

    adc_.fifo_drain();
    adc_.select_input(rp2040::hal::AdcInput::Ch0).set_round_robin(kAdcInputs);
    adc_.set_clkdiv(rp2040::hal::adc_divider_for_rate(kAdcPwmRate * kAdcPerFrame));
    adc_.enable_fifo();
    output_.set_enabled(false);

    arm_rx(rx0_, rx1_, buffers.rx[0]);
    arm_rx(rx1_, rx0_, buffers.rx[1]);
    arm_tx(tx0_, tx1_, buffers.tx[0]);
    arm_tx(tx1_, tx0_, buffers.tx[1]);
    rx0_.clear_irq();
    rx1_.clear_irq();
    // Only to have the completion flags; the interrupt itself stays disabled in the NVIC.
    rx0_.set_irq_enabled(true);
    rx1_.set_irq_enabled(true);
    rx0_.trigger();
    tx0_.trigger();

    // Together, so both directions change buffers at the same time (the ADC's divider may add one conversion, 2.5 us).
    using Counter = typename rp2040::regs::svd::Pwm<AtomicOps>::Slice::Ctr;
    output_.slice().slice().ctr.write(Counter::Value::value(0u));
    output_.set_enabled(true);
    adc_.run_free_running(true);
    running_ = true;
  }

  // Leaves the PWM running at its last level.
  void stop() noexcept {
    if (!running_) {
      return;
    }
    running_ = false;
    adc_.run_free_running(false);
    rx0_.set_irq_enabled(false);
    rx1_.set_irq_enabled(false);
    // All off before any is aborted, or one of a pair can restart the other.
    rx0_.disable();
    rx1_.disable();
    tx0_.disable();
    tx1_.disable();
    rx0_.abort();
    rx1_.abort();
    tx0_.abort();
    tx1_.abort();
    rx0_.clear_irq();
    rx1_.clear_irq();
  }

  // The half that has just finished, once: `in` has arrived and `out` is to be refilled, within one block time.
  [[nodiscard]] std::optional<Half> take() noexcept {
    const auto done0 = running_ && rx0_.irq_pending();
    const auto done1 = running_ && rx1_.irq_pending();
    rp2040::hal::dma_detail::compiler_barrier();  // the buffers are read after the flags
    if (!done0 && !done1) {
      return std::nullopt;
    }
    auto half = done1 ? 1u : 0u;
    if (done0 && done1) {  // a whole block went by; the usable one is the one not being filled now
      half = rx0_.is_busy() ? 1u : 0u;
      ++missed_;
    }
    if (done0) {
      rx0_.clear_irq();
    }
    if (done1) {
      rx1_.clear_irq();
    }
    return Half{.in = std::span<const AdcFrame, Frames>{buffers_->rx[half].items},
                .out = std::span<std::uint32_t, Frames>{buffers_->tx[half].items}};
  }

  [[nodiscard]] std::uint32_t missed_blocks() const noexcept { return missed_; }

  // True if a conversion was lost. Every later one is then in the wrong place in its frame: start() again.
  [[nodiscard]] bool lost_step() const noexcept { return adc_.fifo_overflowed(); }

 private:
  void arm_rx(auto& channel, const auto& next, DmaBlock<AdcFrame, Frames>& block) noexcept {
    auto cfg = rp2040::hal::DmaConfig{};
    cfg.data_size = rp2040::hal::DmaDataSize::SizeHalfword;
    cfg.incr_read = false;
    cfg.dreq = rp2040::hal::DmaDreq::Adc;
    cfg.chain_to = next.kChannel;
    cfg.high_priority = true;
    cfg.ring_bits = static_cast<unsigned>(std::countr_zero(sizeof(block)));
    cfg.ring_write = true;
    channel.set_read_addr(adc_.fifo_data_addr());
    channel.set_write_addr(reinterpret_cast<std::uintptr_t>(&block));
    channel.set_transfer_count(Frames * kAdcPerFrame);
    channel.clear_dreq_counter();
    channel.configure(cfg);
  }

  void arm_tx(auto& channel, const auto& next, DmaBlock<std::uint32_t, Frames>& block) noexcept {
    auto cfg = rp2040::hal::DmaConfig{};
    cfg.incr_write = false;
    cfg.dreq =
        static_cast<rp2040::hal::DmaDreq>(static_cast<unsigned>(rp2040::hal::DmaDreq::PwmWrap0) + Output::kSlice);
    cfg.chain_to = next.kChannel;
    cfg.high_priority = true;
    cfg.ring_bits = static_cast<unsigned>(std::countr_zero(sizeof(block)));
    channel.set_read_addr(reinterpret_cast<std::uintptr_t>(&block));
    channel.set_write_addr(reinterpret_cast<std::uintptr_t>(&output_.slice().slice().cc));
    channel.set_transfer_count(Frames);
    channel.clear_dreq_counter();
    channel.configure(cfg);
  }

  rp2040::hal::Adc<AtomicOps> adc_{};
  Channel<0> rx0_{};
  Channel<1> rx1_{};
  Channel<2> tx0_{};
  Channel<3> tx1_{};
  Output output_{};
  rp2040::hal::GpioPin<26, AtomicOps> guitar_{};
  rp2040::hal::GpioPin<27, AtomicOps> knob_a_{};
  rp2040::hal::GpioPin<28, AtomicOps> knob_b_{};

  AdcPwmBuffers<Frames>* buffers_ = nullptr;
  std::uint32_t missed_ = 0u;
  bool running_ = false;
};

}  // namespace pedal::hw

#endif
