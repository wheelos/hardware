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

#include "integration_test/nv12_array_kernel.h"

namespace apollo {
namespace drivers {
namespace camera_gst {

namespace {

__global__ void Nv12TexSampledChecksumKernel(cudaTextureObject_t y_tex,
                                             uint32_t width, uint32_t height,
                                             GpuFrameSummary* summary) {
  constexpr uint32_t kStep = 16;
  const uint32_t gx = (blockIdx.x * blockDim.x + threadIdx.x) * kStep;
  const uint32_t gy = (blockIdx.y * blockDim.y + threadIdx.y) * kStep;

  __shared__ unsigned long long block_sum;
  __shared__ unsigned int block_cnt;
  __shared__ unsigned int block_nz;
  if (threadIdx.x == 0 && threadIdx.y == 0) {
    block_sum = 0;
    block_cnt = 0;
    block_nz = 0;
  }
  __syncthreads();

  if (gx < width && gy < height) {
    const uint8_t px = tex2D<uint8_t>(y_tex, static_cast<int>(gx),
                                      static_cast<int>(gy));
    atomicAdd(&block_sum, static_cast<unsigned long long>(px));
    atomicAdd(&block_cnt, 1u);
    if (px != 0) {
      atomicAdd(&block_nz, 1u);
    }
  }
  __syncthreads();

  if (threadIdx.x == 0 && threadIdx.y == 0) {
    atomicAdd(reinterpret_cast<unsigned long long*>(&summary->luma_sum),
              block_sum);
    atomicAdd(&summary->sample_count, block_cnt);
    atomicAdd(&summary->nonzero_count, block_nz);
  }
}

}  // namespace

cudaError_t LaunchNv12TextureChecksumKernel(cudaTextureObject_t y_tex,
                                             uint32_t width, uint32_t height,
                                             GpuFrameSummary* device_summary,
                                             cudaStream_t stream) {
  if (y_tex == 0 || device_summary == nullptr || width == 0 || height == 0) {
    return cudaErrorInvalidValue;
  }
  const cudaError_t zero_err =
      cudaMemsetAsync(device_summary, 0, sizeof(GpuFrameSummary), stream);
  if (zero_err != cudaSuccess) {
    return zero_err;
  }
  constexpr uint32_t kStep = 16;
  const uint32_t sx = (width + kStep - 1) / kStep;
  const uint32_t sy = (height + kStep - 1) / kStep;
  const dim3 block(16, 8);
  const dim3 grid((sx + block.x - 1) / block.x, (sy + block.y - 1) / block.y);
  Nv12TexSampledChecksumKernel<<<grid, block, 0, stream>>>(
      y_tex, width, height, device_summary);
  return cudaGetLastError();
}

}  // namespace camera_gst
}  // namespace drivers
}  // namespace apollo
