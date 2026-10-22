#include "tarang/errors.hpp"
#include "tarang/frame.hpp"

#include <gtest/gtest.h>

using namespace tarang;
using namespace std::chrono_literals;

TEST(Frame, LengthByteIncludesItself) {
  // Read Firmware: 2B 05 02 00 00 0B (API doc / dev plan phase 1).
  EXPECT_EQ(encode_frame(kStartByte, PacketType::AtCommand, {0x00, 0x00, 0x0B}),
            (Bytes{0x2B, 0x05, 0x02, 0x00, 0x00, 0x0B}));
}

TEST(Frame, EncodesDocumentedRootExample) {
  // §5.2: send 99 98 97 96 to 3C C1 F6 05 00 00 00 02.
  Bytes body = Eui::parse("3C:C1:F6:05:00:00:00:02").to_bytes();
  body.insert(body.end(), {0x99, 0x98, 0x97, 0x96});
  EXPECT_EQ(to_hex(encode_frame(kStartByte, PacketType::RootTx, body)),
            "2B 0E 05 3C C1 F6 05 00 00 00 02 99 98 97 96");
}

TEST(Frame, DecodeRoundTrip) {
  const Bytes wire{0x2D, 0x0F, 0x80, 0x00, 0x3C, 0xC1, 0xF6, 0x05, 0x00, 0x00, 0x00, 0x02, 0x95, 0x94, 0x93, 0x92};
  const auto frame = decode_frame(wire);
  EXPECT_EQ(frame.start, kRxStartByte);
  EXPECT_EQ(frame.type(), PacketType::UnicastRx);
  EXPECT_EQ(frame.body.size(), 13u);
  EXPECT_EQ(frame.encode(), wire);
}

TEST(Frame, DecodeRejectsMalformed) {
  EXPECT_THROW(decode_frame({0x2B, 0x05, 0x82, 0x00}), ProtocolError);   // truncated
  EXPECT_THROW(decode_frame({0x2A, 0x02, 0x82}), ProtocolError);         // bad start
  EXPECT_THROW(decode_frame({0x2B, 0x01, 0x82}), ProtocolError);         // length < 2
  EXPECT_THROW(decode_frame({0x2B}), ProtocolError);
}

TEST(Frame, EncodeRejectsOversizedBody) {
  EXPECT_NO_THROW(encode_frame(kStartByte, PacketType::SlaveTx, Bytes(kMaxBodySize)));
  EXPECT_THROW(encode_frame(kStartByte, PacketType::SlaveTx, Bytes(kMaxBodySize + 1)), std::invalid_argument);
}

TEST(FrameParser, ParsesSplitFrames) {
  FrameParser parser;
  auto out = parser.feed(Bytes{0x2B, 0x05, 0x82});
  EXPECT_TRUE(out.frames.empty());
  EXPECT_EQ(parser.pending(), 3u);
  out = parser.feed(Bytes{0x00, 0x03, 0x00, 0x2B, 0x03});
  ASSERT_EQ(out.frames.size(), 1u);
  EXPECT_EQ(out.frames[0].type(), PacketType::AtResponse);
  EXPECT_EQ(out.frames[0].body, (Bytes{0x00, 0x03, 0x00}));
  out = parser.feed(Bytes{0x81, 0x00});
  ASSERT_EQ(out.frames.size(), 1u);
  EXPECT_EQ(out.frames[0].type(), PacketType::SentStatus);
  EXPECT_TRUE(out.discarded.empty());
}

TEST(FrameParser, ResynchronisesAfterNoise) {
  FrameParser parser;
  // Boot noise containing a fake start byte with an invalid packet type.
  const auto out = parser.feed(Bytes{0x00, 0xFF, 0x2B, 0x10, 0x55, 0x2B, 0x03, 0x81, 0x00});
  ASSERT_EQ(out.frames.size(), 1u);
  EXPECT_EQ(out.frames[0].type(), PacketType::SentStatus);
  EXPECT_EQ(out.discarded, (Bytes{0x00, 0xFF, 0x2B, 0x10, 0x55}));
}

TEST(FrameParser, AbandonsStalledPartialFrame) {
  FrameParser parser(100ms);
  const auto t0 = FrameParser::Clock::now();
  // A start byte claiming a long frame that never completes...
  auto out = parser.feed(Bytes{0x2B, 0x40, 0x82}, t0);
  EXPECT_TRUE(out.frames.empty());
  // ...is dropped once stale, and a real frame arriving later is recognised.
  out = parser.feed(Bytes{0x2B, 0x03, 0x81, 0x00}, t0 + 200ms);
  ASSERT_EQ(out.frames.size(), 1u);
  EXPECT_EQ(out.frames[0].type(), PacketType::SentStatus);
  EXPECT_EQ(out.discarded, (Bytes{0x2B, 0x40, 0x82}));
}

TEST(FrameParser, IdleFeedFlushesStaleBytes) {
  FrameParser parser(50ms);
  const auto t0 = FrameParser::Clock::now();
  parser.feed(Bytes{0x2B, 0x09}, t0);
  const auto out = parser.feed(nullptr, 0, t0 + 100ms);
  EXPECT_EQ(out.discarded, (Bytes{0x2B, 0x09}));
  EXPECT_EQ(parser.pending(), 0u);
}

TEST(FrameParser, HandlesManyFramesInOneChunk) {
  FrameParser parser;
  Bytes stream;
  for (int i = 0; i < 50; ++i) {
    const auto f = encode_frame(kStartByte, PacketType::SentStatus, {static_cast<std::uint8_t>(i % 2)});
    stream.insert(stream.end(), f.begin(), f.end());
  }
  EXPECT_EQ(parser.feed(stream).frames.size(), 50u);
}
