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

#include <cstdint>

#include <cuda_runtime.h>

namespace apollo {
namespace drivers {
namespace camera_gst {

struct GpuFrameSummary {
  uint64_t luma_sum = 0;
  uint32_t sample_count = 0;
  uint32_t nonzero_count = 0;
};

// True zero-copy CUDA kernel: samples a block-linear NVMM Y-plane directly via
// a CUDA texture object bound to the imported CUarray (0 bytes copied).
cudaError_t LaunchNv12TextureChecksumKernel(cudaTextureObject_t y_tex,
                                             uint32_t width, uint32_t height,
                                             GpuFrameSummary* device_summary,
                                             cudaStream_t stream);

}  // namespace camera_gst
}  // namespace drivers
}  // namespace apollo
