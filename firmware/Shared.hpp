#ifndef PEDAL_FIRMWARE_SHARED_HPP
#define PEDAL_FIRMWARE_SHARED_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "pedal/Controls.hpp"

// What the two cores tell each other. Only plain 32-bit loads and stores: the Cortex-M0+ has no atomic
// read-modify-write, so every value has exactly one writer.

namespace pedal::firmware {

inline constexpr std::size_t kFrames = 64u;  // per block: 1.3 ms, and about twice that from input to output

struct Shared {
  // Core 0 writes.
  std::atomic<std::uint32_t> controls{Controls{}.pack()};
  // Core 1 writes.
  std::atomic<std::uint32_t> knobs{0u};    // knob A, knob B << 16; used by the ADC/PWM build
  std::atomic<std::uint32_t> blocks{0u};   // counts up while audio runs
  std::atomic<std::uint32_t> peak_in{0u};  // 0..32768, decaying
  std::atomic<std::uint32_t> peak_out{0u};
  std::atomic<std::uint32_t> busy_us{0u};   // longest time spent on a block, decaying
  std::atomic<std::uint32_t> late{0u};      // blocks that took longer than a block lasts
  std::atomic<std::uint32_t> missed{0u};    // blocks never seen at all
  std::atomic<std::uint32_t> restarts{0u};  // streams restarted after a lost conversion
  std::atomic<std::uint32_t> failed{0u};    // the converter could not be set up
};

inline constinit Shared g_shared{};

}  // namespace pedal::firmware

#endif
