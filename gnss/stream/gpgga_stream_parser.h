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

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace apollo {
namespace drivers {
namespace gnss {

// Extracts complete GPGGA sentences from an arbitrary byte stream. TCP read
// boundaries are unrelated to NMEA sentence boundaries, so incomplete input is
// retained until a later Consume() call completes it.
class GpggaStreamParser {
 public:
  std::vector<std::string> Consume(const uint8_t* data, size_t length);

 private:
  void KeepPossiblePrefix();
  static bool IsStructurallyValid(const std::string& sentence);

  static constexpr size_t kMaxSentenceLength = 1024;
  std::string buffer_;
};

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
