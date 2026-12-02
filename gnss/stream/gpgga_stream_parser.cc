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

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace apollo {
namespace drivers {
namespace gnss {

namespace {

constexpr std::string_view kGpggaPrefix = "$GPGGA";
constexpr std::string_view kCrlf = "\r\n";

}  // namespace

std::vector<std::string> GpggaStreamParser::Consume(const uint8_t* data,
                                                    size_t length) {
  std::vector<std::string> sentences;
  if (data == nullptr || length == 0) {
    return sentences;
  }

  buffer_.append(reinterpret_cast<const char*>(data), length);

  while (!buffer_.empty()) {
    const size_t begin = buffer_.find(kGpggaPrefix);
    if (begin == std::string::npos) {
      KeepPossiblePrefix();
      break;
    }

    if (begin > 0) {
      buffer_.erase(0, begin);
    }

    const size_t next_begin = buffer_.find(kGpggaPrefix, kGpggaPrefix.size());
    const size_t end = buffer_.find(kCrlf, kGpggaPrefix.size());
    if (next_begin != std::string::npos &&
        (end == std::string::npos || next_begin < end)) {
      // The current sentence was truncated (for example by a reconnect), and
      // a fresh sentence has already started. Resynchronize at the newer one
      // instead of combining bytes from two different receiver sessions.
      buffer_.erase(0, next_begin);
      continue;
    }

    if (end == std::string::npos) {
      if (buffer_.size() <= kMaxSentenceLength) {
        break;
      }

      // A malformed sentence must not prevent a later valid sentence from
      // being found. Drop the current '$' and rescan for the next prefix.
      buffer_.erase(0, 1);
      continue;
    }

    const size_t sentence_length = end + kCrlf.size();
    std::string sentence = buffer_.substr(0, sentence_length);
    buffer_.erase(0, sentence_length);
    if (IsStructurallyValid(sentence)) {
      sentences.emplace_back(std::move(sentence));
    }
  }

  return sentences;
}

void GpggaStreamParser::KeepPossiblePrefix() {
  const size_t max_keep =
      std::min(buffer_.size(), static_cast<size_t>(kGpggaPrefix.size() - 1));
  size_t keep = max_keep;
  while (keep > 0) {
    const size_t suffix_begin = buffer_.size() - keep;
    if (buffer_.compare(suffix_begin, keep, kGpggaPrefix.data(), keep) == 0) {
      break;
    }
    --keep;
  }
  buffer_.erase(0, buffer_.size() - keep);
}

bool GpggaStreamParser::IsStructurallyValid(const std::string& sentence) {
  if (sentence.size() > kMaxSentenceLength ||
      sentence.compare(0, kGpggaPrefix.size(), kGpggaPrefix) != 0 ||
      sentence.size() < kGpggaPrefix.size() + 5 ||
      sentence.compare(sentence.size() - kCrlf.size(), kCrlf.size(), kCrlf) !=
          0) {
    return false;
  }

  const size_t checksum_delimiter = sentence.size() - 5;
  const auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  const int high = hex(sentence[checksum_delimiter + 1]);
  const int low = hex(sentence[checksum_delimiter + 2]);
  if (sentence[checksum_delimiter] != '*' || high < 0 || low < 0) {
    return false;
  }
  unsigned char checksum = 0;
  for (size_t i = 1; i < checksum_delimiter; ++i) {
    checksum ^= static_cast<unsigned char>(sentence[i]);
  }
  return checksum == high * 16 + low;
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
