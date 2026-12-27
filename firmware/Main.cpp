// The pedal. Core 1 does nothing but audio, a block at a time; core 0 reads the switches and knobs and serves a status
// console on USB, so a slow terminal can never cause a dropout.
//
//   GP10  footswitch, to ground         GP11  program button, to ground
//   GP12  relay for true bypass: high while the effect is on (optional; without it the bypass is a buffered one)
//   GP13  the same LED signal for one in the enclosure, through a resistor to ground (optional)
//   GP25  on-board LED: 1 to 4 flashes every two seconds for the program; dark in between when bypassed, lit when on
//   Audio and knob pins: see the backend. GP14 and GP15 are left alone, as Consulate's bootloader reads them.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "Shared.hpp"
#include "consulate/io/Commands.hpp"
#include "consulate/io/EdgeDetector.hpp"
#include "consulate/io/Format.hpp"
#include "consulate/time/Periodic.hpp"
#include "pedal/Controls.hpp"
#include "pedal/Engine.hpp"
#include "rp2040/board/Pico.hpp"
#include "rp2040/hal/Gpio.hpp"
#include "rp2040/hal/Multicore.hpp"
#include "rp2040/hal/PinPlan.hpp"
#include "rp2040/hal/Timer.hpp"
#include "rp2040/usb/UsbSerial.hpp"

#if PEDAL_I2S
#include "I2sBackend.hpp"
using Backend = pedal::firmware::I2sBackend;
#else
#include "AdcPwmBackend.hpp"
using Backend = pedal::firmware::AdcPwmBackend;
#endif

// USB text output that gives up. UsbSerial's own waits for as long as a terminal holds the port open without reading,
// and the footswitch would be dead all that time.
struct Console {
  static constexpr std::string_view kLineEnding = rp2040::usb::UsbSerial::kLineEnding;

  static void write_all(std::string_view text) noexcept {
    using Usb = rp2040::usb::UsbSerial;
    const auto timer = rp2040::hal::Timer{};
    auto progress_at = timer.now_us_32();
    while (!text.empty() && Usb::connected()) {
      const auto written = Usb::write(text);
      text.remove_prefix(written);
      Usb::flush();
      Usb::poll();
      if (written != 0u) {
        stalled = false;
        progress_at = timer.now_us_32();
      } else if (stalled || timer.now_us_32() - progress_at > 5'000u) {
        stalled = true;  // drop the rest, and what follows until there is room again
        return;
      }
    }
  }

  static inline constinit bool stalled = false;
};

struct consulate::io::DefaultSink {
  using type = Console;
};

namespace io = consulate::io;
using namespace std::chrono_literals;
using pedal::firmware::g_shared;
using pedal::firmware::kFrames;

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;
constexpr auto kSettleUs = std::uint64_t{500'000u};
constexpr auto kBlockUs = static_cast<std::uint32_t>(kFrames * 1'000'000u / Backend::kSampleRate);
constexpr auto kProgramNames =
    std::array<std::string_view, pedal::kProgramCount>{"distortion", "delay", "tremolo", "chorus"};

using Footswitch = rp2040::hal::GpioPin<10>;
using ProgramButton = rp2040::hal::GpioPin<11>;
using Relay = rp2040::hal::GpioPin<12>;
using PanelLed = rp2040::hal::GpioPin<13>;

static_assert(rp2040::hal::pins_are_exclusive<rp2040::board::pico::LedPin, Backend, Footswitch, ProgramButton, Relay,
                                              PanelLed>());

// 192 KB of the 256: 1.9 s at 50 kHz, 2 s at 48 kHz.
constinit std::array<pedal::Sample, 96'000> g_delay_memory{};
constinit std::array<pedal::Sample, pedal::Chorus::memory_for(Backend::kSampleRate)> g_chorus_memory{};
constinit pedal::Engine g_engine{g_delay_memory, g_chorus_memory, Backend::kSampleRate};

rp2040::hal::Core1Stack<1024> g_core1_stack;
Backend* g_backend = nullptr;

// --- Core 1 ---

// The larger of the block's peak and the last one, which fades with a time constant of about a third of a second.
std::uint32_t peak(std::span<const pedal::Sample> samples, std::uint32_t previous) {
  auto highest = static_cast<std::int32_t>(previous - ((previous + 255u) >> 8u));
  for (const auto sample : samples) {
    highest = std::max(highest, sample < 0 ? -std::int32_t{sample} : std::int32_t{sample});
  }
  return static_cast<std::uint32_t>(highest);
}

[[noreturn]] void audio_main() {
  auto& backend = *g_backend;
  if (!backend.start()) {
    g_shared.failed.store(1u, kRelaxed);
    while (true) {
      rp2040::hal::detail::wait_for_event();
    }
  }
  const auto timer = rp2040::hal::Timer{};
  auto in = std::array<pedal::Sample, kFrames>{};
  auto out = std::array<pedal::Sample, kFrames>{};
  auto blocks = std::uint32_t{0u};
  auto late = std::uint32_t{0u};
  auto busy_q8 = std::uint32_t{0u};
  auto peak_in = std::uint32_t{0u};
  auto peak_out = std::uint32_t{0u};

  while (true) {
    if (!backend.poll()) {
      continue;
    }
    const auto begin = timer.now_us_32();
    backend.read(in);
    g_engine.process(in, out, pedal::Controls::unpack(g_shared.controls.load(kRelaxed)));
    backend.write(out);
    const auto took = timer.now_us_32() - begin;

    peak_in = peak(in, peak_in);
    peak_out = peak(out, peak_out);
    busy_q8 = std::max(busy_q8 - (busy_q8 >> 10u), took << 8u);
    late += took > kBlockUs ? 1u : 0u;
    g_shared.blocks.store(++blocks, kRelaxed);
    g_shared.peak_in.store(peak_in, kRelaxed);
    g_shared.peak_out.store(peak_out, kRelaxed);
    g_shared.busy_us.store(busy_q8 >> 8u, kRelaxed);
    g_shared.late.store(late, kRelaxed);
    g_shared.missed.store(backend.missed_blocks(), kRelaxed);
  }
}

// --- Core 0 ---

void print_status(const pedal::Controls& controls) {
  const auto percent = [](std::uint32_t level) { return level * 100u / 32'768u; };
  io::println("{}: {}, knob A {}, knob B {}", kProgramNames[static_cast<std::size_t>(controls.program)],
              controls.active ? "on" : "bypassed", controls.knob_a, controls.knob_b);
  io::println("  peak in {}%, out {}%", percent(g_shared.peak_in.load(kRelaxed)),
              percent(g_shared.peak_out.load(kRelaxed)));
  io::println("  {} blocks, busy {} of {} us, {} late, {} missed, {} restarts", g_shared.blocks.load(kRelaxed),
              g_shared.busy_us.load(kRelaxed), kBlockUs, g_shared.late.load(kRelaxed), g_shared.missed.load(kRelaxed),
              g_shared.restarts.load(kRelaxed));
  if (g_shared.failed.load(kRelaxed) != 0u) {
    io::println("  the audio converter could not be started");
  }
}

}  // namespace

int main() {
  auto led = rp2040::board::pico::OnboardLed{};
  led.init(/*initial_on=*/false);
  auto footswitch = Footswitch{};
  auto program_button = ProgramButton{};
  auto relay = Relay{};
  auto panel_led = PanelLed{};
  footswitch.init_input(rp2040::hal::Pull::Up);
  program_button.init_input(rp2040::hal::Pull::Up);
  relay.init_output(/*initial_high=*/false);
  panel_led.init_output(/*initial_high=*/false);

  auto backend = Backend{};
  backend.init();
  g_backend = &backend;
  const auto launched = rp2040::hal::Multicore{}.launch_core1(audio_main, g_core1_stack).has_value();

  auto timer = rp2040::hal::Timer{};
  auto usb = rp2040::usb::UsbSerial{};
  auto panel = pedal::Panel{};
  auto bypass_relay = pedal::BypassRelay{};
  auto commands = io::CommandTable{
      io::Command{"s", "status", [&] { print_status(panel.controls()); }},
      io::Command{"b", "bypass on/off",
                  [&] {
                    panel.toggle_bypass();
                    print_status(panel.controls());
                  }},
      io::Command{"n", "next program",
                  [&] {
                    panel.next_program();
                    print_status(panel.controls());
                  }},
      io::HelpCommand{"h"},
  };

  auto link = io::EdgeDetector{};
  auto tick = consulate::time::Periodic{1ms, timer.now_us()};
  auto greet_at = std::uint64_t{0u};  // 0 = nothing pending
  auto now_ms = std::uint32_t{0u};

  while (true) {
    usb.poll();
    const auto now = timer.now_us();
    if (tick.due(now)) {
      ++now_ms;
      auto inputs =
          pedal::PanelInputs{.footswitch = !footswitch.read_in(), .program_button = !program_button.read_in()};
      backend.read_knobs(inputs);
      const auto controls = panel.update(inputs, now);
      g_shared.controls.store(controls.pack(), kRelaxed);
      relay.write(bypass_relay.update(controls.active, now));
      const auto lit = pedal::led_on(now_ms, controls);
      led.set(lit);
      panel_led.write(lit);
    }

    const auto connected = usb.connected();
    if (link.update(connected) == io::Edge::Rising) {
      greet_at = now + kSettleUs;
    }
    if (!connected || greet_at != 0u) {
      while (usb.read_byte()) {
      }
    } else {
      commands.poll(usb);
    }
    if (connected && greet_at != 0u && now >= greet_at) {
      greet_at = 0u;
      io::println();
      io::println("=== Guitar pedal: {}, {} Hz ===", Backend::kName, Backend::kSampleRate);
      if (!launched) {
        io::println("the audio core did not start");
      }
      commands.print_help();
    }
  }
}
