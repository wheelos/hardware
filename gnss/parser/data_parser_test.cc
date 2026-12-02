// Copyright 2026 WheelOS All Rights Reserved.
#include "modules/drivers/gnss/parser/data_parser.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "cyber/cyber.h"
#include "modules/common/adapters/adapter_gflags.h"
#include "modules/drivers/gnss/parser/parser_factory.h"

namespace apollo {
namespace drivers {
namespace gnss {

class DataParserTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const char* database = std::getenv("GNSS_TEST_PROJ_DB");
    ASSERT_NE(database, nullptr);
    const std::string path(database);
    ASSERT_EQ(
        setenv("PROJ_DATA", path.substr(0, path.find_last_of('/')).c_str(), 1),
        0);
  }

  bool Convert(DataParser* parser, const Ins& ins, localization::Gps* out) {
    return parser->FillOdometry(ins, out);
  }

  bool UpdateStatus(DataParser* parser, Ins::Type type, double now) {
    return parser->UpdateInsStatus(type, now);
  }

  GnssDiagnostics Position(DataParser* parser, const Gnss& position) {
    return parser->PositionDiagnostics(position);
  }

  std::vector<GnssDiagnostics> Doppler(DataParser* parser, const Gnss& message,
                                       bool is_position) {
    return parser->DopplerDiagnostics(message, is_position);
  }

  GnssDiagnostics HeadingStatus(DataParser* parser, const Heading& heading) {
    return parser->HeadingDiagnostics(heading);
  }

  GnssDiagnostics ObservationStatus(DataParser* parser,
                                    const EpochObservation& observation) {
    return parser->ObservationDiagnostics(observation);
  }

  void Dispatch(DataParser* parser, Parser::MessageType type,
                const Parser::ProtoMessagePtr& message) {
    parser->DispatchMessage(type, message);
  }
};

TEST_F(DataParserTest, PublishesDiagnosticAndVelocityOnConfiguredTopics) {
  ASSERT_TRUE(cyber::Init("gnss_diagnostic_publish_test"));
  std::shared_ptr<cyber::Node> node =
      cyber::CreateNode("gnss_diagnostic_publish_node");
  ASSERT_NE(node, nullptr);
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.mutable_data()->set_format(config::Stream::NOVATEL_BINARY);
  const std::string prefix =
      "/test/gnss/" +
      std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count());
  struct RestoreStatusTopics {
    std::string gnss = FLAGS_gnss_status_topic;
    std::string ins = FLAGS_ins_status_topic;
    ~RestoreStatusTopics() {
      FLAGS_gnss_status_topic = gnss;
      FLAGS_ins_status_topic = ins;
    }
  } restore_topics;
  FLAGS_gnss_status_topic = prefix + "/status";
  FLAGS_ins_status_topic = prefix + "/ins_status";
  config.set_gnss_diagnostics_topic(prefix + "/diagnostics");
  config.set_gnss_velocity_topic(prefix + "/velocity");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_max_position_velocity_residual_mps(0.5);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST);
  auto diagnostic_promise = std::make_shared<std::promise<GnssDiagnostics>>();
  auto doppler_promise = std::make_shared<std::promise<GnssDiagnostics>>();
  auto velocity_promise = std::make_shared<std::promise<Gnss>>();
  auto diagnostic_future = diagnostic_promise->get_future();
  auto doppler_future = doppler_promise->get_future();
  auto velocity_future = velocity_promise->get_future();
  auto diagnostic_reader = node->CreateReader<GnssDiagnostics>(
      config.gnss_diagnostics_topic(),
      [diagnostic_promise,
       doppler_promise](const std::shared_ptr<GnssDiagnostics>& msg) {
        if (msg->event() == GnssDiagnostics::POSITION &&
            msg->measurement_time() == 100) {
          diagnostic_promise->set_value(*msg);
        } else if (msg->event() == GnssDiagnostics::POSITION_VELOCITY) {
          doppler_promise->set_value(*msg);
        }
      });
  auto velocity_reader = node->CreateReader<Gnss>(
      config.gnss_velocity_topic(),
      [velocity_promise](const std::shared_ptr<Gnss>& msg) {
        if (msg->measurement_time() == 100.25) {
          velocity_promise->set_value(*msg);
        }
      });
  ASSERT_NE(diagnostic_reader, nullptr);
  ASSERT_NE(velocity_reader, nullptr);
  {
    DataParser parser(config, node);
    ASSERT_TRUE(parser.Init());
    auto position = std::make_shared<Gnss>();
    position->set_measurement_time(100);
    position->set_solution_status(0);
    position->set_position_type(NARROW_INT);
    position->set_position_source(Gnss::BEST_POSITION);
    position->mutable_position()->set_lat(39.9);
    position->mutable_position()->set_lon(116.4);
    position->mutable_position()->set_height(0);
    Dispatch(&parser, Parser::MessageType::GNSS, position);
    EXPECT_EQ(diagnostic_future.wait_for(std::chrono::milliseconds(100)),
              std::future_status::timeout);
    position->set_position_source(Gnss::BEST_GNSS_POSITION);
    Dispatch(&parser, Parser::MessageType::GNSS, position);
    auto velocity = std::make_shared<Gnss>();
    velocity->set_measurement_time(100.25);
    velocity->set_velocity_source(Gnss::BEST_VELOCITY);
    velocity->set_velocity_solution_status(0);
    velocity->set_velocity_type(8);
    velocity->set_velocity_latency(0.25);
    velocity->mutable_linear_velocity()->set_x(0);
    velocity->mutable_linear_velocity()->set_y(0);
    velocity->mutable_linear_velocity()->set_z(0);
    Dispatch(&parser, Parser::MessageType::GNSS_VELOCITY, velocity);
    ASSERT_EQ(diagnostic_future.wait_for(std::chrono::seconds(3)),
              std::future_status::ready);
    ASSERT_EQ(velocity_future.wait_for(std::chrono::seconds(3)),
              std::future_status::ready);
    const auto diagnostic = diagnostic_future.get();
    EXPECT_EQ(diagnostic.event(), GnssDiagnostics::POSITION);
    EXPECT_EQ(diagnostic.position_source(), Gnss::BEST_GNSS_POSITION);
    EXPECT_EQ(diagnostic.position_solution(), GnssDiagnostics::PASS);
    const auto received_velocity = velocity_future.get();
    EXPECT_EQ(received_velocity.velocity_type(), 8u);
    EXPECT_FLOAT_EQ(received_velocity.velocity_latency(), 0.25);
    position->set_measurement_time(100.5);
    Dispatch(&parser, Parser::MessageType::GNSS, position);
    velocity->set_measurement_time(100.75);
    Dispatch(&parser, Parser::MessageType::GNSS_VELOCITY, velocity);
    ASSERT_EQ(std::future_status::ready,
              doppler_future.wait_for(std::chrono::seconds(3)));
    const auto event = doppler_future.get();
    EXPECT_EQ(GnssDiagnostics::PASS, event.position_velocity());
    EXPECT_EQ(Gnss::BEST_VELOCITY, event.velocity_source());
    EXPECT_DOUBLE_EQ(100.5, event.measurement_time());
  }
  diagnostic_reader->Shutdown();
  velocity_reader->Shutdown();
  node.reset();
  cyber::Clear();
}

TEST_F(DataParserTest, RoverPrimaryStatisticsExcludeBaseAndOtherBands) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_observation_gap_s(2.0);
  DataParser parser(config, nullptr);
  EpochObservation obs;
  obs.set_receiver_id(0);
  obs.set_gnss_time_type(GPS_TIME);
  obs.set_gnss_week(2200);
  obs.set_gnss_second_s(100);
  obs.set_input_signal_count(7);
  obs.set_omitted_signal_count(3);
  for (int i = 0; i < 3; ++i) {
    auto* sat = obs.add_sat_obs();
    sat->set_sat_sys(i == 2 ? BDS_SYS : GPS_SYS);
    sat->set_sat_prn(i + 1);
    auto* primary = sat->add_band_obs();
    primary->set_band_id(i == 2 ? BDS_B1 : GPS_L1);
    primary->set_snr(i == 0 ? 35 : i == 1 ? 45 : 29);
    primary->set_signal_code("1C");
    primary->set_loss_lock_index(0);
    auto* other = sat->add_band_obs();
    other->set_band_id(GPS_L2);
    other->set_snr(60);
  }
  const auto rover = ObservationStatus(&parser, obs);
  EXPECT_EQ(rover.rover_primary_valid_satellites(), 2u);
  EXPECT_DOUBLE_EQ(rover.rover_primary_cn0_top8_median_dbhz(), 40.0);
  EXPECT_EQ(rover.decoder_omitted_signals(), 3u);
  EXPECT_EQ(rover.signal_quality(), GnssDiagnostics::UNKNOWN);
  EXPECT_TRUE(rover.has_measurement_time());
  EXPECT_FALSE(rover.has_rover_primary_retention_fraction());
  obs.set_gnss_second_s(101);
  obs.mutable_sat_obs(0)->mutable_band_obs(0)->set_loss_lock_index(1);
  obs.mutable_sat_obs(1)->mutable_band_obs(0)->set_snr(20);
  const auto next = ObservationStatus(&parser, obs);
  EXPECT_DOUBLE_EQ(next.rover_primary_retention_fraction(), 0.5);
  EXPECT_DOUBLE_EQ(next.rover_primary_lli_slip_fraction(), 1.0);
  EXPECT_EQ(next.rover_primary_lli_comparable_signals(), 1u);
  obs.set_gnss_second_s(104);
  EXPECT_FALSE(
      ObservationStatus(&parser, obs).has_rover_primary_retention_fraction());
  obs.set_gnss_second_s(90);
  EXPECT_FALSE(
      ObservationStatus(&parser, obs).has_rover_primary_retention_fraction());
  obs.set_gnss_second_s(91);
  EXPECT_FALSE(
      ObservationStatus(&parser, obs).has_rover_primary_retention_fraction());
  obs.set_gnss_second_s(105);
  EXPECT_FALSE(
      ObservationStatus(&parser, obs).has_rover_primary_retention_fraction());
  obs.set_receiver_id(1);
  EXPECT_FALSE(
      ObservationStatus(&parser, obs).has_rover_primary_valid_satellites());
}

TEST_F(DataParserTest, DiagnosticsRequireConfiguredContinuousFixedDwell) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_fixed_cooldown_s(2.0);
  config.set_diagnostic_max_position_gap_s(1.0);
  DataParser parser(config, nullptr);
  Gnss pos;
  pos.set_solution_status(0);
  pos.set_position_type(NARROW_INT);
  pos.mutable_position()->set_lat(39.9);
  pos.mutable_position()->set_lon(116.4);
  pos.set_measurement_time(1.0);
  EXPECT_EQ(GnssDiagnostics::FAIL, Position(&parser, pos).fixed_cooldown());
  pos.set_measurement_time(2.0);
  EXPECT_EQ(GnssDiagnostics::FAIL, Position(&parser, pos).fixed_cooldown());
  pos.set_measurement_time(3.0);
  EXPECT_EQ(GnssDiagnostics::PASS, Position(&parser, pos).fixed_cooldown());
  pos.set_measurement_time(5.0);
  EXPECT_EQ(GnssDiagnostics::FAIL, Position(&parser, pos).fixed_cooldown());
  pos.set_measurement_time(4.0);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN, Position(&parser, pos).fixed_cooldown());
  pos.clear_measurement_time();
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, pos).position_solution());
}

TEST_F(DataParserTest, PositionKinematicsIsDiagnosticAndRequiresHistory) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_max_position_speed_mps(45.0);
  config.set_diagnostic_max_position_accel_mps2(15.0);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(39.9);
  position.mutable_position()->set_lon(116.4);
  position.set_measurement_time(1.0);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(2.0);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(3.0);
  EXPECT_EQ(GnssDiagnostics::PASS,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(3.5);
  position.mutable_position()->set_lon(116.41);
  const auto jump = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::FAIL, jump.position_kinematics());
  EXPECT_GT(jump.position_derived_speed_mps(), 45.0);
  EXPECT_TRUE(jump.diagnostic_only());
  position.set_measurement_time(4.0);
  position.mutable_position()->set_lon(116.4);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(4.5);
  EXPECT_EQ(GnssDiagnostics::PASS,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(5.0);
  position.mutable_position()->set_lon(116.41);
  EXPECT_EQ(GnssDiagnostics::FAIL,
            Position(&parser, position).position_kinematics());
  position.set_measurement_time(6.5);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).position_kinematics());
}

TEST_F(DataParserTest, PositionQualitySeparatesMissingInvalidAndLimits) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_min_position_satellites(8);
  config.set_diagnostic_max_differential_age_s(3.0);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(39.9);
  position.mutable_position()->set_lon(116.4);
  position.set_measurement_time(1.0);
  auto diagnostic = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN, diagnostic.position_satellites());
  EXPECT_EQ(GnssDiagnostics::UNKNOWN, diagnostic.differential_age_check());
  position.set_num_sats(0);
  position.set_differential_age(0);
  position.set_measurement_time(2.0);
  diagnostic = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::FAIL, diagnostic.position_satellites());
  EXPECT_EQ(GnssDiagnostics::UNKNOWN, diagnostic.differential_age_check());
  EXPECT_TRUE(diagnostic.has_differential_age_s());
  EXPECT_DOUBLE_EQ(0.0, diagnostic.differential_age_s());
  position.set_num_sats(10);
  position.set_num_sats_tracked(12);
  position.set_satellite_counts_valid(true);
  position.set_differential_age(3.0);
  position.set_measurement_time(3.0);
  diagnostic = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::PASS, diagnostic.position_satellites());
  EXPECT_EQ(GnssDiagnostics::PASS, diagnostic.differential_age_check());
  EXPECT_EQ(10u, diagnostic.position_satellites_used());
  EXPECT_EQ(12u, diagnostic.position_satellites_tracked());
  position.set_num_sats_primary(15);
  position.set_num_sats_multi(9);
  position.set_measurement_time(3.5);
  diagnostic = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::PASS, diagnostic.position_satellites());
  EXPECT_TRUE(diagnostic.position_primary_count_exceeds_used());
  EXPECT_EQ(15u, diagnostic.position_satellites_primary());
  EXPECT_EQ(9u, diagnostic.position_satellites_multi());
  position.set_satellite_counts_valid(false);
  position.set_differential_age(3.1);
  position.set_measurement_time(4.0);
  diagnostic = Position(&parser, position);
  EXPECT_EQ(GnssDiagnostics::FAIL, diagnostic.position_satellites());
  EXPECT_EQ(GnssDiagnostics::FAIL, diagnostic.differential_age_check());
  position.set_differential_age(std::numeric_limits<float>::quiet_NaN());
  position.set_measurement_time(5.0);
  EXPECT_EQ(GnssDiagnostics::FAIL,
            Position(&parser, position).differential_age_check());
  position.set_position_type(SINGLE);
  position.set_measurement_time(6.0);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).differential_age_check());
}

TEST_F(DataParserTest, OldPositionDoesNotRestartFixedDwell) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_fixed_cooldown_s(2.0);
  config.set_diagnostic_max_position_gap_s(1.0);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(39.9);
  position.mutable_position()->set_lon(116.4);
  for (int time = 10; time <= 12; ++time) {
    position.set_measurement_time(time);
    Position(&parser, position);
  }
  position.set_measurement_time(5);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).fixed_cooldown());
  position.set_measurement_time(6);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            Position(&parser, position).fixed_cooldown());
  position.set_measurement_time(13);
  EXPECT_EQ(GnssDiagnostics::FAIL,
            Position(&parser, position).fixed_cooldown());
}

TEST_F(DataParserTest, DopplerComparisonRequiresMatchedLogEpochs) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_max_position_velocity_residual_mps(0.5);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST_GNSS);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_position_source(Gnss::BEST_GNSS_POSITION);
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(0.0);
  position.mutable_position()->set_lon(0.0);
  position.mutable_position()->set_height(0.0);
  Gnss velocity;
  velocity.set_velocity_source(Gnss::BEST_GNSS_VELOCITY);
  velocity.set_velocity_solution_status(0);
  velocity.set_velocity_type(DOPPLER_VELOCITY);
  velocity.set_velocity_latency(0.25);
  velocity.mutable_linear_velocity()->set_x(0);
  velocity.mutable_linear_velocity()->set_y(0);
  velocity.mutable_linear_velocity()->set_z(0);
  position.set_measurement_time(10);
  EXPECT_TRUE(Doppler(&parser, position, true).empty());
  velocity.set_measurement_time(10.25);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  position.set_measurement_time(10.5);
  EXPECT_TRUE(Doppler(&parser, position, true).empty());
  velocity.set_measurement_time(10.75);
  velocity.set_velocity_type(INS_RTKFIXED);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  velocity.set_velocity_type(DOPPLER_VELOCITY);
  velocity.set_measurement_time(10.25);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  velocity.set_measurement_time(10.75);
  const auto events = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, events.size());
  EXPECT_EQ(GnssDiagnostics::POSITION_VELOCITY, events[0].event());
  EXPECT_EQ(Gnss::BEST_GNSS_VELOCITY, events[0].velocity_source());
  EXPECT_EQ(GnssDiagnostics::PASS, events[0].position_velocity());
  EXPECT_NEAR(0.0, events[0].position_velocity_residual_mps(), 1e-8);
  EXPECT_DOUBLE_EQ(10.0, events[0].position_velocity_from_time());
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  position.set_measurement_time(11.0);
  position.mutable_position()->set_lon(0.00001);
  EXPECT_TRUE(Doppler(&parser, position, true).empty());
  velocity.set_measurement_time(11.25);
  const auto jump = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, jump.size());
  EXPECT_EQ(GnssDiagnostics::FAIL, jump[0].position_velocity());
  EXPECT_GT(jump[0].position_velocity_residual_mps(), 0.5);
  EXPECT_NEAR(2.22639, jump[0].position_velocity_horizontal_residual_mps(),
              1e-4);
  EXPECT_LT(jump[0].position_velocity_vertical_residual_mps(), 1e-5);
}

TEST_F(DataParserTest, DopplerResidualUsesGeodeticEcefAndEnuVelocity) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_max_position_velocity_residual_mps(0.01);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST_GNSS);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_position_source(Gnss::BEST_GNSS_POSITION);
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(0.0);
  position.mutable_position()->set_lon(0.0);
  position.mutable_position()->set_height(0.0);
  Gnss velocity;
  velocity.set_velocity_source(Gnss::BEST_GNSS_VELOCITY);
  velocity.set_velocity_solution_status(0);
  velocity.set_velocity_type(DOPPLER_VELOCITY);
  velocity.set_velocity_latency(0);
  velocity.mutable_linear_velocity()->set_x(2);
  velocity.mutable_linear_velocity()->set_y(0);
  velocity.mutable_linear_velocity()->set_z(0);
  position.set_measurement_time(30.0);
  Doppler(&parser, position, true);
  velocity.set_measurement_time(30.0);
  Doppler(&parser, velocity, false);
  position.set_measurement_time(30.5);
  position.mutable_position()->set_lon(180.0 / (M_PI * 6378137.0));
  Doppler(&parser, position, true);
  velocity.set_measurement_time(30.5);
  const auto events = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, events.size());
  EXPECT_EQ(GnssDiagnostics::PASS, events[0].position_velocity());
  EXPECT_LT(events[0].position_velocity_residual_mps(), 1e-6);
  EXPECT_LT(events[0].position_velocity_horizontal_residual_mps(), 1e-6);
  EXPECT_LT(events[0].position_velocity_vertical_residual_mps(), 1e-6);
}

TEST_F(DataParserTest, DopplerResidualUsesBothEndpointsAndSeparatesVertical) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_position_source(Gnss::BEST_GNSS_POSITION);
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(0.0);
  position.mutable_position()->set_lon(0.0);
  position.mutable_position()->set_height(0.0);
  Gnss velocity;
  velocity.set_velocity_source(Gnss::BEST_VELOCITY);
  velocity.set_velocity_solution_status(0);
  velocity.set_velocity_type(DOPPLER_VELOCITY);
  velocity.set_velocity_latency(0);
  velocity.mutable_linear_velocity()->set_x(0);
  velocity.mutable_linear_velocity()->set_y(0);
  velocity.mutable_linear_velocity()->set_z(0);
  position.set_measurement_time(40.0);
  Doppler(&parser, position, true);
  velocity.set_measurement_time(40.0);
  Doppler(&parser, velocity, false);
  position.set_measurement_time(40.5);
  position.mutable_position()->set_height(0.5);
  Doppler(&parser, position, true);
  velocity.set_measurement_time(40.5);
  velocity.mutable_linear_velocity()->set_z(2);
  const auto accelerated = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, accelerated.size());
  EXPECT_NEAR(0.0, accelerated[0].position_velocity_vertical_residual_mps(),
              1e-9);
  position.set_measurement_time(41.0);
  position.mutable_position()->set_height(1.5);
  Doppler(&parser, position, true);
  velocity.set_measurement_time(41.0);
  velocity.mutable_linear_velocity()->set_z(0);
  const auto vertical = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, vertical.size());
  EXPECT_NEAR(1.0, vertical[0].position_velocity_vertical_residual_mps(), 1e-9);
  EXPECT_NEAR(0.0, vertical[0].position_velocity_horizontal_residual_mps(),
              1e-9);
}

TEST_F(DataParserTest, DopplerComparisonNeverMixesSourcesOrMismatchedTimes) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_max_position_gap_s(1.0);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST_GNSS);
  DataParser parser(config, nullptr);
  Gnss position;
  position.set_position_source(Gnss::BEST_GNSS_POSITION);
  position.set_solution_status(0);
  position.set_position_type(NARROW_INT);
  position.mutable_position()->set_lat(0.0);
  position.mutable_position()->set_lon(0.0);
  position.mutable_position()->set_height(0.0);
  Gnss velocity;
  velocity.set_velocity_source(Gnss::BEST_VELOCITY);
  velocity.set_velocity_solution_status(0);
  velocity.set_velocity_type(DOPPLER_VELOCITY);
  velocity.set_velocity_latency(0);
  velocity.mutable_linear_velocity()->set_x(0);
  velocity.mutable_linear_velocity()->set_y(0);
  velocity.mutable_linear_velocity()->set_z(0);
  position.set_measurement_time(20.0);
  Doppler(&parser, position, true);
  velocity.set_measurement_time(20.0);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  position.set_measurement_time(20.5);
  Doppler(&parser, position, true);
  velocity.set_velocity_source(Gnss::BEST_GNSS_VELOCITY);
  velocity.set_measurement_time(20.5);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  velocity.set_measurement_time(20.002);
  EXPECT_TRUE(Doppler(&parser, velocity, false).empty());
  velocity.set_measurement_time(20.0);
  const auto event = Doppler(&parser, velocity, false);
  ASSERT_EQ(1u, event.size());
  EXPECT_EQ(GnssDiagnostics::UNKNOWN, event[0].position_velocity());
  EXPECT_TRUE(event[0].has_position_velocity_residual_mps());
  position.set_measurement_time(19.0);
  EXPECT_TRUE(Doppler(&parser, position, true).empty());
  position.set_measurement_time(19.5);
  EXPECT_TRUE(Doppler(&parser, position, true).empty());
}

TEST_F(DataParserTest, RecordedCgiDiagnosticsBaseline) {
  const char* path = std::getenv("CGI230_RECORD_REPLAY");
  if (!path) GTEST_SKIP() << "Set CGI230_RECORD_REPLAY to an extracted record";
  std::ifstream input(path, std::ios::binary);
  ASSERT_TRUE(input.is_open());
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.mutable_data()->set_format(config::Stream::NOVATEL_BINARY);
  config.mutable_novatel_config()->set_receiver_model(
      config::NovatelConfig::CGI230);
  config.set_diagnostic_fixed_cooldown_s(2.0);
  config.set_diagnostic_max_position_gap_s(0.5);
  config.set_diagnostic_max_position_speed_mps(45.0);
  config.set_diagnostic_max_position_accel_mps2(15.0);
  config.set_diagnostic_min_position_satellites(8);
  config.set_diagnostic_max_differential_age_s(3.0);
  config.set_diagnostic_baseline_length_m(0.75);
  config.set_diagnostic_baseline_tolerance_m(0.1);
  config.set_diagnostic_max_observation_gap_s(2.0);
  config.set_diagnostic_doppler_velocity_source(
      config::Config::DOPPLER_SOURCE_BEST);
  DataParser diagnostic_parser(config, nullptr);
  auto wire_parser = ParserFactory::Create(config);
  ASSERT_NE(nullptr, wire_parser);
  size_t positions = 0, position_jumps = 0, satellite_failures = 0;
  size_t satellites_zero = 0, satellite_counts_inconsistent = 0;
  size_t used_gt_tracked = 0, l1_gt_used = 0, multi_gt_used = 0;
  size_t age_failures = 0, headings = 0, baseline_failures = 0;
  size_t observations = 0, velocity_logs = 0, doppler_comparisons = 0;
  size_t best_gnss_velocity = 0, doppler_velocity = 0;
  size_t doppler_over_half_mps = 0;
  size_t horizontal_over_half = 0, vertical_over_half = 0, both_over_half = 0;
  double max_doppler_residual = 0.0;
  std::vector<double> horizontal_residuals, vertical_residuals,
      sample_intervals;
  const auto collect_doppler = [&](const std::vector<GnssDiagnostics>& events) {
    for (const auto& event : events) {
      ++doppler_comparisons;
      doppler_over_half_mps += event.position_velocity_residual_mps() > 0.5;
      const auto horizontal = event.position_velocity_horizontal_residual_mps();
      const auto vertical = event.position_velocity_vertical_residual_mps();
      horizontal_residuals.push_back(horizontal);
      vertical_residuals.push_back(vertical);
      sample_intervals.push_back(event.measurement_time() -
                                 event.position_velocity_from_time());
      horizontal_over_half += horizontal > 0.5;
      vertical_over_half += vertical > 0.5;
      both_over_half += horizontal > 0.5 && vertical > 0.5;
      if (event.position_velocity_residual_mps() > 0.5) {
        std::cout << "doppler_anomaly time=" << std::fixed
                  << event.measurement_time()
                  << " dt=" << sample_intervals.back()
                  << " horizontal=" << horizontal << " vertical=" << vertical
                  << " residual=" << event.position_velocity_residual_mps()
                  << '\n';
      }
      max_doppler_residual = std::max(max_doppler_residual,
                                      event.position_velocity_residual_mps());
    }
  };
  char header[5];
  while (input.read(header, sizeof(header))) {
    const uint32_t size =
        static_cast<uint8_t>(header[1]) |
        (static_cast<uint8_t>(header[2]) << 8) |
        (static_cast<uint8_t>(header[3]) << 16) |
        (static_cast<uint32_t>(static_cast<uint8_t>(header[4])) << 24);
    ASSERT_LE(size, 4u * 1024u * 1024u);
    std::string bytes(size, '\0');
    ASSERT_TRUE(input.read(bytes.data(), size));
    if (header[0] != 0) continue;
    wire_parser->AppendData(bytes);
    for (const auto& event : wire_parser->ParseAllMessages()) {
      if (!std::holds_alternative<Parser::ProtoMessagePtr>(event.second))
        continue;
      const auto& message = std::get<Parser::ProtoMessagePtr>(event.second);
      if (event.first == Parser::MessageType::BEST_GNSS_POS) {
        const auto& p = static_cast<const GnssBestPose&>(*message);
        const bool bad_tracked =
            p.num_sats_in_solution() > p.num_sats_tracked();
        const bool bad_l1 = p.num_sats_l1() > p.num_sats_in_solution();
        const bool bad_multi = p.num_sats_multi() > p.num_sats_in_solution();
        used_gt_tracked += bad_tracked;
        l1_gt_used += bad_l1;
        multi_gt_used += bad_multi;
        if (bad_tracked || bad_l1 || bad_multi) {
          std::cout << "satellite_anomaly time=" << std::fixed
                    << p.measurement_time() << " status=" << p.sol_status()
                    << " type=" << p.sol_type() << " counts=("
                    << p.num_sats_tracked() << "," << p.num_sats_in_solution()
                    << "," << p.num_sats_l1() << "," << p.num_sats_multi()
                    << ")\n";
        }
      } else if (event.first == Parser::MessageType::GNSS) {
        const auto& p = static_cast<const Gnss&>(*message);
        if (p.position_source() != Gnss::BEST_GNSS_POSITION) continue;
        const auto d = Position(&diagnostic_parser, p);
        ++positions;
        position_jumps += d.position_kinematics() == GnssDiagnostics::FAIL;
        satellite_failures += d.position_satellites() == GnssDiagnostics::FAIL;
        satellites_zero += p.has_num_sats() && p.num_sats() == 0;
        satellite_counts_inconsistent +=
            p.has_satellite_counts_valid() && !p.satellite_counts_valid();
        age_failures += d.differential_age_check() == GnssDiagnostics::FAIL;
        collect_doppler(Doppler(&diagnostic_parser, p, true));
      } else if (event.first == Parser::MessageType::GNSS_VELOCITY) {
        ++velocity_logs;
        const auto& velocity = static_cast<const Gnss&>(*message);
        best_gnss_velocity +=
            velocity.velocity_source() == Gnss::BEST_GNSS_VELOCITY;
        doppler_velocity += velocity.velocity_type() == DOPPLER_VELOCITY;
        collect_doppler(Doppler(&diagnostic_parser, velocity, false));
      } else if (event.first == Parser::MessageType::HEADING) {
        const auto d = HeadingStatus(&diagnostic_parser,
                                     static_cast<const Heading&>(*message));
        ++headings;
        baseline_failures += d.baseline() == GnssDiagnostics::FAIL;
      } else if (event.first == Parser::MessageType::OBSERVATION) {
        const auto& observation =
            static_cast<const EpochObservation&>(*message);
        if (observation.has_receiver_id() && observation.receiver_id() == 0) {
          ++observations;
          ObservationStatus(&diagnostic_parser, observation);
        }
      }
    }
  }
  ASSERT_TRUE(input.eof());
  EXPECT_EQ(0, input.gcount());
  std::cout << "diagnostic baseline: positions=" << positions
            << " kinematic_fail=" << position_jumps
            << " satellite_fail=" << satellite_failures
            << " satellites_zero=" << satellites_zero
            << " satellite_inconsistent=" << satellite_counts_inconsistent
            << " used_gt_tracked=" << used_gt_tracked
            << " l1_gt_used=" << l1_gt_used
            << " multi_gt_used=" << multi_gt_used
            << " age_fail=" << age_failures << " headings=" << headings
            << " baseline_fail=" << baseline_failures
            << " rover_epochs=" << observations << " velocity=" << velocity_logs
            << " best_gnss_velocity=" << best_gnss_velocity
            << " doppler_type=" << doppler_velocity
            << " doppler_comparisons=" << doppler_comparisons
            << " doppler_over_0.5=" << doppler_over_half_mps
            << " horizontal_over_0.5=" << horizontal_over_half
            << " vertical_over_0.5=" << vertical_over_half
            << " both_over_0.5=" << both_over_half
            << " doppler_max_mps=" << max_doppler_residual << '\n';
  const auto summary = [](const char* name, std::vector<double> values) {
    ASSERT_FALSE(values.empty());
    std::sort(values.begin(), values.end());
    const auto quantile = [&](double q) {
      return values[static_cast<size_t>(q * (values.size() - 1))];
    };
    std::cout << name << " p50=" << quantile(0.5) << " p95=" << quantile(0.95)
              << " p99=" << quantile(0.99) << " max=" << values.back() << '\n';
  };
  summary("doppler_horizontal_mps", horizontal_residuals);
  summary("doppler_vertical_mps", vertical_residuals);
  summary("doppler_interval_s", sample_intervals);
  EXPECT_GT(positions, 1000u);
  EXPECT_GT(position_jumps, 0u);
  EXPECT_GT(satellite_failures, 0u);
  EXPECT_GT(headings, 1000u);
  EXPECT_GT(baseline_failures, 0u);
  EXPECT_GT(observations, 100u);
}

TEST_F(DataParserTest, BaselineMissingIsUnknownNotPass) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.set_diagnostic_baseline_length_m(1.5);
  config.set_diagnostic_baseline_tolerance_m(0.1);
  DataParser parser(config, nullptr);
  Heading heading;
  heading.set_measurement_time(10.0);
  heading.set_solution_status(0);
  heading.set_heading(90.0);
  EXPECT_EQ(GnssDiagnostics::UNKNOWN,
            HeadingStatus(&parser, heading).baseline());
  heading.set_baseline_length(1.5);
  EXPECT_EQ(GnssDiagnostics::PASS, HeadingStatus(&parser, heading).baseline());
  heading.set_baseline_length(2.0);
  EXPECT_EQ(GnssDiagnostics::FAIL, HeadingStatus(&parser, heading).baseline());
}

TEST_F(DataParserTest, StatusHeartbeatIsIndependentForEachReceiver) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  DataParser first(config, nullptr);
  DataParser second(config, nullptr);
  EXPECT_TRUE(UpdateStatus(&first, Ins::GOOD, 10.0));
  EXPECT_TRUE(UpdateStatus(&second, Ins::GOOD, 10.0));
  EXPECT_FALSE(UpdateStatus(&first, Ins::GOOD, 10.5));
  EXPECT_TRUE(UpdateStatus(&second, Ins::CONVERGING, 10.5));
  EXPECT_TRUE(UpdateStatus(&first, Ins::GOOD, 11.01));
}

TEST_F(DataParserTest, ProjectedVelocityMatchesPositionAndLegacyOptOut) {
  config::Config config;
  config.set_proj4_text(
      "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
  config.mutable_novatel_config()->set_receiver_model(
      config::NovatelConfig::CGI230);
  Ins ins;
  ins.set_measurement_time(100);
  ins.mutable_position()->set_lon(114.5);
  ins.mutable_position()->set_lat(23);
  ins.mutable_position()->set_height(80);
  ins.mutable_euler_angles()->set_x(0);
  ins.mutable_euler_angles()->set_y(0);
  ins.mutable_euler_angles()->set_z(M_PI_2);
  ins.mutable_linear_velocity()->set_x(0);
  ins.mutable_linear_velocity()->set_y(1);
  ins.mutable_linear_velocity()->set_z(0);
  DataParser parser(config, nullptr);
  localization::Gps current, next;
  ASSERT_TRUE(Convert(&parser, ins, &current));
  constexpr double eccentricity_squared = 0.0066943799901413165;
  const double latitude = 23 * M_PI / 180;
  const double meridional_radius =
      6378137 * (1 - eccentricity_squared) /
      std::pow(1 - eccentricity_squared * std::pow(std::sin(latitude), 2), 1.5);
  ins.mutable_position()->set_lat(23 + 180 / M_PI / meridional_radius);
  ASSERT_TRUE(Convert(&parser, ins, &next));
  EXPECT_NEAR(next.localization().position().x() -
                  current.localization().position().x(),
              current.localization().linear_velocity().x(), 1e-6);
  EXPECT_NEAR(next.localization().position().y() -
                  current.localization().position().y(),
              current.localization().linear_velocity().y(), 1e-6);
  config.mutable_novatel_config()->set_use_projected_frame(false);
  DataParser legacy(config, nullptr);
  ASSERT_TRUE(Convert(&legacy, ins, &next));
  EXPECT_DOUBLE_EQ(next.localization().linear_velocity().x(), 0);
  EXPECT_DOUBLE_EQ(next.localization().linear_velocity().y(), 1);
  ins.clear_measurement_time();
  EXPECT_FALSE(Convert(&legacy, ins, &next));
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
