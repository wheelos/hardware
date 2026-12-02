/******************************************************************************
 * Copyright 2017 The Apollo Authors. All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *****************************************************************************/

#include "modules/drivers/gnss/stream/gpgga_stream_parser.h"

#include <cstdint>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace apollo {
namespace drivers {
namespace gnss {
namespace {

constexpr char kGpgga[] = "$GPGGA,1*4B\r\n";

std::vector<std::string> Consume(GpggaStreamParser* parser,
                                 const std::string& data) {
  return parser->Consume(reinterpret_cast<const uint8_t*>(data.data()),
                         data.size());
}

TEST(GpggaStreamParserTest, ExtractsSentenceSplitAtEveryByte) {
  GpggaStreamParser parser;
  std::vector<std::string> sentences;

  for (char byte : std::string(kGpgga)) {
    auto parsed = Consume(&parser, std::string(1, byte));
    sentences.insert(sentences.end(), parsed.begin(), parsed.end());
  }

  ASSERT_EQ(sentences.size(), 1);
  EXPECT_EQ(sentences.front(), kGpgga);
}

TEST(GpggaStreamParserTest, PreservesPrefixSplitAfterNoise) {
  GpggaStreamParser parser;
  EXPECT_TRUE(Consume(&parser, "receiver-response$GPG").empty());

  const std::string remainder = std::string(kGpgga).substr(4);
  const auto sentences = Consume(&parser, remainder);

  ASSERT_EQ(sentences.size(), 1);
  EXPECT_EQ(sentences.front(), kGpgga);
}

TEST(GpggaStreamParserTest, ExtractsMultipleSentencesFromOneRead) {
  GpggaStreamParser parser;
  const auto sentences =
      Consume(&parser, std::string("noise") + kGpgga + kGpgga + "tail");

  ASSERT_EQ(sentences.size(), 2);
  EXPECT_EQ(sentences[0], kGpgga);
  EXPECT_EQ(sentences[1], kGpgga);
}

TEST(GpggaStreamParserTest, SkipsMalformedSentenceAndResynchronizes) {
  GpggaStreamParser parser;
  const auto sentences =
      Consume(&parser, std::string("$GPGGA,malformed\r\nignored") + kGpgga);

  ASSERT_EQ(sentences.size(), 1);
  EXPECT_EQ(sentences.front(), kGpgga);
}

TEST(GpggaStreamParserTest, ResynchronizesAfterTruncatedSentence) {
  GpggaStreamParser parser;
  EXPECT_TRUE(Consume(&parser, "$GPGGA,truncated").empty());

  const auto sentences = Consume(&parser, kGpgga);

  ASSERT_EQ(sentences.size(), 1);
  EXPECT_EQ(sentences.front(), kGpgga);
}

TEST(GpggaStreamParserTest, RejectsInvalidChecksum) {
  GpggaStreamParser parser;
  std::string bad(kGpgga);
  bad[7] = '9';
  EXPECT_TRUE(Consume(&parser, bad).empty());
  ASSERT_EQ(1u, Consume(&parser, kGpgga).size());
}

}  // namespace
}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
