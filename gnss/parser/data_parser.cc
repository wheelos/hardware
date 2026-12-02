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

#include "modules/drivers/gnss/parser/data_parser.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <proj.h>

#include "Eigen/Geometry"

#include "cyber/cyber.h"
#include "modules/common/adapters/adapter_gflags.h"
#include "modules/common/util/message_util.h"
#include "modules/common/util/proj_helper.h"
#include "modules/common/util/time_conversion.h"
#include "modules/drivers/gnss/parser/parser_factory.h"
#include "modules/drivers/gnss/util/util.h"

namespace apollo {
namespace drivers {
namespace gnss {

using ::apollo::localization::CorrectedImu;
using ::apollo::localization::Gps;

namespace {

// Using EPSG:4326 for WGS84 geographic is standard.
// Alternatively, could use "+proj=latlong +ellps=WGS84 +datum=WGS84" with
// proj_create
const char *WGS84_TEXT = "EPSG:4326";

template <typename Message>
bool HasValidMeasurementTime(const Message &message) {
  return message.has_measurement_time() &&
         std::isfinite(message.measurement_time()) &&
         message.measurement_time() > 0;
}

Eigen::Vector3d PositionEcef(const Gnss &position) {
  constexpr double a = 6378137.0;
  constexpr double e2 = 6.6943799901413165e-3;
  const double lat = position.position().lat() * M_PI / 180.0;
  const double lon = position.position().lon() * M_PI / 180.0;
  const double n = a / std::sqrt(1.0 - e2 * std::sin(lat) * std::sin(lat));
  const double h = position.position().height();
  return {(n + h) * std::cos(lat) * std::cos(lon),
          (n + h) * std::cos(lat) * std::sin(lon),
          (n * (1.0 - e2) + h) * std::sin(lat)};
}

Eigen::Vector3d VelocityEcef(const Gnss &position, const Gnss &velocity) {
  const double lat = position.position().lat() * M_PI / 180.0;
  const double lon = position.position().lon() * M_PI / 180.0;
  const Eigen::Vector3d east(-std::sin(lon), std::cos(lon), 0.0);
  const Eigen::Vector3d north(-std::sin(lat) * std::cos(lon),
                              -std::sin(lat) * std::sin(lon), std::cos(lat));
  const Eigen::Vector3d up(std::cos(lat) * std::cos(lon),
                           std::cos(lat) * std::sin(lon), std::sin(lat));
  return velocity.linear_velocity().x() * east +
         velocity.linear_velocity().y() * north +
         velocity.linear_velocity().z() * up;
}

}  // namespace

DataParser::DataParser(const config::Config &config,
                       const std::shared_ptr<apollo::cyber::Node> &node)
    : config_(config), node_(node) {
  proj_context_ = proj_context_create();
  if (!proj_context_) {
    AFATAL << "Failed to create PROJ context";
  }
  std::string proj_error;
  proj_transform_ = apollo::common::util::ProjHelper::CreateNormalizedCrsToCrs(
      proj_context_, WGS84_TEXT, config_.proj4_text(), &proj_error);
  if (!proj_transform_) {
    proj_context_destroy(proj_context_);
    proj_context_ = nullptr;
    AFATAL << proj_error;
  }
  const auto &novatel = config_.novatel_config();
  const bool project_axes =
      novatel.has_use_projected_frame()
          ? novatel.use_projected_frame()
          : novatel.receiver_model() == config::NovatelConfig::CGI230;
  if (project_axes) {
    map_projection_ = proj_create(proj_context_, config_.proj4_text().c_str());
    if (!map_projection_) {
      AERROR << "Cannot initialize GNSS map projection factors";
    }
  }

  gnss_status_.set_solution_status(0);
  gnss_status_.set_num_sats(0);
  gnss_status_.set_position_type(0);
  gnss_status_.set_solution_completed(false);
  ins_status_.set_type(InsStatus::INVALID);
}

// Destructor to clean up PROJ resources
DataParser::~DataParser() {
  proj_destroy(map_projection_);
  if (proj_transform_) {
    proj_destroy(proj_transform_);
    proj_transform_ = nullptr;
  }
  if (proj_context_) {
    proj_context_destroy(proj_context_);
    proj_context_ = nullptr;
  }
}

bool DataParser::Init() {
  // Check if PROJ initialization failed in constructor
  if (!proj_context_ || !proj_transform_) {
    AFATAL << "PROJ objects not initialized. Cannot proceed.";
    return false;
  }
  if ((config_.has_diagnostic_fixed_cooldown_s() &&
       !config_.has_diagnostic_max_position_gap_s()) ||
      (config_.has_diagnostic_fixed_cooldown_s() &&
       (!std::isfinite(config_.diagnostic_fixed_cooldown_s()) ||
        config_.diagnostic_fixed_cooldown_s() < 0.0)) ||
      (config_.has_diagnostic_max_position_gap_s() &&
       (!std::isfinite(config_.diagnostic_max_position_gap_s()) ||
        config_.diagnostic_max_position_gap_s() <= 0.0)) ||
      config_.has_diagnostic_baseline_length_m() !=
          config_.has_diagnostic_baseline_tolerance_m() ||
      (config_.has_diagnostic_baseline_length_m() &&
       (!std::isfinite(config_.diagnostic_baseline_length_m()) ||
        config_.diagnostic_baseline_length_m() <= 0.0 ||
        !std::isfinite(config_.diagnostic_baseline_tolerance_m()) ||
        config_.diagnostic_baseline_tolerance_m() <= 0.0)) ||
      (config_.has_diagnostic_max_observation_gap_s() &&
       (!std::isfinite(config_.diagnostic_max_observation_gap_s()) ||
        config_.diagnostic_max_observation_gap_s() <= 0.0)) ||
      (config_.has_diagnostic_min_position_satellites() &&
       config_.diagnostic_min_position_satellites() == 0) ||
      (config_.has_diagnostic_max_differential_age_s() &&
       (!std::isfinite(config_.diagnostic_max_differential_age_s()) ||
        config_.diagnostic_max_differential_age_s() <= 0.0)) ||
      (config_.has_diagnostic_max_position_velocity_residual_mps() &&
       (!std::isfinite(
            config_.diagnostic_max_position_velocity_residual_mps()) ||
        config_.diagnostic_max_position_velocity_residual_mps() <= 0.0)) ||
      config_.has_diagnostic_max_position_speed_mps() !=
          config_.has_diagnostic_max_position_accel_mps2() ||
      (config_.has_diagnostic_max_position_speed_mps() &&
       (!config_.has_diagnostic_max_position_gap_s() ||
        !std::isfinite(config_.diagnostic_max_position_speed_mps()) ||
        config_.diagnostic_max_position_speed_mps() <= 0.0 ||
        !std::isfinite(config_.diagnostic_max_position_accel_mps2()) ||
        config_.diagnostic_max_position_accel_mps2() <= 0.0))) {
    AERROR << "Incomplete or invalid GNSS diagnostic configuration";
    return false;
  }
  const auto &novatel = config_.novatel_config();
  if ((novatel.has_use_projected_frame()
           ? novatel.use_projected_frame()
           : novatel.receiver_model() == config::NovatelConfig::CGI230) &&
      !map_projection_) {
    AERROR << "GNSS projected frame requested but projection is unavailable";
    return false;
  }

  gnss_parser_ = ParserFactory::Create(config_);
  if (!gnss_parser_) {
    AERROR << "Cannot initialize GNSS parser for configured receiver";
    return false;
  }

  gnssstatus_writer_ = node_->CreateWriter<GnssStatus>(FLAGS_gnss_status_topic);
  insstatus_writer_ = node_->CreateWriter<InsStatus>(FLAGS_ins_status_topic);
  gnssbestpose_writer_ =
      node_->CreateWriter<GnssBestPose>(FLAGS_gnss_best_pose_topic);
  corrimu_writer_ = node_->CreateWriter<CorrectedImu>(FLAGS_imu_topic);
  insstat_writer_ = node_->CreateWriter<InsStat>(FLAGS_ins_stat_topic);
  gnssephemeris_writer_ =
      node_->CreateWriter<GnssEphemeris>(FLAGS_gnss_rtk_eph_topic);
  epochobservation_writer_ =
      node_->CreateWriter<EpochObservation>(FLAGS_gnss_rtk_obs_topic);
  heading_writer_ = node_->CreateWriter<Heading>(FLAGS_heading_topic);
  rawimu_writer_ = node_->CreateWriter<Imu>(FLAGS_raw_imu_topic);
  gps_writer_ = node_->CreateWriter<Gps>(FLAGS_gps_topic);
  velocity_writer_ = node_->CreateWriter<Gnss>(config_.gnss_velocity_topic());
  diagnostics_writer_ =
      node_->CreateWriter<GnssDiagnostics>(config_.gnss_diagnostics_topic());
  if (!velocity_writer_ || !diagnostics_writer_) {
    AERROR << "Cannot create GNSS velocity or diagnostics writer";
    return false;
  }

  // Fill and publish initial status
  common::util::FillHeader("gnss", &ins_status_);
  insstatus_writer_->Write(ins_status_);
  common::util::FillHeader("gnss", &gnss_status_);
  gnssstatus_writer_->Write(gnss_status_);

  AINFO << "Creating data parser of format: " << config_.data().format();
  init_flag_ = true;
  return true;
}

void DataParser::ParseRawData(const std::string &msg) {
  if (!init_flag_) {
    AERROR << "Data parser not init or PROJ initialization failed.";
    return;
  }

  gnss_parser_->AppendData(msg);
  auto messages = gnss_parser_->ParseAllMessages();

  for (const auto &[msg_type, msg_variant] : messages) {
    if (std::holds_alternative<Parser::RawDataPtr>(msg_variant)) {
      // Store raw byte messages. Currently only GPGGA is stored.
      // This is needed if raw NMEA strings are required elsewhere.
      if (msg_type == Parser::MessageType::GPGGA) {
        auto raw_ptr = std::get<Parser::RawDataPtr>(msg_variant);
        message_map_[Parser::MessageType::GPGGA].first =
            cyber::Time::Now().ToNanosecond();
        message_map_[Parser::MessageType::GPGGA].second = *raw_ptr;
      } else {
        // Handle other raw message types if needed, or ignore
        ADEBUG << "Received unhandled raw byte message type: "
               << static_cast<int>(msg_type);
      }
    } else if (std::holds_alternative<Parser::ProtoMessagePtr>(msg_variant)) {
      DispatchMessage(msg_type, std::get<Parser::ProtoMessagePtr>(msg_variant));
    } else {
      AERROR << "Unknown message type variant.";
    }
  }
}

void DataParser::CheckInsStatus(const std::shared_ptr<Ins> &ins) {
  if (ins == nullptr) {
    AERROR << "Received null Ins message";
    return;
  }

  if (UpdateInsStatus(ins->type(), cyber::Time::Now().ToSecond())) {
    common::util::FillHeader("gnss", &ins_status_);
    insstatus_writer_->Write(ins_status_);
  }
}

bool DataParser::UpdateInsStatus(Ins::Type type, double now) {
  if (ins_status_record_ == static_cast<uint32_t>(type) &&
      now - last_ins_status_publish_ts_ <= 1.0) {
    return false;
  }
  last_ins_status_publish_ts_ = now;
  ins_status_record_ = static_cast<uint32_t>(type);
  switch (type) {
    case Ins::GOOD:
      ins_status_.set_type(InsStatus::GOOD);
      break;
    case Ins::CONVERGING:
      ins_status_.set_type(InsStatus::CONVERGING);
      break;
    case Ins::INVALID:
    default:
      ins_status_.set_type(InsStatus::INVALID);
      break;
  }
  return true;
}

void DataParser::CheckGnssStatus(const std::shared_ptr<Gnss> &gnss) {
  // Update status always, publish is handled implicitly by Cyber writer if
  // needed. Could add logic here to only publish on status change if desired,
  // similar to CheckInsStatus
  if (gnss == nullptr) {
    AERROR << "Received null Gnss message";
    return;
  }
  if (!gnss->has_position_source() ||
      gnss->position_source() == Gnss::BEST_GNSS_POSITION) {
    auto diagnostics = PositionDiagnostics(*gnss);
    common::util::FillHeader("gnss", &diagnostics);
    diagnostics_writer_->Write(diagnostics);
    for (auto &event : DopplerDiagnostics(*gnss, true)) {
      common::util::FillHeader("gnss", &event);
      diagnostics_writer_->Write(event);
    }
  }
  // Velocity-only logs must not turn absent position status into SOL_COMPUTED.
  if (!gnss->has_solution_status() || !gnss->has_position_type()) {
    return;
  }

  gnss_status_.set_solution_status(
      static_cast<uint32_t>(gnss->solution_status()));
  gnss_status_.set_num_sats(static_cast<uint32_t>(gnss->num_sats()));
  gnss_status_.set_position_type(static_cast<uint32_t>(gnss->position_type()));

  if (static_cast<uint32_t>(gnss->solution_status()) == 0 &&
      (config_.data().format() != config::Stream::NOVATEL_BINARY ||
       gnss->has_position())) {
    gnss_status_.set_solution_completed(true);
  } else {
    gnss_status_.set_solution_completed(false);
  }
  common::util::FillHeader("gnss", &gnss_status_);
  gnssstatus_writer_->Write(gnss_status_);
}

std::vector<GnssDiagnostics> DataParser::DopplerDiagnostics(const Gnss &message,
                                                            bool is_position) {
  constexpr double kMatchSeconds = 0.001;
  constexpr size_t kMaxSamples = 64;
  std::vector<GnssDiagnostics> events;
  Gnss::VelocitySource selected_source = Gnss::VELOCITY_SOURCE_UNKNOWN;
  if (config_.diagnostic_doppler_velocity_source() ==
      config::Config::DOPPLER_SOURCE_BEST_GNSS) {
    selected_source = Gnss::BEST_GNSS_VELOCITY;
  } else if (config_.diagnostic_doppler_velocity_source() ==
             config::Config::DOPPLER_SOURCE_BEST) {
    selected_source = Gnss::BEST_VELOCITY;
  }
  if (selected_source == Gnss::VELOCITY_SOURCE_UNKNOWN) return events;
  if (is_position) {
    const auto &p = message.position();
    const bool valid =
        message.has_position_source() &&
        message.position_source() == Gnss::BEST_GNSS_POSITION &&
        HasValidMeasurementTime(message) && message.has_solution_status() &&
        message.solution_status() == 0 && message.has_position_type() &&
        message.position_type() != 0 &&
        (!message.has_type() || (message.type() != Gnss::INVALID &&
                                 message.type() != Gnss::PROPAGATED)) &&
        message.has_position() && p.has_lat() && p.has_lon() &&
        p.has_height() && std::isfinite(p.lat()) && std::abs(p.lat()) <= 90.0 &&
        std::isfinite(p.lon()) && std::abs(p.lon()) <= 180.0 &&
        std::isfinite(p.height());
    if (!valid ||
        message.measurement_time() <= diagnostic_doppler_position_high_water_) {
      if (HasValidMeasurementTime(message)) {
        diagnostic_doppler_position_high_water_ =
            std::max(diagnostic_doppler_position_high_water_,
                     message.measurement_time());
      }
      diagnostic_doppler_positions_.clear();
      return events;
    }
    diagnostic_doppler_position_high_water_ = message.measurement_time();
    diagnostic_doppler_positions_.push_back({message, false});
    if (diagnostic_doppler_positions_.size() > kMaxSamples)
      diagnostic_doppler_positions_.pop_front();
  } else {
    const auto &v = message.linear_velocity();
    const bool valid =
        message.has_velocity_source() &&
        message.velocity_source() == selected_source &&
        HasValidMeasurementTime(message) &&
        message.has_velocity_solution_status() &&
        message.velocity_solution_status() == 0 &&
        message.has_velocity_type() &&
        message.velocity_type() == DOPPLER_VELOCITY &&
        message.has_velocity_latency() &&
        std::isfinite(message.velocity_latency()) &&
        message.velocity_latency() >= 0.0 &&
        message.measurement_time() > message.velocity_latency() &&
        message.has_linear_velocity() && v.has_x() && v.has_y() && v.has_z() &&
        std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
    if (!valid) {
      if (message.has_velocity_source() &&
          message.velocity_source() == selected_source)
        diagnostic_doppler_velocities_.clear();
      return events;
    }
    const double time = message.measurement_time() - message.velocity_latency();
    for (auto it = diagnostic_doppler_velocities_.begin();
         it != diagnostic_doppler_velocities_.end(); ++it) {
      if (std::abs(it->measurement_time() - it->velocity_latency() - time) <
          kMatchSeconds) {
        diagnostic_doppler_velocities_.erase(it);
        break;
      }
    }
    diagnostic_doppler_velocities_.push_back(message);
    if (diagnostic_doppler_velocities_.size() > kMaxSamples)
      diagnostic_doppler_velocities_.pop_front();
  }
  if (!config_.has_diagnostic_max_position_gap_s()) return events;
  for (size_t i = 1; i < diagnostic_doppler_positions_.size(); ++i) {
    auto &current = diagnostic_doppler_positions_[i];
    const auto &previous = diagnostic_doppler_positions_[i - 1].position;
    const double dt =
        current.position.measurement_time() - previous.measurement_time();
    if (current.reported || dt <= 2.0 * kMatchSeconds ||
        dt > config_.diagnostic_max_position_gap_s())
      continue;
    const Gnss *v0 = nullptr;
    const Gnss *v1 = nullptr;
    for (const auto &velocity : diagnostic_doppler_velocities_) {
      const double t =
          velocity.measurement_time() - velocity.velocity_latency();
      if (std::abs(t - previous.measurement_time()) <= kMatchSeconds)
        v0 = &velocity;
      if (std::abs(t - current.position.measurement_time()) <= kMatchSeconds)
        v1 = &velocity;
    }
    if (!v0 || !v1 || v0 == v1) continue;
    const Eigen::Vector3d residual =
        (PositionEcef(current.position) - PositionEcef(previous)) / dt -
        (VelocityEcef(previous, *v0) + VelocityEcef(current.position, *v1)) /
            2.0;
    if (!residual.allFinite()) continue;
    GnssDiagnostics event;
    event.set_diagnostic_only(true);
    event.set_event(GnssDiagnostics::POSITION_VELOCITY);
    event.set_position_source(Gnss::BEST_GNSS_POSITION);
    event.set_velocity_source(selected_source);
    event.set_measurement_time(current.position.measurement_time());
    event.set_position_velocity_from_time(previous.measurement_time());
    event.set_position_velocity_residual_mps(residual.norm());
    const double lat = current.position.position().lat() * M_PI / 180.0;
    const double lon = current.position.position().lon() * M_PI / 180.0;
    const Eigen::Vector3d east(-std::sin(lon), std::cos(lon), 0.0);
    const Eigen::Vector3d north(-std::sin(lat) * std::cos(lon),
                                -std::sin(lat) * std::sin(lon), std::cos(lat));
    const Eigen::Vector3d up(std::cos(lat) * std::cos(lon),
                             std::cos(lat) * std::sin(lon), std::sin(lat));
    event.set_position_velocity_horizontal_residual_mps(
        std::hypot(residual.dot(east), residual.dot(north)));
    event.set_position_velocity_vertical_residual_mps(
        std::abs(residual.dot(up)));
    if (config_.has_diagnostic_max_position_velocity_residual_mps()) {
      const bool pass = residual.norm() <=
                        config_.diagnostic_max_position_velocity_residual_mps();
      event.set_position_velocity(pass ? GnssDiagnostics::PASS
                                       : GnssDiagnostics::FAIL);
      if (!pass) event.add_reasons("position_velocity_residual_exceeded");
    }
    current.reported = true;
    events.push_back(std::move(event));
  }
  return events;
}

GnssDiagnostics DataParser::PositionDiagnostics(const Gnss &position) {
  GnssDiagnostics result;
  result.set_diagnostic_only(true);
  result.set_event(GnssDiagnostics::POSITION);
  if (position.has_position_source()) {
    result.set_position_source(position.position_source());
  }
  if (!HasValidMeasurementTime(position)) {
    diagnostic_fixed_since_ = 0.0;
    diagnostic_kinematic_time_ = 0.0;
    diagnostic_previous_interval_s_ = 0.0;
    result.add_reasons("position_time_unknown");
    return result;
  }
  const double time = position.measurement_time();
  result.set_measurement_time(time);
  if (diagnostic_last_position_time_ > 0.0 &&
      time <= diagnostic_last_position_time_) {
    diagnostic_fixed_since_ = 0.0;
    diagnostic_kinematic_time_ = 0.0;
    diagnostic_previous_interval_s_ = 0.0;
    result.add_reasons("position_time_not_increasing");
    return result;
  }
  if (!position.has_solution_status() || !position.has_position_type()) {
    diagnostic_last_position_time_ = time;
    diagnostic_fixed_since_ = 0.0;
    diagnostic_kinematic_time_ = 0.0;
    diagnostic_previous_interval_s_ = 0.0;
    result.add_reasons("position_status_unknown");
    return result;
  }
  const bool valid =
      position.solution_status() == 0 && position.position_type() != 0 &&
      position.position_type() != PROPOGATED &&
      position.position_type() != DOPPLER_VELOCITY &&
      position.position_type() <=
          static_cast<uint32_t>(std::numeric_limits<int>::max()) &&
      SolutionType_IsValid(static_cast<int>(position.position_type())) &&
      (!position.has_type() || (position.type() != Gnss::INVALID &&
                                position.type() != Gnss::PROPAGATED)) &&
      position.has_position() && position.position().has_lat() &&
      position.position().has_lon() &&
      std::isfinite(position.position().lat()) &&
      std::isfinite(position.position().lon()) &&
      std::abs(position.position().lat()) <= 90.0 &&
      std::abs(position.position().lon()) <= 180.0;
  result.set_position_solution(valid ? GnssDiagnostics::PASS
                                     : GnssDiagnostics::FAIL);
  if (!valid) result.add_reasons("position_solution_invalid");
  if (position.has_num_sats() && position.num_sats() >= 0) {
    result.set_position_satellites_used(position.num_sats());
    if (position.has_num_sats_tracked()) {
      result.set_position_satellites_tracked(position.num_sats_tracked());
    }
    if (position.has_num_sats_multi()) {
      result.set_position_satellites_multi(position.num_sats_multi());
    }
    if (position.has_num_sats_primary()) {
      result.set_position_satellites_primary(position.num_sats_primary());
      const bool inconsistent = position.num_sats_primary() >
                                static_cast<uint32_t>(position.num_sats());
      result.set_position_primary_count_exceeds_used(inconsistent);
      if (inconsistent)
        result.add_reasons("position_primary_count_exceeds_used");
    }
    if (position.num_sats() == 0 || (position.has_satellite_counts_valid() &&
                                     !position.satellite_counts_valid())) {
      result.set_position_satellites(GnssDiagnostics::FAIL);
      result.add_reasons("position_satellite_count_invalid");
    } else if (config_.has_diagnostic_min_position_satellites()) {
      const bool enough = static_cast<uint32_t>(position.num_sats()) >=
                          config_.diagnostic_min_position_satellites();
      result.set_position_satellites(enough ? GnssDiagnostics::PASS
                                            : GnssDiagnostics::FAIL);
      if (!enough) result.add_reasons("position_satellite_count_low");
    }
  } else {
    result.add_reasons("position_satellite_count_unknown");
  }
  const auto type = position.position_type();
  const bool differential = type == PSRDIFF || type == L1_FLOAT ||
                            type == IONOFREE_FLOAT || type == NARROW_FLOAT ||
                            type == L1_INT || type == WIDE_INT ||
                            type == NARROW_INT || type == INS_PSRDIFF ||
                            type == INS_RTKFLOAT || type == INS_RTKFIXED;
  if (differential && position.has_differential_age()) {
    const double age = position.differential_age();
    if (std::isfinite(age)) result.set_differential_age_s(age);
    if (!std::isfinite(age) || age < 0.0) {
      result.set_differential_age_check(GnssDiagnostics::FAIL);
      result.add_reasons("differential_age_invalid");
    } else if (age > 0.0) {
      if (config_.has_diagnostic_max_differential_age_s()) {
        const bool current = age <= config_.diagnostic_max_differential_age_s();
        result.set_differential_age_check(current ? GnssDiagnostics::PASS
                                                  : GnssDiagnostics::FAIL);
        if (!current) result.add_reasons("differential_age_exceeded");
      }
    } else {
      result.add_reasons("differential_age_unknown");
    }
  } else if (differential) {
    result.add_reasons("differential_age_unknown");
  }
  if (valid && config_.has_diagnostic_max_position_speed_mps() &&
      config_.has_diagnostic_max_position_accel_mps2() &&
      config_.has_diagnostic_max_position_gap_s()) {
    proj_errno_reset(proj_transform_);
    const PJ_COORD projected =
        proj_trans(proj_transform_, PJ_FWD,
                   proj_coord(position.position().lon(),
                              position.position().lat(), 0.0, 0.0));
    if (proj_errno(proj_transform_) == 0 && std::isfinite(projected.xy.x) &&
        std::isfinite(projected.xy.y)) {
      const double dt = time - diagnostic_kinematic_time_;
      if (diagnostic_kinematic_time_ > 0.0 && dt > 0.0 &&
          dt <= config_.diagnostic_max_position_gap_s()) {
        const double ve = (projected.xy.x - diagnostic_position_e_) / dt;
        const double vn = (projected.xy.y - diagnostic_position_n_) / dt;
        const double speed = std::hypot(ve, vn);
        result.set_position_derived_speed_mps(speed);
        bool failed = speed > config_.diagnostic_max_position_speed_mps();
        if (diagnostic_previous_interval_s_ > 0.0) {
          const double accel = std::hypot(ve - diagnostic_velocity_e_,
                                          vn - diagnostic_velocity_n_) *
                               2.0 / (dt + diagnostic_previous_interval_s_);
          result.set_position_derived_accel_mps2(accel);
          failed =
              failed || accel > config_.diagnostic_max_position_accel_mps2();
        }
        if (failed) {
          result.set_position_kinematics(GnssDiagnostics::FAIL);
          result.add_reasons("position_kinematics_exceeded");
          diagnostic_previous_interval_s_ = 0.0;
        } else if (diagnostic_previous_interval_s_ > 0.0) {
          result.set_position_kinematics(GnssDiagnostics::PASS);
        }
        if (!failed) {
          diagnostic_velocity_e_ = ve;
          diagnostic_velocity_n_ = vn;
          diagnostic_previous_interval_s_ = dt;
          diagnostic_kinematic_time_ = time;
          diagnostic_position_e_ = projected.xy.x;
          diagnostic_position_n_ = projected.xy.y;
        }
      } else {
        diagnostic_previous_interval_s_ = 0.0;
        diagnostic_kinematic_time_ = time;
        diagnostic_position_e_ = projected.xy.x;
        diagnostic_position_n_ = projected.xy.y;
      }
    } else {
      diagnostic_kinematic_time_ = 0.0;
      diagnostic_previous_interval_s_ = 0.0;
      result.add_reasons("position_projection_failed");
    }
  } else {
    diagnostic_kinematic_time_ = 0.0;
    diagnostic_previous_interval_s_ = 0.0;
  }
  const bool fixed = valid && (type == L1_INT || type == WIDE_INT ||
                               type == NARROW_INT || type == INS_RTKFIXED);
  const bool configured =
      config_.has_diagnostic_fixed_cooldown_s() &&
      config_.has_diagnostic_max_position_gap_s() &&
      std::isfinite(config_.diagnostic_fixed_cooldown_s()) &&
      config_.diagnostic_fixed_cooldown_s() >= 0.0 &&
      std::isfinite(config_.diagnostic_max_position_gap_s()) &&
      config_.diagnostic_max_position_gap_s() > 0.0;
  if (!configured) {
    diagnostic_fixed_since_ = 0.0;
    result.add_reasons("fixed_cooldown_unconfigured");
  } else if (!fixed) {
    diagnostic_fixed_since_ = 0.0;
    result.set_fixed_cooldown(GnssDiagnostics::FAIL);
    result.add_reasons("not_fixed");
  } else {
    if (diagnostic_last_position_time_ <= 0.0 ||
        time - diagnostic_last_position_time_ >
            config_.diagnostic_max_position_gap_s() ||
        diagnostic_fixed_since_ <= 0.0) {
      diagnostic_fixed_since_ = time;
    }
    if (time - diagnostic_fixed_since_ >=
        config_.diagnostic_fixed_cooldown_s()) {
      result.set_fixed_cooldown(GnssDiagnostics::PASS);
    } else {
      result.set_fixed_cooldown(GnssDiagnostics::FAIL);
      result.add_reasons("fixed_cooldown_in_progress");
    }
  }
  diagnostic_last_position_time_ = time;
  return result;
}

GnssDiagnostics DataParser::HeadingDiagnostics(const Heading &heading) const {
  GnssDiagnostics result;
  result.set_diagnostic_only(true);
  result.set_event(GnssDiagnostics::HEADING);
  if (!HasValidMeasurementTime(heading)) {
    result.add_reasons("heading_time_unknown");
    return result;
  }
  result.set_measurement_time(heading.measurement_time());
  if (heading.has_position_type()) {
    result.set_heading_position_type(heading.position_type());
  }
  if (heading.has_baseline_length() &&
      std::isfinite(heading.baseline_length())) {
    result.set_heading_baseline_m(heading.baseline_length());
  }
  if (heading.has_heading_std_dev() &&
      std::isfinite(heading.heading_std_dev()) &&
      heading.heading_std_dev() >= 0.0) {
    result.set_heading_std_dev_deg(heading.heading_std_dev());
  }
  if (!heading.has_solution_status() || !heading.has_heading() ||
      !std::isfinite(heading.heading())) {
    result.add_reasons("heading_status_unknown");
    return result;
  }
  result.set_heading_solution(heading.solution_status() == 0 &&
                                      heading.heading() >= 0.0 &&
                                      heading.heading() < 360.0
                                  ? GnssDiagnostics::PASS
                                  : GnssDiagnostics::FAIL);
  if (result.heading_solution() == GnssDiagnostics::FAIL) {
    result.add_reasons("heading_solution_invalid");
  }
  if (!config_.has_diagnostic_baseline_length_m() ||
      !config_.has_diagnostic_baseline_tolerance_m() ||
      !std::isfinite(config_.diagnostic_baseline_length_m()) ||
      config_.diagnostic_baseline_length_m() <= 0.0 ||
      !std::isfinite(config_.diagnostic_baseline_tolerance_m()) ||
      config_.diagnostic_baseline_tolerance_m() <= 0.0 ||
      !heading.has_baseline_length() ||
      !std::isfinite(heading.baseline_length())) {
    result.add_reasons("baseline_unknown");
    return result;
  }
  const bool valid = std::abs(heading.baseline_length() -
                              config_.diagnostic_baseline_length_m()) <=
                     config_.diagnostic_baseline_tolerance_m();
  result.set_baseline(valid ? GnssDiagnostics::PASS : GnssDiagnostics::FAIL);
  if (!valid) result.add_reasons("baseline_out_of_tolerance");
  return result;
}

GnssDiagnostics DataParser::ObservationDiagnostics(
    const EpochObservation &observation) {
  GnssDiagnostics result;
  result.set_diagnostic_only(true);
  result.set_event(GnssDiagnostics::ROVER_OBSERVATION);
  if (!observation.has_receiver_id() || observation.receiver_id() != 0) {
    result.add_reasons("not_rover_observation");
    return result;
  }
  if (observation.has_gnss_time_type() &&
      observation.gnss_time_type() == GPS_TIME && observation.has_gnss_week() &&
      observation.has_gnss_second_s() &&
      std::isfinite(observation.gnss_second_s()) &&
      observation.gnss_second_s() >= 0.0 &&
      observation.gnss_second_s() < 604800.0) {
    result.set_measurement_time(common::util::GpsToUnixSeconds(
        observation.gnss_week() * 604800.0 + observation.gnss_second_s()));
  } else {
    result.add_reasons("observation_time_unknown");
  }
  if (observation.has_input_signal_count()) {
    result.set_decoder_input_signals(observation.input_signal_count());
  }
  if (observation.has_omitted_signal_count()) {
    result.set_decoder_omitted_signals(observation.omitted_signal_count());
  }
  std::vector<double> cn0;
  std::map<std::pair<int, uint32_t>, PrimarySignal> current;
  for (const auto &satellite : observation.sat_obs()) {
    if (!satellite.has_sat_sys() || !satellite.has_sat_prn()) continue;
    GnssBandID primary = BAND_UNKNOWN;
    switch (satellite.sat_sys()) {
      case GPS_SYS:
        primary = GPS_L1;
        break;
      case BDS_SYS:
        primary = BDS_B1;
        break;
      case GLO_SYS:
        primary = GLO_G1;
        break;
      case GAL_SYS:
        primary = GAL_E1;
        break;
      case QZS_SYS:
        primary = QZS_L1;
        break;
      case SBAS_SYS:
        primary = SBAS_L1;
        break;
      default:
        break;
    }
    double best = -1.0;
    const BandObservation *selected = nullptr;
    for (const auto &band : satellite.band_obs()) {
      if (primary != BAND_UNKNOWN && band.has_band_id() &&
          band.band_id() == primary && band.has_snr() &&
          std::isfinite(band.snr()) && band.snr() >= 30.0) {
        if (band.snr() > best) {
          best = band.snr();
          selected = &band;
        }
      }
    }
    if (selected) {
      cn0.push_back(best);
      current[{static_cast<int>(satellite.sat_sys()), satellite.sat_prn()}] =
          PrimarySignal{
              selected->has_signal_code() ? selected->signal_code() : "",
              selected->has_loss_lock_index(), selected->loss_lock_index()};
    }
  }
  result.set_rover_primary_valid_satellites(cn0.size());
  if (!cn0.empty()) {
    std::sort(cn0.begin(), cn0.end(), std::greater<double>());
    const size_t n = std::min<size_t>(8, cn0.size());
    result.set_rover_primary_cn0_top8_median_dbhz(
        (cn0[(n - 1) / 2] + cn0[n / 2]) / 2.0);
  }
  if (result.has_measurement_time() &&
      config_.has_diagnostic_max_observation_gap_s()) {
    const double time = result.measurement_time();
    const double dt = time - diagnostic_last_observation_time_;
    if (diagnostic_last_observation_time_ > 0.0 && dt <= 0.0) {
      diagnostic_primary_signals_.clear();
      result.add_reasons("observation_time_not_increasing");
      return result;
    }
    if (diagnostic_last_observation_time_ > 0.0 && dt > 0.0 &&
        dt <= config_.diagnostic_max_observation_gap_s() &&
        !diagnostic_primary_signals_.empty()) {
      size_t retained = 0;
      size_t comparable = 0;
      size_t slips = 0;
      for (const auto &entry : diagnostic_primary_signals_) {
        const auto found = current.find(entry.first);
        if (found == current.end()) continue;
        ++retained;
        if (!entry.second.code.empty() &&
            entry.second.code == found->second.code && entry.second.has_lli &&
            found->second.has_lli) {
          ++comparable;
          if (found->second.lli & 1u) ++slips;
        }
      }
      result.set_rover_primary_retention_fraction(
          static_cast<double>(retained) / diagnostic_primary_signals_.size());
      result.set_rover_primary_lli_comparable_signals(comparable);
      if (comparable > 0) {
        result.set_rover_primary_lli_slip_fraction(static_cast<double>(slips) /
                                                   comparable);
      }
    }
    diagnostic_last_observation_time_ = time;
    diagnostic_primary_signals_ = std::move(current);
  } else {
    diagnostic_primary_signals_.clear();
  }
  result.add_reasons("signal_quality_thresholds_unconfigured");
  return result;
}

void DataParser::DispatchMessage(Parser::MessageType type,
                                 const Parser::ProtoMessagePtr &msg_ptr) {
  CHECK_NOTNULL(msg_ptr);
  switch (type) {
    case Parser::MessageType::GNSS:
      CheckGnssStatus(std::dynamic_pointer_cast<Gnss>(msg_ptr));
      break;
    case Parser::MessageType::GNSS_VELOCITY:
      PublishVelocity(msg_ptr);
      break;
    case Parser::MessageType::GNSS_DIAGNOSTIC: {
      const auto diagnostic =
          std::dynamic_pointer_cast<GnssDiagnostics>(msg_ptr);
      if (!diagnostic) {
        AERROR << "Invalid GNSS diagnostic message";
        break;
      }
      common::util::FillHeader("gnss", diagnostic.get());
      diagnostics_writer_->Write(*diagnostic);
      break;
    }
    case Parser::MessageType::BEST_GNSS_POS:
      PublishBestpos(msg_ptr);
      break;
    case Parser::MessageType::IMU:
      PublishImu(msg_ptr);
      break;
    case Parser::MessageType::INS:
      CheckInsStatus(std::dynamic_pointer_cast<Ins>(msg_ptr));
      if (const auto ins = std::dynamic_pointer_cast<Ins>(msg_ptr);
          ins && ins->has_linear_acceleration() &&
          ins->has_angular_velocity()) {
        PublishCorrimu(msg_ptr);
      }
      PublishOdometry(msg_ptr);
      break;
    case Parser::MessageType::CORRECTED_IMU:
      PublishCorrimu(msg_ptr);
      break;
    case Parser::MessageType::INS_STAT:
      PublishInsStat(msg_ptr);
      break;
    case Parser::MessageType::BDSEPHEMERIDES:
    case Parser::MessageType::GPSEPHEMERIDES:
    case Parser::MessageType::GLOEPHEMERIDES:
    case Parser::MessageType::EPHEMERIDES:
      PublishEphemeris(msg_ptr);
      break;
    case Parser::MessageType::OBSERVATION:
      PublishObservation(msg_ptr);
      break;
    case Parser::MessageType::HEADING:
      PublishHeading(msg_ptr);
      break;
    default:
      ADEBUG << "Received unhandled Protobuf message type: "
             << static_cast<int>(type);
      break;
  }
}

void DataParser::PublishVelocity(const Parser::ProtoMessagePtr &msg_ptr) {
  const auto velocity = std::dynamic_pointer_cast<Gnss>(msg_ptr);
  if (!velocity) {
    AERROR << "Invalid GNSS velocity message";
    return;
  }
  common::util::FillHeader("gnss", velocity.get());
  velocity_writer_->Write(*velocity);
  for (auto &event : DopplerDiagnostics(*velocity, false)) {
    common::util::FillHeader("gnss", &event);
    diagnostics_writer_->Write(event);
  }
}

void DataParser::PublishInsStat(const Parser::ProtoMessagePtr &msg_ptr) {
  // Get the underlying protobuf message
  auto ins_stat_ptr = std::dynamic_pointer_cast<InsStat>(msg_ptr);
  if (!ins_stat_ptr) {
    AERROR << "Failed to cast message to InsStat";
    return;
  }
  if (!HasValidMeasurementTime(*ins_stat_ptr)) {
    AERROR << "Cannot publish INS status without a valid measurement time";
    return;
  }
  common::util::FillHeader("gnss", ins_stat_ptr.get());
  insstat_writer_->Write(ins_stat_ptr);
}

void DataParser::PublishBestpos(const Parser::ProtoMessagePtr &msg_ptr) {
  // Get the underlying protobuf message
  auto bestpos_ptr = std::dynamic_pointer_cast<GnssBestPose>(msg_ptr);
  if (!bestpos_ptr) {
    AERROR << "Failed to cast message to GnssBestPose";
    return;
  }
  if (!HasValidMeasurementTime(*bestpos_ptr)) {
    AERROR
        << "Cannot publish GNSS best position without a valid measurement time";
    return;
  }
  // Create message directly and publish
  common::util::FillHeader("gnss", bestpos_ptr.get());
  gnssbestpose_writer_->Write(bestpos_ptr);
}

void DataParser::PublishImu(const Parser::ProtoMessagePtr &msg_ptr) {
  auto imu_in = std::dynamic_pointer_cast<Imu>(msg_ptr);
  if (!imu_in) {
    AERROR << "Failed to cast message to Imu";
    return;
  }
  if (!HasValidMeasurementTime(*imu_in)) {
    AERROR << "Cannot publish IMU without a valid measurement time";
    return;
  }
  auto raw_imu_out = std::make_shared<Imu>(*imu_in);
  if (config_.data().format() == config::Stream::NOVATEL_BINARY) {
    // NovatelParser already returns FLU, as required by sensor_msgs/imu.proto.
    common::util::FillHeader("gnss", raw_imu_out.get());
    rawimu_writer_->Write(raw_imu_out);
    return;
  }

  // Preserve the existing transform for other receiver parsers.
  raw_imu_out->mutable_linear_acceleration()->set_x(
      -imu_in->linear_acceleration().y());
  raw_imu_out->mutable_linear_acceleration()->set_y(
      imu_in->linear_acceleration().x());
  raw_imu_out->mutable_linear_acceleration()->set_z(
      imu_in->linear_acceleration().z());
  raw_imu_out->mutable_angular_velocity()->set_x(
      -imu_in->angular_velocity().y());
  raw_imu_out->mutable_angular_velocity()->set_y(
      imu_in->angular_velocity().x());
  raw_imu_out->mutable_angular_velocity()->set_z(
      imu_in->angular_velocity().z());

  common::util::FillHeader("gnss", raw_imu_out.get());
  rawimu_writer_->Write(raw_imu_out);
}

void DataParser::PublishOdometry(const Parser::ProtoMessagePtr &msg_ptr) {
  auto ins = std::dynamic_pointer_cast<Ins>(msg_ptr);
  if (!ins) {
    AERROR << "Failed to cast message to Ins for Odometry";
    return;
  }
  if (!ins->has_position() || !ins->has_euler_angles() ||
      !HasValidMeasurementTime(*ins)) {
    AERROR << "Cannot publish odometry without a timed PVA solution";
    return;
  }
  auto gps = std::make_shared<Gps>();
  common::util::FillHeader("gnss", gps.get());
  if (FillOdometry(*ins, gps.get())) {
    gps_writer_->Write(gps);
  }
}

bool DataParser::GridFactors(const Ins &ins, double *angle, double *east_scale,
                             double *north_scale) {
  *angle = 0.0;
  *east_scale = 1.0;
  *north_scale = 1.0;
  if (!map_projection_) return true;
  if (!ins.has_position()) return false;
  proj_errno_reset(map_projection_);
  const auto factors = proj_factors(
      map_projection_, proj_coord(ins.position().lon() * kDegToRad,
                                  ins.position().lat() * kDegToRad, 0, 0));
  if (proj_errno(map_projection_) != 0 ||
      !std::isfinite(factors.meridian_convergence) ||
      !std::isfinite(factors.parallel_scale) ||
      !std::isfinite(factors.meridional_scale)) {
    AERROR << "Cannot compute GNSS map projection factors";
    return false;
  }
  *angle = factors.meridian_convergence;
  *east_scale = factors.parallel_scale;
  *north_scale = factors.meridional_scale;
  return true;
}

bool DataParser::FillOdometry(const Ins &ins, Gps *gps) {
  if (!gps || !ins.has_position() || !ins.has_euler_angles() ||
      !ins.has_linear_velocity() || !HasValidMeasurementTime(ins)) {
    AERROR << "GNSS PVA is incomplete";
    return false;
  }
  for (const double value :
       {ins.position().lon(), ins.position().lat(), ins.position().height(),
        ins.euler_angles().x(), ins.euler_angles().y(), ins.euler_angles().z(),
        ins.linear_velocity().x(), ins.linear_velocity().y(),
        ins.linear_velocity().z()}) {
    if (!std::isfinite(value)) {
      AERROR << "Non-finite GNSS PVA";
      return false;
    }
  }
  double grid_angle, east_scale, north_scale;
  if (!GridFactors(ins, &grid_angle, &east_scale, &north_scale)) return false;
  proj_errno_reset(proj_transform_);
  const PJ_COORD dst =
      proj_trans(proj_transform_, PJ_FWD,
                 proj_coord(ins.position().lon(), ins.position().lat(), 0, 0));
  if (proj_errno(proj_transform_) != 0 || !std::isfinite(dst.xy.x) ||
      !std::isfinite(dst.xy.y)) {
    AERROR << "GNSS coordinate projection failed";
    return false;
  }
  gps->set_measurement_time(ins.measurement_time());
  auto *gps_msg = gps->mutable_localization();
  gps_msg->mutable_position()->set_x(dst.xy.x);
  gps_msg->mutable_position()->set_y(dst.xy.y);
  gps_msg->mutable_position()->set_z(ins.position().height());

  Eigen::Quaterniond q =
      Eigen::AngleAxisd(ins.euler_angles().z() - 90 * kDegToRad + grid_angle,
                        Eigen::Vector3d::UnitZ()) *
      Eigen::AngleAxisd(-ins.euler_angles().y(), Eigen::Vector3d::UnitX()) *
      Eigen::AngleAxisd(ins.euler_angles().x(), Eigen::Vector3d::UnitY());

  gps_msg->mutable_orientation()->set_qx(q.x());
  gps_msg->mutable_orientation()->set_qy(q.y());
  gps_msg->mutable_orientation()->set_qz(q.z());
  gps_msg->mutable_orientation()->set_qw(q.w());

  const double east = ins.linear_velocity().x() * east_scale;
  const double north = ins.linear_velocity().y() * north_scale;
  gps_msg->mutable_linear_velocity()->set_x(east * std::cos(grid_angle) -
                                            north * std::sin(grid_angle));
  gps_msg->mutable_linear_velocity()->set_y(east * std::sin(grid_angle) +
                                            north * std::cos(grid_angle));
  gps_msg->mutable_linear_velocity()->set_z(ins.linear_velocity().z());
  return true;
}

void DataParser::PublishCorrimu(const Parser::ProtoMessagePtr &msg_ptr) {
  auto ins = std::dynamic_pointer_cast<Ins>(msg_ptr);
  if (!ins) {
    AERROR << "Failed to cast message to Ins for Corrimu";
    return;
  }
  if (!HasValidMeasurementTime(*ins)) {
    AERROR << "Cannot publish corrected IMU without a valid measurement time";
    return;
  }
  // Create a *new* CorrectedImu message
  auto imu = std::make_shared<CorrectedImu>();
  const double measurement_time = ins->measurement_time();
  common::util::FillHeader("gnss", imu.get());
  imu->set_measurement_time(measurement_time);

  auto *imu_msg = imu->mutable_imu();

  // The legacy CorrectedImu consumer rotates RFU vectors with Pose's
  // RFU -> ENU quaternion. Raw Imu remains FLU on its separate topic.
  imu_msg->mutable_linear_acceleration()->set_x(
      -ins->linear_acceleration().y());
  imu_msg->mutable_linear_acceleration()->set_y(ins->linear_acceleration().x());
  imu_msg->mutable_linear_acceleration()->set_z(ins->linear_acceleration().z());
  imu_msg->mutable_angular_velocity()->set_x(-ins->angular_velocity().y());
  imu_msg->mutable_angular_velocity()->set_y(ins->angular_velocity().x());
  imu_msg->mutable_angular_velocity()->set_z(ins->angular_velocity().z());

  if (ins->has_euler_angles()) {
    double grid_angle, east_scale, north_scale;
    if (!GridFactors(*ins, &grid_angle, &east_scale, &north_scale)) return;
    imu_msg->mutable_euler_angles()->set_x(ins->euler_angles().x());
    imu_msg->mutable_euler_angles()->set_y(-ins->euler_angles().y());
    imu_msg->mutable_euler_angles()->set_z(ins->euler_angles().z() -
                                           90 * kDegToRad + grid_angle);
  }

  corrimu_writer_->Write(imu);
}

void DataParser::PublishEphemeris(const Parser::ProtoMessagePtr &msg_ptr) {
  auto eph_ptr = std::dynamic_pointer_cast<GnssEphemeris>(msg_ptr);
  if (!eph_ptr) {
    AERROR << "Failed to cast message to GnssEphemeris";
    return;
  }
  gnssephemeris_writer_->Write(eph_ptr);  // Use const& overload
}

void DataParser::PublishObservation(const Parser::ProtoMessagePtr &msg_ptr) {
  // Get the underlying protobuf message
  auto observation_ptr = std::dynamic_pointer_cast<EpochObservation>(msg_ptr);
  if (!observation_ptr) {
    AERROR << "Failed to cast message to EpochObservation";
    return;
  }
  if (observation_ptr->has_receiver_id() &&
      observation_ptr->receiver_id() == 0) {
    auto diagnostics = ObservationDiagnostics(*observation_ptr);
    common::util::FillHeader("gnss", &diagnostics);
    diagnostics_writer_->Write(diagnostics);
  }
  // Create message directly and publish
  // Observation message often doesn't have standard header, but can fill if
  // needed common::util::FillHeader("gnss", &observation);
  epochobservation_writer_->Write(observation_ptr);
}

void DataParser::PublishHeading(const Parser::ProtoMessagePtr &msg_ptr) {
  // Get the underlying protobuf message
  auto heading_ptr = std::dynamic_pointer_cast<Heading>(msg_ptr);
  if (!heading_ptr) {
    AERROR << "Failed to cast message to Heading";
    return;
  }
  auto diagnostics = HeadingDiagnostics(*heading_ptr);
  common::util::FillHeader("gnss", &diagnostics);
  diagnostics_writer_->Write(diagnostics);
  if (!HasValidMeasurementTime(*heading_ptr)) {
    AERROR << "Cannot publish heading without a valid measurement time";
    return;
  }
  // Create message directly and publish
  common::util::FillHeader("gnss", heading_ptr.get());
  heading_writer_->Write(heading_ptr);  // Use const& overload
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
