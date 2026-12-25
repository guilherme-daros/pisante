#ifndef PEDAL_CONTROLS_HPP
#define PEDAL_CONTROLS_HPP

#include <array>
#include <cstddef>
#include <cstdint>

// What the player sets, and the switches and knobs it is read from. No chip in here: levels and times are passed in.

namespace pedal {

enum class Program : std::uint8_t { Distortion, Delay, Tremolo, Chorus };
inline constexpr std::uint32_t kProgramCount = 4u;

struct Controls {
  Program program = Program::Distortion;
  bool active = false;  // false: bypassed
  std::uint16_t knob_a = 0u;
  std::uint16_t knob_b = 0u;

  // One word, so that the audio core always sees a consistent set through a plain 32-bit load.
  [[nodiscard]] constexpr std::uint32_t pack() const noexcept {
    return std::uint32_t{knob_a} | (std::uint32_t{knob_b} << 12u) | (static_cast<std::uint32_t>(program) << 24u) |
           (std::uint32_t{active} << 31u);
  }
  [[nodiscard]] static constexpr Controls unpack(std::uint32_t word) noexcept {
    return {.program = static_cast<Program>((word >> 24u) % kProgramCount),
            .active = (word >> 31u) != 0u,
            .knob_a = static_cast<std::uint16_t>(word & 0xfffu),
            .knob_b = static_cast<std::uint16_t>((word >> 12u) & 0xfffu)};
  }
  bool operator==(const Controls&) const = default;
};

// Reports a press once the contact has been closed for 5 ms without a break.
class Button {
 public:
  [[nodiscard]] constexpr bool pressed(bool closed, std::uint64_t now_us) noexcept {
    if (closed == stable_) {
      changing_ = false;
      return false;
    }
    if (!changing_) {  // timed from here, not from the last call, which may be long ago
      changing_ = true;
      since_us_ = now_us;
      return false;
    }
    if (now_us - since_us_ < kSettleUs) {
      return false;
    }
    stable_ = closed;
    changing_ = false;
    return closed;
  }

 private:
  static constexpr std::uint64_t kSettleUs = 5'000u;
  bool stable_ = false;
  bool changing_ = false;
  std::uint64_t since_us_ = 0u;
};

// Smooths a 12-bit reading, then ignores changes smaller than kDeadBand: a delay time that follows ADC noise warbles.
class Knob {
 public:
  constexpr std::uint16_t update(std::uint32_t raw) noexcept {
    const auto target = static_cast<std::int32_t>(raw << 8u);
    filtered_ = started_ ? filtered_ + ((target - filtered_) >> 4) : target;
    const auto now = filtered_ >> 8;
    const auto moved = now > value_ ? now - value_ : value_ - now;
    if (!started_ || moved >= kDeadBand) {
      value_ = now;
    }
    started_ = true;
    // The ends stay reachable although the last few steps fall inside the dead band.
    if (now < kDeadBand) {
      return 0u;
    }
    return static_cast<std::uint16_t>(now > 4'095 - kDeadBand ? 4'095 : value_);
  }

 private:
  static constexpr std::int32_t kDeadBand = 16;
  std::int32_t filtered_ = 0;
  std::int32_t value_ = 0;
  bool started_ = false;
};

// One setting per program for a knob. Changing program brings that program's setting back, and the knob takes over when
// it is next turned. Otherwise a chorus depth left at maximum would become a distortion level at maximum.
class ProgramKnob {
 public:
  constexpr explicit ProgramKnob(const std::array<std::uint16_t, kProgramCount>& initial) noexcept
      : settings_(initial) {}

  constexpr std::uint16_t update(Program program, std::uint32_t raw) noexcept {
    const auto position = knob_.update(raw);
    if (program != program_) {
      program_ = program;
      left_at_ = position;
      live_ = false;
    }
    const auto moved = position > left_at_ ? position - left_at_ : left_at_ - position;
    live_ = live_ || moved >= kTurned;
    auto& setting = settings_[static_cast<std::size_t>(program)];
    if (live_) {
      setting = position;
    }
    return setting;
  }

 private:
  static constexpr int kTurned = 80;  // 2% of the travel

  Knob knob_{};
  std::array<std::uint16_t, kProgramCount> settings_;
  Program program_ = Program::Distortion;
  std::uint16_t left_at_ = 0u;
  bool live_ = true;  // the program at power-up follows the knobs from the start
};

struct PanelInputs {
  bool footswitch = false;
  bool program_button = false;
  std::uint32_t knob_a = 0u;
  std::uint32_t knob_b = 0u;
};

// Call update() about once per millisecond. Starts bypassed, so that power-up is never loud.
class Panel {
 public:
  constexpr Controls update(const PanelInputs& in, std::uint64_t now_us) noexcept {
    if (footswitch_.pressed(in.footswitch, now_us)) {
      toggle_bypass();
    }
    if (program_button_.pressed(in.program_button, now_us)) {
      next_program();
    }
    controls_.knob_a = knob_a_.update(controls_.program, in.knob_a);
    controls_.knob_b = knob_b_.update(controls_.program, in.knob_b);
    return controls_;
  }

  constexpr void toggle_bypass() noexcept { controls_.active = !controls_.active; }
  constexpr void next_program() noexcept {
    controls_.program = static_cast<Program>((static_cast<std::uint32_t>(controls_.program) + 1u) % kProgramCount);
  }
  [[nodiscard]] constexpr const Controls& controls() const noexcept { return controls_; }

 private:
  Controls controls_{};
  Button footswitch_{};
  Button program_button_{};
  // What each program starts with until its knobs are turned; the middle, but gentler repeats for the delay.
  ProgramKnob knob_a_{{2'048u, 2'048u, 2'048u, 2'048u}};
  ProgramKnob knob_b_{{2'048u, 1'400u, 2'048u, 2'048u}};
};

// The true-bypass relay. It closes at once, as the output is still dry then, but opens only when the engine has faded
// to dry and that has left the buffers (10.7 + 2.7 ms): earlier, it would cut the effect off with a click.
class BypassRelay {
 public:
  [[nodiscard]] constexpr bool update(bool active, std::uint64_t now_us) noexcept {
    if (active) {
      closed_ = true;
      since_us_ = now_us;
    } else if (now_us - since_us_ >= kHoldUs) {
      closed_ = false;
    }
    return closed_;
  }

 private:
  static constexpr std::uint64_t kHoldUs = 20'000u;
  bool closed_ = false;
  std::uint64_t since_us_ = 0u;
};

// Every two seconds the LED flashes 1..4 times for the program: on a dark LED when bypassed, a lit one when active.
[[nodiscard]] constexpr bool led_on(std::uint32_t now_ms, const Controls& controls) noexcept {
  const auto t = now_ms % 2'000u;
  const auto flash = t < 250u * (static_cast<std::uint32_t>(controls.program) + 1u) && t % 250u < 100u;
  return flash != controls.active;
}

}  // namespace pedal

#endif
