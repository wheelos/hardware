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

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <proj.h>

#include "modules/drivers/gnss/proto/config.pb.h"
#include "modules/drivers/gnss/proto/gnss_status.pb.h"
#include "wheelos_msgs/localization_msgs/gps.pb.h"
#include "wheelos_msgs/localization_msgs/imu.pb.h"
#include "wheelos_msgs/sensor_msgs/gnss.pb.h"
#include "wheelos_msgs/sensor_msgs/gnss_best_pose.pb.h"
#include "wheelos_msgs/sensor_msgs/gnss_raw_observation.pb.h"
#include "wheelos_msgs/sensor_msgs/heading.pb.h"
#include "wheelos_msgs/sensor_msgs/imu.pb.h"
#include "wheelos_msgs/sensor_msgs/ins.pb.h"

#include "cyber/cyber.h"
#include "modules/drivers/gnss/parser/parser.h"

namespace apollo {
namespace drivers {
namespace gnss {

class DataParser {
 public:
  // MessageMap is used to store raw byte messages like GPGGA
  // uint64_t is used as a timestamp (in nanoseconds) for the message,
  // std::vector<uint8_t> is used to hold the raw data.
  // Note: TryGetMessage is marked thread unsafe. Access to this map
  // might need synchronization depending on usage context.
  using MessageMap =
      std::unordered_map<Parser::MessageType,
                         std::pair<uint64_t, std::vector<uint8_t>>>;

  DataParser(const config::Config& config,
             const std::shared_ptr<apollo::cyber::Node>& node);

  // Destructor to release PROJ resources
  ~DataParser();

  // Initializes the parser and writers. Returns true on success.
  bool Init();

  // Parses raw data string. Assumes msg contains data from the GNSS/IMU device.
  void ParseRawData(const std::string& msg);

  // Get the parsed raw message data for a specific type.
  // Currently only used for raw GPGGA data.
  // Thread unsafe - direct access to message_map_.
  [[nodiscard]] std::optional<std::pair<uint64_t, std::vector<uint8_t>>>
  TryGetMessage(const Parser::MessageType& type) const {
    if (auto it = message_map_.find(type); it != message_map_.end()) {
      return it->second;
    }
    return std::nullopt;
  }

 private:
  friend class DataParserTest;
  bool GridFactors(const Ins& ins, double* angle, double* east_scale,
                   double* north_scale);
  bool FillOdometry(const Ins& ins, apollo::localization::Gps* gps);
  bool UpdateInsStatus(Ins::Type type, double now);
  GnssDiagnostics PositionDiagnostics(const Gnss& position);
  GnssDiagnostics HeadingDiagnostics(const Heading& heading) const;
  GnssDiagnostics ObservationDiagnostics(const EpochObservation& observation);
  std::vector<GnssDiagnostics> DopplerDiagnostics(const Gnss& message,
                                                  bool is_position);
  // Dispatches parsed Protobuf messages to the appropriate handling function.
  void DispatchMessage(Parser::MessageType type,
                       const Parser::ProtoMessagePtr& msg_ptr);

  // Publishes specific message types. Using const& or passing by value/rvalue
  // where possible to avoid unnecessary shared_ptr creation for messages
  // not requiring shared ownership within this class.
  void PublishInsStat(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishOdometry(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishCorrimu(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishImu(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishBestpos(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishEphemeris(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishObservation(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishHeading(const Parser::ProtoMessagePtr& msg_ptr);
  void PublishVelocity(const Parser::ProtoMessagePtr& msg_ptr);

  // Checks and updates internal status based on Ins message.
  void CheckInsStatus(const std::shared_ptr<Ins>& ins);

  // Checks and updates internal status based on Gnss message.
  void CheckGnssStatus(const std::shared_ptr<Gnss>& gnss);

  bool init_flag_ = false;
  config::Config config_;
  // Use gnss parser to parse data, which will call different hardware parsers
  std::unique_ptr<Parser> gnss_parser_;

  GnssStatus gnss_status_;
  InsStatus ins_status_;
  uint32_t ins_status_record_ = static_cast<uint32_t>(0);
  double last_ins_status_publish_ts_ = 0.0;
  double diagnostic_last_position_time_ = 0.0;
  double diagnostic_fixed_since_ = 0.0;
  double diagnostic_kinematic_time_ = 0.0;
  double diagnostic_position_e_ = 0.0;
  double diagnostic_position_n_ = 0.0;
  double diagnostic_previous_interval_s_ = 0.0;
  double diagnostic_velocity_e_ = 0.0;
  double diagnostic_velocity_n_ = 0.0;
  struct DopplerPosition {
    Gnss position;
    bool reported = false;
  };
  std::deque<DopplerPosition> diagnostic_doppler_positions_;
  std::deque<Gnss> diagnostic_doppler_velocities_;
  double diagnostic_doppler_position_high_water_ = 0.0;
  struct PrimarySignal {
    std::string code;
    bool has_lli = false;
    uint32_t lli = 0;
  };
  double diagnostic_last_observation_time_ = 0.0;
  std::map<std::pair<int, uint32_t>, PrimarySignal> diagnostic_primary_signals_;

  PJ_CONTEXT* proj_context_;
  PJ* proj_transform_;
  PJ* map_projection_ = nullptr;

  // Map to store raw messages (currently only GPGGA). See comments for
  // MessageMap type.
  MessageMap message_map_;

  std::shared_ptr<apollo::cyber::Node> node_ = nullptr;

  // Cyber writers for various message types.
  // Initialized in Init(). Use shared_ptr as Cyber Writers are shared
  // resources.
  std::shared_ptr<apollo::cyber::Writer<GnssStatus>> gnssstatus_writer_ =
      nullptr;
  std::shared_ptr<apollo::cyber::Writer<InsStatus>> insstatus_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<GnssBestPose>> gnssbestpose_writer_ =
      nullptr;
  std::shared_ptr<apollo::cyber::Writer<apollo::localization::CorrectedImu>>
      corrimu_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<Imu>> rawimu_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<apollo::localization::Gps>>
      gps_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<InsStat>> insstat_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<GnssEphemeris>> gnssephemeris_writer_ =
      nullptr;
  std::shared_ptr<apollo::cyber::Writer<EpochObservation>>
      epochobservation_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<Heading>> heading_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<Gnss>> velocity_writer_ = nullptr;
  std::shared_ptr<apollo::cyber::Writer<GnssDiagnostics>> diagnostics_writer_ =
      nullptr;
};

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
