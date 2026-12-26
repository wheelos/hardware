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

#include "modules/drivers/camera_gst/camera_gst_driver.h"

#include <utility>

#include "cyber/cyber.h"

namespace apollo {
namespace drivers {
namespace camera_gst {

CameraGstDriver::CameraGstDriver(std::unique_ptr<CameraGstStreamer> streamer)
    : streamer_(std::move(streamer)) {
  if (streamer_ == nullptr) {
    streamer_.reset(new CameraGstStreamer());
  }
}

CameraGstDriver::~CameraGstDriver() {
  StopWatchdog();
  if (streamer_ != nullptr) {
    streamer_->Stop();
  }
}

bool CameraGstDriver::Init(const config::Config& config,
                           GpuFrameCallback gpu_frame_callback) {
  StopWatchdog();
  config_ = config;
  if (config_.sources_size() == 0) {
    AERROR << "camera_gst requires at least one source.";
    return false;
  }
  stream_enabled_ = config_.stream().enable();

  if (!streamer_->Start(config_, std::move(gpu_frame_callback))) {
    AERROR << "camera_gst failed to start the GPU capture graph.";
    return false;
  }
  if (stream_enabled_ && config_.stream().auto_start() &&
      config_.stream().default_lease_ttl_ms() > 0) {
    std::lock_guard<std::mutex> lock(lease_mutex_);
    has_lease_deadline_ = true;
    lease_deadline_ = std::chrono::steady_clock::now() +
                      std::chrono::milliseconds(
                          config_.stream().default_lease_ttl_ms());
    StartWatchdogLocked();
  }

  return true;
}

bool CameraGstDriver::StartStreaming() {
  return StartStreamingWithLease(config_.stream().default_lease_ttl_ms());
}

bool CameraGstDriver::StartStreamingWithLease(uint32_t lease_ttl_ms) {
  std::lock_guard<std::mutex> op_lock(stream_op_mutex_);
  if (!stream_enabled_ || streamer_ == nullptr) {
    return false;
  }
  if (!streamer_->streaming_active() && !streamer_->StartStreaming()) {
    AERROR << "Failed to start camera_gst stream branch.";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(lease_mutex_);
    ++lease_generation_;
    if (lease_ttl_ms > 0) {
      has_lease_deadline_ = true;
      lease_deadline_ = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(lease_ttl_ms);
      StartWatchdogLocked();
    } else {
      has_lease_deadline_ = false;
    }
  }
  lease_cv_.notify_all();
  return true;
}

bool CameraGstDriver::StopStreaming() {
  std::lock_guard<std::mutex> op_lock(stream_op_mutex_);
  {
    std::lock_guard<std::mutex> lock(lease_mutex_);
    ++lease_generation_;
    has_lease_deadline_ = false;
  }
  lease_cv_.notify_all();
  if (streamer_ == nullptr || !streamer_->streaming_active()) {
    return true;
  }
  if (!streamer_->StopStreaming()) {
    AERROR << "Failed to stop camera_gst stream branch.";
    return false;
  }
  return true;
}

uint64_t CameraGstDriver::remaining_lease_ms() const {
  std::lock_guard<std::mutex> lock(lease_mutex_);
  if (!has_lease_deadline_) {
    return 0;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now >= lease_deadline_) {
    return 0;
  }
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(lease_deadline_ -
                                                            now)
          .count());
}

void CameraGstDriver::StartWatchdogLocked() {
  if (watchdog_thread_.joinable()) {
    return;
  }
  watchdog_stop_ = false;
  watchdog_thread_ = std::thread(&CameraGstDriver::WatchdogLoop, this);
}

void CameraGstDriver::StopWatchdog() {
  {
    std::lock_guard<std::mutex> lock(lease_mutex_);
    watchdog_stop_ = true;
    ++lease_generation_;
    has_lease_deadline_ = false;
  }
  lease_cv_.notify_all();
  if (watchdog_thread_.joinable()) {
    watchdog_thread_.join();
  }
}

void CameraGstDriver::WatchdogLoop() {
  while (true) {
    uint64_t expired_generation = 0;
    {
      std::unique_lock<std::mutex> lock(lease_mutex_);
      if (watchdog_stop_) {
        return;
      }
      if (!has_lease_deadline_) {
        lease_cv_.wait(lock, [this]() {
          return watchdog_stop_ || has_lease_deadline_;
        });
        continue;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= lease_deadline_) {
        expired_generation = lease_generation_;
        has_lease_deadline_ = false;
      } else {
        lease_cv_.wait_until(lock, lease_deadline_);
        continue;
      }
    }
    std::lock_guard<std::mutex> op_lock(stream_op_mutex_);
    {
      std::lock_guard<std::mutex> lock(lease_mutex_);
      // Re-verify generation after acquiring stream_op_mutex_ so a concurrent
      // renewal, sticky switch, or shutdown is never overridden.
      if (watchdog_stop_ || lease_generation_ != expired_generation) {
        continue;
      }
    }
    if (streamer_ != nullptr && streamer_->streaming_active()) {
      AINFO << "camera_gst stream lease expired; auto-stopping stream.";
      streamer_->StopStreaming();
    }
  }
}

bool CameraGstDriver::streaming_active() const {
  return streamer_ != nullptr && streamer_->streaming_active();
}

int CameraGstDriver::output_width() const {
  return streamer_ == nullptr ? 0 : streamer_->output_width();
}

int CameraGstDriver::output_height() const {
  return streamer_ == nullptr ? 0 : streamer_->output_height();
}

StreamStats CameraGstDriver::stats() const {
  return streamer_ == nullptr ? StreamStats() : streamer_->stats();
}

}  // namespace camera_gst
}  // namespace drivers
}  // namespace apollo
