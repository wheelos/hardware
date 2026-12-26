/******************************************************************************
 * Copyright 2026 The WheelOS Team. All Rights Reserved.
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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "modules/drivers/camera_gst/proto/config.pb.h"

#include "modules/drivers/camera_gst/streamer.h"

namespace apollo {
namespace drivers {
namespace camera_gst {

class CameraGstDriver {
 public:
  using GpuFrameCallback = CameraGstStreamer::GpuFrameCallback;

  explicit CameraGstDriver(
      std::unique_ptr<CameraGstStreamer> streamer = nullptr);
  ~CameraGstDriver();

  bool Init(const config::Config& config, GpuFrameCallback gpu_frame_callback);

  bool StartStreaming();
  bool StartStreamingWithLease(uint32_t lease_ttl_ms);
  bool StopStreaming();
  bool streaming_active() const;
  uint64_t remaining_lease_ms() const;

  int output_width() const;
  int output_height() const;
  StreamStats stats() const;

 private:
  void StartWatchdogLocked();
  void StopWatchdog();
  void WatchdogLoop();

  config::Config config_;
  std::unique_ptr<CameraGstStreamer> streamer_;
  bool stream_enabled_ = false;
  mutable std::mutex lease_mutex_;
  std::mutex stream_op_mutex_;
  std::condition_variable lease_cv_;
  bool has_lease_deadline_ = false;
  uint64_t lease_generation_ = 0;
  std::chrono::steady_clock::time_point lease_deadline_{};
  bool watchdog_stop_ = false;
  std::thread watchdog_thread_;
};

}  // namespace camera_gst
}  // namespace drivers
}  // namespace apollo
