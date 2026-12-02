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

#include "modules/drivers/gnss/stream/raw_stream.h"

#include <cmath>
#include <ctime>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"

#include "modules/drivers/gnss/proto/config.pb.h"

#include "cyber/cyber.h"
#include "modules/common/adapters/adapter_gflags.h"
#include "modules/common/util/message_util.h"
#include "modules/drivers/hal/stream/stream_factory.h"
#include "modules/drivers/hal/stream/tcp_stream.h"

namespace apollo {
namespace drivers {
namespace gnss {

using apollo::canbus::Chassis;

void switch_stream_status(const hal::Stream::Status &status,
                          StreamStatus_Type *report_status_type) {
  switch (status) {
    case hal::Stream::Status::CONNECTED:
      *report_status_type = StreamStatus::CONNECTED;
      break;

    case hal::Stream::Status::DISCONNECTED:
      *report_status_type = StreamStatus::DISCONNECTED;
      break;

    case hal::Stream::Status::ERROR:
    default:
      *report_status_type = StreamStatus::DISCONNECTED;
      break;
  }
}
std::string getLocalTimeFileStr(const std::string &gpsbin_folder) {
  time_t it = std::time(0);
  char local_time_char[64];
  std::tm time_tm;
  localtime_r(&it, &time_tm);

  std::strftime(local_time_char, sizeof(local_time_char), "%Y%m%d_%H%M%S",
                &time_tm);
  std::string local_time_str = local_time_char;
  ACHECK(cyber::common::EnsureDirectory(gpsbin_folder))
      << "gbsbin folder : " << gpsbin_folder << " create fail";
  std::string local_time_file_str =
      gpsbin_folder + "/" + local_time_str + ".bin";
  return local_time_file_str;
}

std::shared_ptr<hal::Stream> create_stream(const config::Stream &sd) {
  switch (sd.type_case()) {
    case config::Stream::kSerial:
      if (!sd.serial().has_device()) {
        AERROR << "Serial def has no device field.";
        return nullptr;
      }
      if (!sd.serial().has_baud_rate()) {
        AERROR << "Serial def has no baud_rate field. Use default baud rate "
               << sd.serial().baud_rate();
        return nullptr;
      }
      return hal::StreamFactory::CreateSerial(sd.serial().device(),
                                              sd.serial().baud_rate());

    case config::Stream::kTcp:
      if (!sd.tcp().has_address()) {
        AERROR << "tcp def has no address field.";
        return nullptr;
      }
      if (!sd.tcp().has_port()) {
        AERROR << "tcp def has no port field.";
        return nullptr;
      }
      return hal::StreamFactory::CreateTcp(
          sd.tcp().address(), static_cast<uint16_t>(sd.tcp().port()));

    case config::Stream::kUdp:
      if (!sd.udp().has_address()) {
        AERROR << "tcp def has no address field.";
        return nullptr;
      }
      if (!sd.udp().has_port()) {
        AERROR << "tcp def has no port field.";
        return nullptr;
      }
      return hal::StreamFactory::CreateUdp(
          sd.udp().address(), static_cast<uint16_t>(sd.udp().port()));

    case config::Stream::kNtrip:
      if (!sd.ntrip().has_address()) {
        AERROR << "ntrip def has no address field.";
        return nullptr;
      }
      if (!sd.ntrip().has_port()) {
        AERROR << "ntrip def has no port field.";
        return nullptr;
      }
      if (!sd.ntrip().has_mount_point()) {
        AERROR << "ntrip def has no mount point field.";
        return nullptr;
      }
      if (!sd.ntrip().has_user()) {
        AERROR << "ntrip def has no user field.";
        return nullptr;
      }
      if (!sd.ntrip().has_password()) {
        AERROR << "ntrip def has no passwd field.";
        return nullptr;
      }
      return hal::StreamFactory::CreateNtrip(
          sd.ntrip().address(), static_cast<uint16_t>(sd.ntrip().port()),
          sd.ntrip().mount_point(), sd.ntrip().user(), sd.ntrip().password(),
          sd.ntrip().timeout_s());
    default:
      return nullptr;
  }
}

RawStream::RawStream(const config::Config &config,
                     const std::shared_ptr<apollo::cyber::Node> &node)
    : config_(config), node_(node) {
  data_parser_ptr_.reset(new DataParser(config_, node_));
  rtcm_parser_ptr_.reset(new RtcmParser(config_, node_));
}

RawStream::~RawStream() {
  this->Logout();
  this->Disconnect();
  if (rtcm_stream_ != nullptr) {
    rtcm_stream_->close();
  }
  if (gpsbin_stream_ != nullptr) {
    gpsbin_stream_->close();
  }
  if (data_thread_ptr_ != nullptr && data_thread_ptr_->joinable()) {
    data_thread_ptr_->join();
  }
  if (rtk_thread_ptr_ != nullptr && rtk_thread_ptr_->joinable()) {
    rtk_thread_ptr_->join();
  }
}

bool RawStream::Init() {
  CHECK_NOTNULL(data_parser_ptr_);
  CHECK_NOTNULL(rtcm_parser_ptr_);
  if (config_.has_rtk_to() && config_.rtk_to().is_data_stream() &&
      config_.rtk_to().type_case() != config::Stream::kTcp) {
    AERROR << "Duplex rtk_to requires a TCP stream";
    return false;
  }

  if (!data_parser_ptr_->Init()) {
    AERROR << "Init data parser failed.";
    return false;
  }
  if (!rtcm_parser_ptr_->Init()) {
    AERROR << "Init rtcm parser failed.";
    return false;
  }
  stream_status_.set_ins_stream_type(StreamStatus::DISCONNECTED);
  stream_status_.set_rtk_stream_in_type(StreamStatus::DISCONNECTED);
  stream_status_.set_rtk_stream_out_type(StreamStatus::DISCONNECTED);
  stream_writer_ = node_->CreateWriter<StreamStatus>(FLAGS_stream_status_topic);

  common::util::FillHeader("gnss", &stream_status_);
  stream_writer_->Write(stream_status_);

  // Creates streams.
  std::shared_ptr<hal::Stream> s;
  if (!config_.has_data()) {
    AINFO << "Error: Config file must provide the data stream.";
    return false;
  }
  s = create_stream(config_.data());
  if (!s) {
    AERROR << "Failed to create data stream.";
    return false;
  }
  data_stream_ = s;
  data_stream_status_ = std::make_shared<Status>();

  if (config_.has_command()) {
    s = create_stream(config_.command());
    if (!s) {
      AERROR << "Failed to create command stream.";
      return false;
    }
    command_stream_ = s;
    command_stream_status_ = std::make_shared<Status>();
  } else {
    command_stream_ = data_stream_;
    command_stream_status_ = data_stream_status_;
  }

  if (config_.has_rtk_from()) {
    s = create_stream(config_.rtk_from());
    if (!s) {
      AERROR << "Failed to create rtk_from stream.";
      return false;
    }
    in_rtk_stream_ = s;

    if (config_.rtk_from().has_push_location()) {
      push_location_ = config_.rtk_from().push_location();
    }
    in_rtk_stream_status_ = std::make_shared<Status>();

    if (config_.has_rtk_dump_folder() && config_.rtk_dump_folder() != "") {
      const std::string rtcm_dump_file =
          getLocalTimeFileStr(config_.rtk_dump_folder());
      rtcm_stream_.reset(new std::ofstream(
          rtcm_dump_file, std::ios::app | std::ios::out | std::ios::binary));
    }

    if (config_.has_rtk_to()) {
      s = create_stream(config_.rtk_to());
      if (!s) {
        AERROR << "Failed to create rtk_to stream.";
        return false;
      }
      out_rtk_stream_ = s;
      out_rtk_stream_status_ = std::make_shared<Status>();
    } else {
      out_rtk_stream_ = data_stream_;
      out_rtk_stream_status_ = data_stream_status_;
    }

    if (config_.has_rtk_solution_type()) {
      if (config_.rtk_solution_type() ==
          config::Config::RTK_SOFTWARE_SOLUTION) {
        rtk_software_solution_ = true;
      }
    }
  }

  if (config_.login_commands().empty()) {
    AWARN << "No login_commands in config file.";
  }

  if (config_.logout_commands().empty()) {
    AWARN << "No logout_commands in config file.";
  }

  // connect and login
  if (!Connect()) {
    AERROR << "gnss driver connect failed.";
    return false;
  }

  if (!Login()) {
    AERROR << "gnss driver login failed.";
    return false;
  }

  if (config_.has_gpsbin_folder()) {
    const std::string gpsbin_file =
        getLocalTimeFileStr(config_.gpsbin_folder());
    gpsbin_stream_.reset(new std::ofstream(
        gpsbin_file, std::ios::app | std::ios::out | std::ios::binary));
  }
  stream_writer_ = node_->CreateWriter<StreamStatus>(FLAGS_stream_status_topic);
  raw_writer_ = node_->CreateWriter<RawData>(FLAGS_gnss_raw_data_topic);
  rtcm_writer_ = node_->CreateWriter<RawData>(FLAGS_rtcm_data_topic);
  cyber::ReaderConfig reader_config;
  reader_config.channel_name = FLAGS_gnss_raw_data_topic;
  reader_config.pending_queue_size = 100;
  gpsbin_reader_ = node_->CreateReader<RawData>(
      reader_config, [&](const std::shared_ptr<RawData> &raw_data) {
        GpsbinCallback(raw_data);
      });
  chassis_reader_ = node_->CreateReader<Chassis>(
      FLAGS_chassis_topic,
      [&](const std::shared_ptr<Chassis> &chassis) { chassis_ptr_ = chassis; });

  return true;
}

void RawStream::Start() {
  data_thread_ptr_.reset(new std::thread(&RawStream::DataSpin, this));
  rtk_thread_ptr_.reset(new std::thread(&RawStream::RtkSpin, this));
  if (config_.has_wheel_parameters()) {
    wheel_velocity_timer_.reset(new cyber::Timer(
        1000, [this]() { this->OnWheelVelocityTimer(); }, false));
    wheel_velocity_timer_->Start();
  }
}

void RawStream::OnWheelVelocityTimer() {
  if (chassis_ptr_ == nullptr) {
    AINFO << "No chassis message received";
    return;
  }
  auto latency_sec =
      cyber::Time::Now().ToSecond() - chassis_ptr_->header().timestamp_sec();
  auto latency_ms = std::lround(latency_sec * 1000);
  auto speed_cmps = std::lround(chassis_ptr_->speed_mps() * 100);
  auto cmd_wheelvelocity = absl::StrCat("WHEELVELOCITY ", latency_ms,
                                        " 100 0 0 0 0 0 ", speed_cmps, "\r\n");
  AINFO << "Write command: " << cmd_wheelvelocity;
  command_stream_->write(cmd_wheelvelocity);
}

bool RawStream::Connect() {
  if (data_stream_) {
    if (data_stream_->get_status() != hal::Stream::Status::CONNECTED) {
      if (!data_stream_->Connect()) {
        AERROR << "data stream connect failed.";
        return false;
      }
      data_stream_status_->status = hal::Stream::Status::CONNECTED;
      stream_status_.set_ins_stream_type(StreamStatus::CONNECTED);
    }
  }

  if (command_stream_) {
    if (command_stream_->get_status() != hal::Stream::Status::CONNECTED) {
      if (!command_stream_->Connect()) {
        AERROR << "command stream connect failed.";
        return false;
      }
      command_stream_status_->status = hal::Stream::Status::CONNECTED;
    }
  }

  if (in_rtk_stream_) {
    if (in_rtk_stream_->get_status() != hal::Stream::Status::CONNECTED) {
      if (!in_rtk_stream_->Connect()) {
        AERROR << "in rtk stream connect failed.";
      } else {
        in_rtk_stream_status_->status = hal::Stream::Status::CONNECTED;
        stream_status_.set_rtk_stream_in_type(StreamStatus::CONNECTED);
      }
    }
  } else {
    stream_status_.set_rtk_stream_in_type(StreamStatus::CONNECTED);
  }

  if (out_rtk_stream_) {
    if (out_rtk_stream_->get_status() != hal::Stream::Status::CONNECTED) {
      if (!out_rtk_stream_->Connect()) {
        AERROR << "out rtk stream connect failed.";
      } else {
        out_rtk_stream_status_->status = hal::Stream::Status::CONNECTED;
        stream_status_.set_rtk_stream_out_type(StreamStatus::CONNECTED);
      }
    }
  } else {
    stream_status_.set_rtk_stream_out_type(StreamStatus::CONNECTED);
  }
  return true;
}

bool RawStream::Disconnect() {
  if (data_stream_) {
    if (data_stream_->get_status() == hal::Stream::Status::CONNECTED) {
      if (!data_stream_->Disconnect()) {
        AERROR << "data stream disconnect failed.";
        return false;
      }
    }
  }

  if (command_stream_) {
    if (command_stream_->get_status() == hal::Stream::Status::CONNECTED) {
      if (!command_stream_->Disconnect()) {
        AERROR << "command stream disconnect failed.";
        return false;
      }
    }
  }
  if (in_rtk_stream_) {
    if (in_rtk_stream_->get_status() == hal::Stream::Status::CONNECTED) {
      if (!in_rtk_stream_->Disconnect()) {
        AERROR << "in rtk stream disconnect failed.";
        return false;
      }
    }
  }
  if (out_rtk_stream_) {
    if (out_rtk_stream_->get_status() == hal::Stream::Status::CONNECTED) {
      if (!out_rtk_stream_->Disconnect()) {
        AERROR << "out rtk stream disconnect failed.";
        return false;
      }
    }
  }

  return true;
}

bool RawStream::Login() {
  if (!command_stream_) {
    AERROR << "GNSS command stream is unavailable";
    return false;
  }
  std::vector<std::string> login_data(config_.login_commands().begin(),
                                      config_.login_commands().end());
  if (config_.has_wheel_parameters()) {
    login_data.push_back(config_.wheel_parameters());
  }
  command_stream_->RegisterLoginData(login_data);
  try {
    return command_stream_->Login();
  } catch (const std::runtime_error &e) {
    AERROR << "GNSS command login failed: " << e.what();
    return false;
  }
}

bool RawStream::Logout() {
  if (!command_stream_) {
    return config_.logout_commands().empty();
  }
  for (const auto &logout_command : config_.logout_commands()) {
    try {
      if (command_stream_->write(logout_command) != logout_command.size()) {
        AERROR << "Incomplete GNSS logout command";
        return false;
      }
    } catch (const std::runtime_error &e) {
      AERROR << "GNSS command logout failed: " << e.what();
      return false;
    }
  }
  return true;
}

void RawStream::StreamStatusCheck() {
  bool status_report = false;
  StreamStatus_Type report_stream_status;

  if (data_stream_ &&
      (data_stream_->get_status() != data_stream_status_->status)) {
    data_stream_status_->status = data_stream_->get_status();
    status_report = true;
    switch_stream_status(data_stream_status_->status, &report_stream_status);
    stream_status_.set_ins_stream_type(report_stream_status);
  }

  if (in_rtk_stream_ &&
      (in_rtk_stream_->get_status() != in_rtk_stream_status_->status)) {
    in_rtk_stream_status_->status = in_rtk_stream_->get_status();
    status_report = true;
    switch_stream_status(in_rtk_stream_status_->status, &report_stream_status);
    stream_status_.set_rtk_stream_in_type(report_stream_status);
  }

  if (out_rtk_stream_ &&
      (out_rtk_stream_->get_status() != out_rtk_stream_status_->status)) {
    out_rtk_stream_status_->status = out_rtk_stream_->get_status();
    status_report = true;
    switch_stream_status(out_rtk_stream_status_->status, &report_stream_status);
    stream_status_.set_rtk_stream_out_type(report_stream_status);
  }

  const double now = cyber::Time::Now().ToSecond();
  if (status_report || now - last_stream_status_time_ >= 1.0) {
    stream_status_.set_rtk_received_bytes(rtk_received_bytes_.load());
    stream_status_.set_rtk_forwarded_bytes(rtk_forwarded_bytes_.load());
    stream_status_.set_rtk_forward_errors(rtk_forward_errors_.load());
    common::util::FillHeader("gnss", &stream_status_);
    stream_writer_->Write(stream_status_);
    last_stream_status_time_ = now;
  }
}

void RawStream::DataSpin() {
  common::util::FillHeader("gnss", &stream_status_);
  stream_writer_->Write(stream_status_);
  while (cyber::OK()) {
    size_t length = data_stream_->read(buffer_, BUFFER_SIZE);
    if (length > 0) {
      std::shared_ptr<RawData> msg_pub = std::make_shared<RawData>();
      if (!msg_pub) {
        AERROR << "New data sting msg failed.";
        continue;
      }
      msg_pub->set_data(reinterpret_cast<const char *>(buffer_), length);
      raw_writer_->Write(msg_pub);
      data_parser_ptr_->ParseRawData(msg_pub->data());
      if (push_location_ &&
          !(config_.has_rtk_to() && config_.rtk_to().is_data_stream())) {
        PushGGA();
      }
    }
    if (push_location_ && out_rtk_stream_ && config_.has_rtk_to() &&
        config_.rtk_to().is_data_stream()) {
      size_t count = 0;
      try {
        std::lock_guard<std::mutex> lock(out_rtk_stream_mutex_);
        auto tcp = std::dynamic_pointer_cast<hal::TcpStream>(out_rtk_stream_);
        if (tcp && tcp->Readable(0)) {
          count = tcp->read(buffer_, BUFFER_SIZE);
        }
      } catch (const std::runtime_error &e) {
        AERROR_EVERY(20) << "Read duplex rtk_to failed: " << e.what();
      }
      if (count > 0) {
        PushGGAFromRtkTo(buffer_, count);
      }
    }
    StreamStatusCheck();
    // sleep a little to avoid overrun of the slow serial interface.
    cyber::Duration(0.001).Sleep();
  }
}

void RawStream::RtkSpin() {
  if (in_rtk_stream_ == nullptr) {
    return;
  }
  while (cyber::OK()) {
    size_t length = 0;
    try {
      length = in_rtk_stream_->read(buffer_rtk_, BUFFER_SIZE);
    } catch (std::runtime_error &e) {
      AERROR << "Read RTK stream failed: " << e.what()
             << ". Will retry reading next time. "
             << "Please check if the network connection is stable.";
    }
    if (length > 0) {
      rtk_received_bytes_.fetch_add(length);
      if (rtcm_stream_ != nullptr) {
        rtcm_stream_->write(reinterpret_cast<const char *>(buffer_rtk_),
                            length);
      }
      if (rtk_software_solution_) {
        PublishRtkData(length);
      } else {
        PublishRtkData(length);
        if (out_rtk_stream_ == nullptr) {
          continue;
        }
        const size_t ret = ForwardRtcm(buffer_rtk_, length);
        if (ret != length) {
          rtk_forward_errors_.fetch_add(1);
          AERROR << "Expect write out rtk stream bytes " << length
                 << " but got " << ret;
        }
      }
    }
    // Note: rtk server send data at a low frequency, sleep a little to release
    // cpu resources
    // TODO(All): Make this configurable or use a timer or use blocking read or
    // event driven read
    cyber::Duration(0.05).Sleep();
  }
}

size_t RawStream::ForwardRtcm(const uint8_t *data, size_t length) {
  size_t forwarded = 0;
  try {
    std::lock_guard<std::mutex> lock(out_rtk_stream_mutex_);
    while (forwarded < length) {
      const size_t written =
          out_rtk_stream_->write(data + forwarded, length - forwarded);
      if (written == 0 || written > length - forwarded) {
        break;
      }
      forwarded += written;
      rtk_forwarded_bytes_.fetch_add(written);
    }
  } catch (const std::runtime_error &e) {
    AERROR << "Forward RTK stream failed: " << e.what();
  }
  return forwarded;
}

void RawStream::PushGGAFromRtkTo(const uint8_t *data, size_t length) {
  if (!in_rtk_stream_) {
    AERROR << "Cannot forward GPGGA without an RTK input stream";
    return;
  }
  for (const auto &message : rtk_to_gpgga_parser_.Consume(data, length)) {
    try {
      if (in_rtk_stream_->write(message) != message.size()) {
        AERROR << "Incomplete GPGGA uplink";
      }
    } catch (const std::runtime_error &e) {
      AERROR << "GPGGA uplink failed: " << e.what();
    }
  }
}

void RawStream::PublishRtkData(const size_t length) {
  std::shared_ptr<RawData> rtk_msg = std::make_shared<RawData>();
  CHECK_NOTNULL(rtk_msg);
  rtk_msg->set_data(reinterpret_cast<const char *>(buffer_rtk_), length);
  rtcm_writer_->Write(rtk_msg);
  rtcm_parser_ptr_->ParseRtcmData(rtk_msg->data());
}

void RawStream::PushGGA() {
  CHECK_NOTNULL(data_parser_ptr_);
  CHECK_NOTNULL(in_rtk_stream_);

  auto pair = data_parser_ptr_->TryGetMessage(Parser::MessageType::GPGGA);
  if (!pair.has_value()) {
    AERROR << "GPGGA message is null.";
    return;
  }
  auto timestamp = pair.value().first;
  if (last_gpgga_timestamp_ == timestamp) {
    ADEBUG << "GPGGA message is the same as last one, skip pushing.";
    return;
  }
  last_gpgga_timestamp_ = timestamp;
  auto message = pair.value().second;

  AINFO_EVERY(10) << "Push gpgga.";
  in_rtk_stream_->write(message.data(), message.size());
}

void RawStream::GpsbinCallback(const std::shared_ptr<RawData const> &raw_data) {
  if (gpsbin_stream_ == nullptr) {
    return;
  }
  gpsbin_stream_->write(raw_data->data().c_str(), raw_data->data().size());
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
