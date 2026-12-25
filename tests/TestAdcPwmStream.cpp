#include <gtest/gtest.h>

#include <cstdint>

#include "mmio/Ops.hpp"
#include "mmio/Register.hpp"
#include "pedal/hw/AdcPwmStream.hpp"

namespace {

using Ops = mmio::MemoryOps;
using Stream = pedal::hw::AdcPwmStream<6, 64, 0, Ops>;

pedal::hw::AdcPwmBuffers<64> g_buffers;

template <typename Reg>
std::uint32_t raw(const Reg& reg) {
  return *reinterpret_cast<const volatile std::uint32_t*>(&reg);
}

struct AdcPwmStreamTest : testing::Test {
  rp2040::regs::svd::Adc<Ops> adc{};
  rp2040::regs::svd::Dma<Ops> dma{};
  rp2040::regs::svd::Pwm<Ops> pwm{};
  rp2040::regs::svd::IoBank0<Ops> io{};
  rp2040::regs::svd::PadsBank0<Ops> pads{};
  rp2040::regs::svd::Sio<Ops> sio{};
  Stream stream{adc, dma, pwm, io, pads, sio};

  void SetUp() override {
    using Regs = rp2040::regs::svd::Adc<Ops>;
    mmio::simulate_hw_state(adc.cs, Regs::Cs::Ready::shifted_mask);
    mmio::simulate_hw_state(adc.fcs, Regs::Fcs::Empty::shifted_mask);
  }
  // Word `offset` of a DMA channel: 0 read address, 1 write address, 2 count, 4 control.
  std::uint32_t channel(unsigned index, unsigned offset) {
    return reinterpret_cast<const volatile std::uint32_t*>(&dma.ch0_read_addr)[index * 16u + offset];
  }
};

std::uint32_t low32(const void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); }

}  // namespace

TEST_F(AdcPwmStreamTest, BothDirectionsRunAtExactlyTheSameRate) {
  stream.start(g_buffers);
  const auto divider = raw(adc.div);
  EXPECT_EQ(divider & 0xffu, 0u);
  const auto conversion_cycles = (divider >> 8u) + 1u;
  EXPECT_EQ(48'000'000u / (conversion_cycles * 8u), 50'000u);
  EXPECT_EQ(48'000'000u % (conversion_cycles * 8u), 0u);
  EXPECT_EQ(pedal::hw::kPwmSteps, 2'500u);
  EXPECT_EQ((raw(adc.cs) >> 16u) & 0x1fu, 0b1'0111u);  // round robin
  EXPECT_EQ((raw(adc.cs) >> 12u) & 0x7u, 0u);          // guitar first
}

TEST_F(AdcPwmStreamTest, ChannelsChainInPairsAndWrapOnTheirOwnBuffer) {
  stream.start(g_buffers);
  const auto check = [&](unsigned index, unsigned chain, unsigned size, unsigned ring_bits, bool ring_write,
                         unsigned dreq) {
    const auto ctrl = channel(index, 4u);
    EXPECT_EQ(ctrl & 1u, 1u);
    EXPECT_EQ((ctrl >> 2u) & 3u, size);
    EXPECT_EQ((ctrl >> 6u) & 0xfu, ring_bits);
    EXPECT_EQ((ctrl >> 10u) & 1u, ring_write ? 1u : 0u);
    EXPECT_EQ((ctrl >> 11u) & 0xfu, chain);
    EXPECT_EQ((ctrl >> 15u) & 0x3fu, dreq);
  };
  check(0, 1, 1, 10, true, 36);  // halfwords, 1 KB, DREQ_ADC
  check(1, 0, 1, 10, true, 36);
  check(2, 3, 2, 8, false, 27);  // words, 256 bytes, DREQ_PWM_WRAP3
  check(3, 2, 2, 8, false, 27);
  EXPECT_EQ(channel(0, 2), 512u);
  EXPECT_EQ(channel(2, 2), 64u);
  for (const auto half : {0u, 1u}) {
    EXPECT_EQ(channel(half, 0), low32(&adc.fifo));
    EXPECT_EQ(channel(half, 1), low32(&g_buffers.rx[half]));
    EXPECT_EQ(channel(2 + half, 0), low32(&g_buffers.tx[half]));
    EXPECT_EQ(channel(2 + half, 1), low32(&pwm.slice[3].cc));
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&g_buffers.rx[half]) % 1'024u, 0u);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&g_buffers.tx[half]) % 256u, 0u);
  }
  EXPECT_EQ(g_buffers.tx[0].items[0], (1'250u << 16u) | 1'250u);
}

TEST_F(AdcPwmStreamTest, HandsOutTheFinishedHalf) {
  EXPECT_FALSE(stream.take().has_value());
  stream.start(g_buffers);
  mmio::simulate_hw_state(dma.ints0, 0u);
  EXPECT_FALSE(stream.take().has_value());

  mmio::simulate_hw_state(dma.ints0, 0b01u);
  auto half = stream.take();
  ASSERT_TRUE(half.has_value());
  EXPECT_EQ(half->in.data(), g_buffers.rx[0].items.data());
  EXPECT_EQ(half->out.data(), g_buffers.tx[0].items.data());

  mmio::simulate_hw_state(dma.ints0, 0b10u);
  half = stream.take();
  ASSERT_TRUE(half.has_value());
  EXPECT_EQ(half->in.data(), g_buffers.rx[1].items.data());
  EXPECT_EQ(stream.missed_blocks(), 0u);

  mmio::simulate_hw_state(dma.ints0, 0b11u);
  EXPECT_TRUE(stream.take().has_value());
  EXPECT_EQ(stream.missed_blocks(), 1u);
}
