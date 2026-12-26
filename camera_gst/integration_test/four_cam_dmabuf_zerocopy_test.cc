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

#include <arpa/inet.h>
#include <dirent.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cuda_runtime.h>

#include "cyber/cyber.h"
#include "cyber/service/client.h"
#include "cyber/service/service.h"
#include "cyber/transport/nvsci/orin_dmabuf_channel.h"
#include "integration_test/nv12_array_kernel.h"
#include "modules/drivers/camera_gst/camera_gst_driver.h"
#include "modules/drivers/camera_gst/proto/config.pb.h"

namespace {

using apollo::cyber::transport::OrinDmabufFrameView;
using apollo::cyber::transport::OrinDmabufPublisher;
using apollo::cyber::transport::OrinDmabufSubscriber;
using apollo::drivers::camera_gst::CameraGstDriver;
using apollo::drivers::camera_gst::GpuFrame;
using apollo::drivers::camera_gst::GpuFrameSummary;
using apollo::drivers::camera_gst::LaunchNv12TextureChecksumKernel;
namespace config_pb = apollo::drivers::camera_gst::config;

constexpr const char* kProducerNodeName = "camera_gst_dmabuf_producer";

std::atomic<bool> g_stop{false};
void OnSignal(int) { g_stop.store(true); }

uint64_t RealtimeNowNs() {
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL +
         static_cast<uint64_t>(ts.tv_nsec);
}

size_t CountOpenFds() {
  DIR* dir = opendir("/proc/self/fd");
  if (!dir) return 0;
  size_t c = 0;
  while (readdir(dir)) ++c;
  closedir(dir);
  return c >= 2 ? c - 2 : 0;
}

std::vector<std::string> SplitCsv(const std::string& input) {
  std::vector<std::string> out;
  std::stringstream ss(input);
  std::string item;
  while (std::getline(ss, item, ',')) {
    if (!item.empty()) out.push_back(item);
  }
  return out;
}

double Percentile(std::vector<double> values, double q) {
  if (values.empty()) return 0.0;
  std::sort(values.begin(), values.end());
  const size_t idx = std::min(
      values.size() - 1,
      static_cast<size_t>(q * static_cast<double>(values.size() - 1)));
  return values[idx];
}

std::string ServiceName(int cam_idx) {
  return "/apollo/drivers/camera_gst/cam" + std::to_string(cam_idx) +
         "/stream_control";
}

std::string SocketPath(const std::string& prefix, int cam_idx) {
  return prefix + "_cam" + std::to_string(cam_idx) + ".sock";
}

struct Options {
  std::string mode = "producer";  // producer | consumer | control_test
  std::string devices = "/dev/video0,/dev/video1,/dev/video2,/dev/video3";
  int num_cameras = 4;
  std::string host = "127.0.0.1";
  int base_port = 5620;
  std::string socket_prefix = "/tmp/camera_gst_dmabuf";
  uint32_t width = 1920;
  uint32_t height = 1080;
  double fps = 30.0;
  uint32_t bitrate = 4000000;
  int duration_sec = 16;
  bool auto_start = false;
  size_t max_in_flight = 2;
};

Options ParseArgs(int argc, char* argv[]) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string { return (i + 1 < argc) ? argv[++i] : ""; };
    if (a == "--mode") o.mode = next();
    else if (a == "--devices") o.devices = next();
    else if (a == "--num_cameras") o.num_cameras = std::stoi(next());
    else if (a == "--host") o.host = next();
    else if (a == "--base_port") o.base_port = std::stoi(next());
    else if (a == "--socket_prefix") o.socket_prefix = next();
    else if (a == "--width") o.width = static_cast<uint32_t>(std::stoul(next()));
    else if (a == "--height") o.height = static_cast<uint32_t>(std::stoul(next()));
    else if (a == "--fps") o.fps = std::stod(next());
    else if (a == "--bitrate") o.bitrate = static_cast<uint32_t>(std::stoul(next()));
    else if (a == "--duration_sec") o.duration_sec = std::stoi(next());
    else if (a == "--auto_start") o.auto_start = true;
    else if (a == "--max_in_flight") o.max_in_flight = std::stoul(next());
  }
  return o;
}

int RunProducer(const Options& opts, char* argv0) {
  apollo::cyber::Init(argv0);
  std::shared_ptr<apollo::cyber::Node> node =
      apollo::cyber::CreateNode(kProducerNodeName);
  if (!node) return 1;

  const auto devices = SplitCsv(opts.devices);
  struct Unit {
    std::string name;
    std::string device;
    std::string service_name;
    int port = 0;
    std::unique_ptr<OrinDmabufPublisher> publisher;
    std::unique_ptr<CameraGstDriver> driver;
    std::shared_ptr<apollo::cyber::Service<config_pb::StreamControlRequest,
                                           config_pb::StreamControlResponse>>
        service;
    ~Unit() {
      service.reset();
      driver.reset();
      publisher.reset();
    }
  };

  std::vector<std::unique_ptr<Unit>> units;
  for (size_t i = 0; i < devices.size(); ++i) {
    auto u = std::make_unique<Unit>();
    u->name = "cam" + std::to_string(i);
    u->device = devices[i];
    u->service_name = ServiceName(static_cast<int>(i));
    u->port = opts.base_port + static_cast<int>(i);
    u->publisher = std::make_unique<OrinDmabufPublisher>(
        SocketPath(opts.socket_prefix, static_cast<int>(i)), opts.max_in_flight);
    if (!u->publisher->Start()) {
      std::cerr << "ERROR: failed to start dmabuf socket for " << u->name << std::endl;
      return 1;
    }

    config_pb::Config cfg;
    auto* src = cfg.add_sources();
    src->set_name(u->name);
    src->set_uri(u->device);
    src->set_width(opts.width);
    src->set_height(opts.height);
    src->set_fps(opts.fps);
    src->set_fourcc("UYVY");
    src->set_capture_backend("NVV4L2_DMABUF");
    cfg.set_fps(opts.fps);
    cfg.set_publish_gpu_channel(true);
    cfg.set_validate_nvidia_plugins(true);
    cfg.set_zero_copy_required(true);

    auto* stream = cfg.mutable_stream();
    stream->set_enable(true);
    stream->set_auto_start(opts.auto_start);
    stream->set_control_service_name(u->service_name);
    stream->set_host(opts.host);
    stream->set_port(static_cast<uint32_t>(u->port));
    stream->set_bitrate(opts.bitrate);
    stream->set_iframe_interval(30);
    stream->set_idr_interval(30);
    stream->set_queue_capacity(2);
    stream->set_insert_sps_pps(true);
    stream->set_rtp_payload_type(96);
    stream->set_force_keyframe_on_attach(true);

    u->driver = std::make_unique<CameraGstDriver>();
    OrinDmabufPublisher* raw_pub = u->publisher.get();
    if (!u->driver->Init(cfg, [raw_pub](GpuFrame&& frame) {
          if (frame.empty()) return;
          raw_pub->Publish(frame.handle->surface, frame.handle,
                           frame.handle->pts, frame.capture_realtime_ns,
                           frame.capture_monotonic_ns);
        })) {
      std::cerr << "ERROR: CameraGstDriver::Init failed for " << u->name << std::endl;
      return 1;
    }

    CameraGstDriver* raw_drv = u->driver.get();
    u->service = node->CreateService<config_pb::StreamControlRequest,
                                     config_pb::StreamControlResponse>(
        u->service_name,
        [raw_drv](const std::shared_ptr<config_pb::StreamControlRequest>& req,
                  std::shared_ptr<config_pb::StreamControlResponse>& resp) {
          if (!resp) return;
          if (!req || !req->has_enable()) {
            resp->set_success(false);
            resp->set_streaming(raw_drv->streaming_active());
            resp->set_message("request must set enable");
            return;
          }
          const bool ok =
              req->enable()
                  ? (req->has_lease_ttl_ms()
                         ? raw_drv->StartStreamingWithLease(req->lease_ttl_ms())
                         : raw_drv->StartStreaming())
                  : raw_drv->StopStreaming();
          resp->set_success(ok);
          resp->set_streaming(raw_drv->streaming_active());
          resp->set_remaining_lease_ms(raw_drv->remaining_lease_ms());
          resp->set_message(ok ? (req->enable() ? "enabled" : "disabled")
                               : "failed");
        });
    if (!u->service) {
      std::cerr << "ERROR: failed to create service " << u->service_name << std::endl;
      return 1;
    }
    std::cout << "[DMABUF_PROD] started " << u->name
              << " dev=" << u->device << " port=" << u->port
              << " active=" << u->driver->streaming_active()
              << " svc=" << u->service_name << std::endl;
    units.push_back(std::move(u));
  }

  size_t warmup_fds = 0;
  for (int sec = 0; sec < opts.duration_sec && !g_stop.load() && apollo::cyber::OK();
       ++sec) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (sec == 1) warmup_fds = CountOpenFds();
  }
  const size_t end_fds = CountOpenFds();
  std::cout << "[DMABUF_PROD_SUMMARY] cameras=" << units.size()
            << " warmup_fds=" << warmup_fds << " end_fds=" << end_fds
            << " fd_delta="
            << (static_cast<long long>(end_fds) - static_cast<long long>(warmup_fds))
            << std::endl;
  for (const auto& u : units) {
    const auto ps = u->publisher->stats();
    const auto ds = u->driver->stats();
    std::cout << "[DMABUF_PROD_CAM] name=" << u->name
              << " sent=" << ps.sent_frames << " acks=" << ps.acks_received
              << " no_client_drop=" << ps.no_client_drops
              << " busy_drop=" << ps.busy_drops
              << " reg_events=" << ps.register_events
              << " send_err=" << ps.send_errors
              << " gst_warn=" << ds.pipeline_warning_count
              << " gst_err=" << ds.pipeline_error_count
              << " stream_active=" << ds.stream_attached << std::endl;
  }
  units.clear();
  return 0;
}

int RunConsumer(const Options& opts) {
  struct Unit {
    uint32_t id = 0;
    std::string name;
    cudaStream_t stream = nullptr;
    GpuFrameSummary* dev_summary = nullptr;
    GpuFrameSummary* host_summary = nullptr;
    std::unique_ptr<OrinDmabufSubscriber> sub;

    std::mutex mu;
    uint64_t frames = 0;
    uint64_t invalid = 0;
    uint64_t zero_luma = 0;
    uint64_t seq_gaps = 0;
    bool has_seq = false;
    uint64_t last_seq = 0;
    uint64_t first_ns = 0;
    uint64_t last_ns = 0;
    double sum_luma = 0.0;
    double sum_kernel_us = 0.0;
    std::vector<double> e2e_ms;

    ~Unit() {
      sub.reset();
      if (stream) {
        cudaStreamSynchronize(stream);
        cudaStreamDestroy(stream);
      }
      if (dev_summary) cudaFree(dev_summary);
      if (host_summary) cudaFreeHost(host_summary);
    }
  };

  std::vector<std::unique_ptr<Unit>> units;
  for (int i = 0; i < opts.num_cameras; ++i) {
    auto u = std::make_unique<Unit>();
    u->id = static_cast<uint32_t>(i);
    u->name = "cam" + std::to_string(i);
    if (cudaStreamCreateWithFlags(&u->stream, cudaStreamNonBlocking) != cudaSuccess ||
        cudaMalloc(&u->dev_summary, sizeof(GpuFrameSummary)) != cudaSuccess ||
        cudaHostAlloc(&u->host_summary, sizeof(GpuFrameSummary),
                      cudaHostAllocDefault) != cudaSuccess) {
      std::cerr << "ERROR: CUDA init failed for consumer " << u->name << std::endl;
      return 1;
    }
    Unit* raw = u.get();
    u->sub = std::make_unique<OrinDmabufSubscriber>(
        SocketPath(opts.socket_prefix, i),
        [raw](const OrinDmabufFrameView& v) {
          const uint64_t recv_ns = RealtimeNowNs();
          if (!v.is_block_linear || v.y_texture == 0) {
            std::lock_guard<std::mutex> lock(raw->mu);
            ++raw->invalid;
            return;
          }
          const auto t0 = std::chrono::steady_clock::now();
          cudaError_t err = LaunchNv12TextureChecksumKernel(
              static_cast<cudaTextureObject_t>(v.y_texture), v.width, v.height,
              raw->dev_summary, raw->stream);
          if (err == cudaSuccess) {
            err = cudaMemcpyAsync(raw->host_summary, raw->dev_summary,
                                  sizeof(GpuFrameSummary),
                                  cudaMemcpyDeviceToHost, raw->stream);
          }
          if (err == cudaSuccess) {
            err = cudaStreamSynchronize(raw->stream);
          }
          const auto t1 = std::chrono::steady_clock::now();
          const double k_us =
              std::chrono::duration<double, std::micro>(t1 - t0).count();
          if (err != cudaSuccess || raw->host_summary->sample_count == 0) {
            std::lock_guard<std::mutex> lock(raw->mu);
            ++raw->invalid;
            return;
          }
          const double mean_luma =
              static_cast<double>(raw->host_summary->luma_sum) /
              static_cast<double>(raw->host_summary->sample_count);
          const uint64_t done_ns = RealtimeNowNs();
          std::lock_guard<std::mutex> lock(raw->mu);
          ++raw->frames;
          if (raw->first_ns == 0) raw->first_ns = recv_ns;
          raw->last_ns = recv_ns;
          if (raw->host_summary->nonzero_count == 0) ++raw->zero_luma;
          if (raw->has_seq && v.seq_num > raw->last_seq + 1) {
            raw->seq_gaps += (v.seq_num - raw->last_seq - 1);
          }
          raw->has_seq = true;
          raw->last_seq = v.seq_num;
          raw->sum_luma += mean_luma;
          raw->sum_kernel_us += k_us;
          if (v.capture_realtime_ns > 0 && recv_ns >= v.capture_realtime_ns) {
            raw->e2e_ms.push_back(
                static_cast<double>(recv_ns - v.capture_realtime_ns) / 1e6);
          }
          (void)done_ns;
        });
    if (!u->sub->Connect(15000)) {
      std::cerr << "ERROR: consumer failed to connect to " << u->name << std::endl;
      return 1;
    }
    std::cout << "[DMABUF_CONS] connected " << u->name << std::endl;
    units.push_back(std::move(u));
  }

  for (int sec = 0; sec < opts.duration_sec && !g_stop.load(); ++sec) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }

  for (const auto& u : units) {
    std::lock_guard<std::mutex> lock(u->mu);
    const double span_s =
        u->last_ns > u->first_ns
            ? static_cast<double>(u->last_ns - u->first_ns) / 1e9
            : 0.0;
    const double fps = (u->frames > 1 && span_s > 0.0) ? (u->frames - 1) / span_s : 0.0;
    const double avg_luma = u->frames ? u->sum_luma / u->frames : 0.0;
    const double avg_k_us = u->frames ? u->sum_kernel_us / u->frames : 0.0;
    double avg_e2e_ms = 0.0;
    for (double x : u->e2e_ms) avg_e2e_ms += x;
    if (!u->e2e_ms.empty()) avg_e2e_ms /= static_cast<double>(u->e2e_ms.size());
    std::cout << "[DMABUF_CONS_CAM] name=" << u->name
              << " frames=" << u->frames << " fps=" << fps
              << " imports=" << u->sub->slot_imports()
              << " invalid=" << u->invalid << " zero_luma=" << u->zero_luma
              << " seq_gaps=" << u->seq_gaps << " avg_luma=" << avg_luma
              << " avg_kernel_us=" << avg_k_us
              << " e2e_avg_ms=" << avg_e2e_ms
              << " e2e_p95_ms=" << Percentile(u->e2e_ms, 0.95)
              << " e2e_max_ms=" << Percentile(u->e2e_ms, 1.0) << std::endl;
  }
  units.clear();
  return 0;
}

std::optional<std::vector<int>> CountUdpPacketsAll(int base_port, int num_cams,
                                                  int listen_ms) {
  std::vector<int> pkts(static_cast<size_t>(num_cams), 0);
  std::vector<pollfd> pfds;
  pfds.reserve(static_cast<size_t>(num_cams));
  auto close_all = [&]() {
    for (auto& p : pfds) ::close(p.fd);
    pfds.clear();
  };
  for (int i = 0; i < num_cams; ++i) {
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) {
      close_all();
      return std::nullopt;
    }
    int buf = 4 * 1024 * 1024;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof(buf));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<uint16_t>(base_port + i));
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      ::close(fd);
      close_all();
      return std::nullopt;
    }
    pfds.push_back(pollfd{fd, POLLIN, 0});
  }
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(listen_ms);
  uint8_t pkt[2048];
  while (true) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) break;
    const int rem_ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
            .count());
    const int pr = ::poll(pfds.data(), pfds.size(), std::max(1, std::min(rem_ms, 100)));
    if (pr <= 0) continue;
    for (size_t i = 0; i < pfds.size(); ++i) {
      if (!(pfds[i].revents & POLLIN)) continue;
      while (true) {
        const ssize_t n = ::recv(pfds[i].fd, pkt, sizeof(pkt), MSG_DONTWAIT);
        if (n < 0) break;
        if (n >= 12 && (pkt[0] >> 6) == 2 && (pkt[1] & 0x7F) == 96) {
          ++pkts[i];
        }
      }
    }
  }
  close_all();
  return pkts;
}

int RunControlTest(const Options& opts, char* argv0) {
  apollo::cyber::Init(argv0);
  std::shared_ptr<apollo::cyber::Node> node =
      apollo::cyber::CreateNode("camera_gst_control_test_client");
  if (!node) return 1;

  std::vector<std::shared_ptr<apollo::cyber::Client<
      config_pb::StreamControlRequest, config_pb::StreamControlResponse>>>
      clients;
  for (int i = 0; i < opts.num_cameras; ++i) {
    clients.push_back(node->CreateClient<config_pb::StreamControlRequest,
                                         config_pb::StreamControlResponse>(
        ServiceName(i)));
  }

  // Wait for Cyber service discovery.
  for (auto& c : clients) {
    if (!c->WaitForService(std::chrono::seconds(10))) {
      std::cerr << "FAIL: stream_control service discovery timeout" << std::endl;
      return 1;
    }
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(800));

  auto call_rpc = [&](int idx, bool enable, int lease_ttl_ms = -1)
      -> std::shared_ptr<config_pb::StreamControlResponse> {
    auto req = std::make_shared<config_pb::StreamControlRequest>();
    req->set_enable(enable);
    if (lease_ttl_ms >= 0) {
      req->set_lease_ttl_ms(static_cast<uint32_t>(lease_ttl_ms));
    }
    return clients[idx]->SendRequest(req, std::chrono::seconds(3));
  };

  auto check_all_ports = [&](const char* phase, int listen_ms, bool expect_active) {
    const auto pkts = CountUdpPacketsAll(opts.base_port, opts.num_cameras, listen_ms);
    if (!pkts.has_value()) {
      std::cerr << "[CTRL_CHECK] phase=" << phase
                << " ERROR: failed to bind UDP listener sockets" << std::endl;
      return false;
    }
    bool ok = true;
    for (int i = 0; i < opts.num_cameras; ++i) {
      const bool pass = expect_active ? ((*pkts)[i] > 20) : ((*pkts)[i] == 0);
      std::cout << "[CTRL_CHECK] phase=" << phase << " cam=" << i
                << " port=" << (opts.base_port + i) << " pkts=" << (*pkts)[i]
                << " expect=" << (expect_active ? ">20" : "0")
                << " pass=" << pass << std::endl;
      if (!pass) ok = false;
    }
    return ok;
  };

  bool all_ok = true;
  // Phase 1: Initially OFF (auto_start=false)
  all_ok &= check_all_ports("INIT_OFF", 400, false);

  // Phase 2: Service RPC enable (sticky, lease_ttl_ms=0)
  for (int i = 0; i < opts.num_cameras; ++i) {
    auto r = call_rpc(i, true, 0);
    const bool pass = r && r->success() && r->streaming() &&
                      r->remaining_lease_ms() == 0;
    std::cout << "[CTRL_RPC] phase=SVC_ON cam=" << i
              << " ok=" << pass << std::endl;
    all_ok &= pass;
  }
  all_ok &= check_all_ports("SVC_ON", 600, true);

  // Phase 3: Service RPC disable
  for (int i = 0; i < opts.num_cameras; ++i) {
    auto r = call_rpc(i, false);
    const bool pass = r && r->success() && !r->streaming();
    std::cout << "[CTRL_RPC] phase=SVC_OFF cam=" << i
              << " ok=" << pass << std::endl;
    all_ok &= pass;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  all_ok &= check_all_ports("SVC_OFF", 400, false);

  // Phase 4: Lease TTL renewal & auto-stop.
  for (int i = 0; i < opts.num_cameras; ++i) {
    auto r = call_rpc(i, true, 1200);
    const bool pass = r && r->success() && r->streaming() &&
                      r->remaining_lease_ms() > 0;
    std::cout << "[CTRL_RPC] phase=LEASE_ON cam=" << i << " ok=" << pass
              << " remaining_ms=" << (r ? r->remaining_lease_ms() : 0)
              << std::endl;
    all_ok &= pass;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  for (int i = 0; i < opts.num_cameras; ++i) {
    auto r = call_rpc(i, true, 1500);
    const bool pass = r && r->success() && r->streaming() &&
                      r->remaining_lease_ms() > 500;
    std::cout << "[CTRL_RPC] phase=LEASE_RENEW cam=" << i << " ok=" << pass
              << " remaining_ms=" << (r ? r->remaining_lease_ms() : 0)
              << std::endl;
    all_ok &= pass;
  }
  // Verify renewed lease stays active past the original 1200ms deadline.
  std::this_thread::sleep_for(std::chrono::milliseconds(900));
  all_ok &= check_all_ports("LEASE_RENEWED_ACTIVE", 300, true);
  // Wait past renewed 1500ms deadline without renewing and confirm auto-stop.
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  all_ok &= check_all_ports("LEASE_EXPIRED_OFF", 400, false);

  std::cout << "[CTRL_SUMMARY] all_ok=" << all_ok << std::endl;
  return all_ok ? 0 : 1;
}

}  // namespace

int main(int argc, char* argv[]) {
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);
  const Options opts = ParseArgs(argc, argv);
  if (opts.mode == "producer") return RunProducer(opts, argv[0]);
  if (opts.mode == "consumer") return RunConsumer(opts);
  if (opts.mode == "control_test") return RunControlTest(opts, argv[0]);
  std::cerr << "Unknown --mode=" << opts.mode << std::endl;
  return 2;
}
