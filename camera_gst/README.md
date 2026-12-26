# camera_gst

`camera_gst` captures V4L2 camera sources into NVMM and provides GPU-frame
callbacks and/or an optional H.264/RTP stream. It does not convert frames to
RGB or publish Cyber `Image` messages.

Source capture frame rates are configured per source with `sources.fps`.
GStreamer `videorate drop-only=true` and downstream framerate caps control the
source and stitched-output rates; the stitched output rate is configured with
the top-level `fps` field. Frame dropping is performed in the GStreamer
pipeline, not by a separate application-side limiter.

Example configurations, DAGs, and launch files are under `conf/`, `dag/`, and
`launch/`. Supported source backends are `V4L2_MMAP` and `NVV4L2_DMABUF`.

Tests cover pipeline construction and the NVMM sample-to-`GpuFrame` metadata and
buffer-lifetime contract using a mock GStreamer sample. Real camera modes,
NVMM/DMABUF interoperability, and sustained streaming require Orin hardware
qualification.

## 4-camera streaming + Core Orin DMA-BUF zero-copy integration test

`integration_test/` verifies four live cameras (`/dev/video0`..`/dev/video3`,
`1920x1080 UYVY 30fps`) running one `CameraGstDriver` per camera with:

- **Dynamic streaming via Cyber `Service` RPC only** (`StreamControlRequest` /
  `StreamControlResponse` with optional `lease_ttl_ms` auto-stop watchdog). The
  per-camera `stream_branch_bin_` (NVENC + `udpsink`) is reused across toggles
  with a synchronized `GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM` detach probe to
  avoid GStreamer 1.20 `udpsink` `eventfd` leaks while fully powering down NVENC
  when idle.
- **True zero-copy cross-process GPU transport** via
  `@core//cyber/transport/nvsci:orin_dmabuf_channel` (`AF_UNIX SOCK_SEQPACKET` +
  `SCM_RIGHTS` one-time FD registration + `NvBufSurfaceImport` + CUDA texture
  kernel directly on block-linear `CUarray`, zero bytes copied, no DriveOS).
  Discrete PCIe GPUs continue to use `--config=cuda` (`CUDA_IPC`).

```bash
bazelisk build --config=dev \
  --platforms=//integration_test:jetson_orin_platform \
  --@rules_cuda//cuda:enable=true \
  --define=with_cuda=true \
  --define=use_cuda_ipc=true \
  --define=use_orin_dmabuf=true \
  //:libcamera_gst_component.so \
  //integration_test:four_cam_dmabuf_zerocopy_test

BIN_DIR="$(bazelisk info bazel-bin --config=dev \
  --platforms=//integration_test:jetson_orin_platform \
  --@rules_cuda//cuda:enable=true \
  --define=with_cuda=true \
  --define=use_cuda_ipc=true \
  --define=use_orin_dmabuf=true)"

DMABUF_TEST_BIN="${BIN_DIR}/integration_test/four_cam_dmabuf_zerocopy_test" \
bash integration_test/four_cam_dmabuf_integration_test.sh
```

Note: on `aarch64` hosts where `rules_foreign_cc` lacks a prebuilt Ninja
binary, add `--extra_toolchains='@@rules_foreign_cc+//toolchains:preinstalled_ninja_toolchain'`
and ensure `ninja` is on `--action_env=PATH`.

### Verified Jetson AGX Orin R36.4.3 / CUDA 12.6 baselines

**`pkgs/core` (`--config=orin_dmabuf`, 1920x1080 NV12 BL, 4 slots, 300 frames)**

| Test | avg | p50 | p95 | p99 | max | rate |
|---|---:|---:|---:|---:|---:|---:|
| `IPC_HDR` (header notify only) | 11.28 us | 10.69 us | 14.05 us | 37.31 us | 76.29 us | 126,437 fps |
| `GPU_READ` (CUarray read + sync) | 152.61 us | 162.43 us | 179.07 us | 221.79 us | 258.34 us | 10,806 fps |

**`camera_gst` 4-cam live (4x IMX185 1920x1080 UYVY 30fps + RTP + zero-copy)**

| Path | Image copy | Producer CPU | Consumer CPU | E2E avg | E2E p95 |
|---|---|---:|---:|---:|---:|
| Legacy `ORIN_UMA` (uncached + 2x sync) | 3.1 MB/f | 44.1% | 13.7% | 1.95-2.03 ms | 2.60-2.73 ms |
| `ORIN_UMA` (FD cache + 1x sync) | 3.1 MB/f | 36.5% | ~13% | 1.05-1.08 ms | 1.40-1.51 ms |
| **Core `OrinDmabufChannel` (current)** | **0 B** | **19.4%** | **4.1%** | **0.130-0.140 ms** | **0.212-0.323 ms** |

Latest regression: 4/4 cameras locked at `30.05-30.10 fps`, `imports=8`,
`invalid=0`, `seq_gaps=0`, `busy_drop=0`, `send_err=0`, `gst_warn=0`,
`gst_err=0`, `fd_delta=-4`, Service RPC (sticky on/off + lease renewal +
lease expiry auto-stop) `all_ok=1`.
