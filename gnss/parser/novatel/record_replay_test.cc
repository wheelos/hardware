// Copyright 2026 WheelOS All Rights Reserved.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <tuple>

#include "gtest/gtest.h"

#include "wheelos_msgs/localization_msgs/imu.pb.h"

#include "modules/drivers/gnss/parser/novatel/novatel_parser.h"
#include "modules/drivers/gnss/parser/rtcm3/rtcm3_parser.h"

namespace apollo {
namespace drivers {
namespace gnss {

class Rtcm3ParserTest : public ::testing::Test {
 protected:
  void SetReferenceTime(Rtcm3Parser* parser, int week, double seconds) {
    parser->rtcm_.time = gpst2time(week, seconds);
  }
};

namespace {

int64_t Milliseconds(double seconds) {
  return static_cast<int64_t>(std::llround(seconds * 1000));
}

template <typename T>
void Load(std::map<int64_t, T>* messages, const std::string& bytes,
          int64_t (*key)(const T&)) {
  T message;
  ASSERT_TRUE(message.ParseFromString(bytes));
  EXPECT_TRUE(messages->emplace(key(message), message).second);
}

int64_t PositionKey(const GnssBestPose& msg) {
  return Milliseconds(msg.measurement_time());
}

int64_t HeadingKey(const Heading& msg) {
  return Milliseconds(msg.measurement_time());
}

int64_t ObservationKey(const EpochObservation& msg) {
  return static_cast<int64_t>(msg.gnss_week()) * 604800000 +
         Milliseconds(msg.gnss_second_s());
}

int64_t RawImuKey(const Imu& msg) {
  return Milliseconds(msg.measurement_time());
}

int64_t CorrectedImuKey(const localization::CorrectedImu& msg) {
  return Milliseconds(msg.measurement_time());
}

bool Near(double a, double b, double tolerance) {
  return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance;
}

bool SamePosition(const GnssBestPose& a, const GnssBestPose& b) {
  return a.sol_status() == b.sol_status() && a.sol_type() == b.sol_type() &&
         a.datum_id() == b.datum_id() &&
         Near(a.latitude(), b.latitude(), 1e-10) &&
         Near(a.longitude(), b.longitude(), 1e-10) &&
         Near(a.height_msl(), b.height_msl(), 1e-7) &&
         Near(a.undulation(), b.undulation(), 1e-5) &&
         Near(a.latitude_std_dev(), b.latitude_std_dev(), 1e-6) &&
         Near(a.longitude_std_dev(), b.longitude_std_dev(), 1e-6) &&
         Near(a.height_std_dev(), b.height_std_dev(), 1e-6) &&
         Near(a.differential_age(), b.differential_age(), 1e-5) &&
         a.num_sats_tracked() == b.num_sats_tracked() &&
         a.num_sats_in_solution() == b.num_sats_in_solution();
}

bool SameHeading(const Heading& a, const Heading& b) {
  return a.solution_status() == b.solution_status() &&
         a.position_type() == b.position_type() &&
         Near(a.baseline_length(), b.baseline_length(), 1e-6) &&
         Near(a.heading(), b.heading(), 1e-5) &&
         Near(a.pitch(), b.pitch(), 1e-5) &&
         Near(a.heading_std_dev(), b.heading_std_dev(), 1e-5) &&
         Near(a.pitch_std_dev(), b.pitch_std_dev(), 1e-5);
}

bool SameRfuVector(const apollo::common::Point3D& flu,
                   const apollo::common::Point3D& rfu) {
  return Near(-flu.y(), rfu.x(), 1e-8) && Near(flu.x(), rfu.y(), 1e-8) &&
         Near(flu.z(), rfu.z(), 1e-8);
}

using SignalKey = std::tuple<int, uint32_t, int, std::string>;

bool SameObservation(const EpochObservation& a, const EpochObservation& b,
                     std::set<SignalKey>* seen_signals,
                     size_t* initial_slip_differences) {
  if (a.sat_obs_size() != b.sat_obs_size() ||
      a.input_signal_count() != b.input_signal_count() ||
      a.omitted_signal_count() != b.omitted_signal_count() ||
      a.health_flag() != (a.sat_obs_size() == 0 ? 1u : 0u)) {
    std::cerr << "observation counts decoded/recorded: satellites "
              << a.sat_obs_size() << "/" << b.sat_obs_size() << " input "
              << a.input_signal_count() << "/" << b.input_signal_count()
              << " omitted " << a.omitted_signal_count() << "/"
              << b.omitted_signal_count() << " health " << a.health_flag()
              << "/" << b.health_flag() << '\n';
    return false;
  }
  for (int i = 0; i < a.sat_obs_size(); ++i) {
    const auto& x = a.sat_obs(i);
    const auto& y = b.sat_obs(i);
    if (x.sat_prn() != y.sat_prn() || x.sat_sys() != y.sat_sys() ||
        x.band_obs_size() != y.band_obs_size()) {
      std::cerr << "satellite index " << i << " decoded/recorded "
                << x.sat_sys() << ":" << x.sat_prn() << "/" << y.sat_sys()
                << ":" << y.sat_prn() << " bands " << x.band_obs_size() << "/"
                << y.band_obs_size() << '\n';
      return false;
    }
    for (int j = 0; j < x.band_obs_size(); ++j) {
      const auto& p = x.band_obs(j);
      const auto& q = y.band_obs(j);
      const bool first =
          seen_signals
              ->emplace(x.sat_sys(), x.sat_prn(), p.band_id(), p.signal_code())
              .second;
      const uint32_t lli_difference = p.loss_lock_index() ^ q.loss_lock_index();
      if (first && lli_difference == 1) {
        ++*initial_slip_differences;
      } else if (lli_difference != 0) {
        std::cerr << "unexpected lock indicator mismatch epoch "
                  << a.gnss_second_s() << " satellite " << x.sat_sys() << ":"
                  << x.sat_prn() << " code " << p.signal_code()
                  << " decoded/recorded " << p.loss_lock_index() << "/"
                  << q.loss_lock_index() << '\n';
        return false;
      }
      if (p.band_id() != q.band_id() || p.signal_code() != q.signal_code() ||
          !Near(p.pseudo_range(), q.pseudo_range(), 1e-5) ||
          !Near(p.carrier_phase(), q.carrier_phase(), 1e-5) ||
          !Near(p.doppler(), q.doppler(), 1e-5) ||
          !Near(p.snr(), q.snr(), 1e-5)) {
        std::cerr << "signal mismatch epoch " << a.gnss_second_s() << " sat "
                  << x.sat_sys() << ":" << x.sat_prn() << " band index " << j
                  << " code " << p.signal_code() << "/" << q.signal_code()
                  << " doppler " << p.doppler() << "/" << q.doppler() << " snr "
                  << p.snr() << "/" << q.snr() << " LLI " << p.loss_lock_index()
                  << "/" << q.loss_lock_index() << '\n';
        return false;
      }
    }
  }
  return true;
}

bool ReadEvent(std::istream* input, uint8_t* type, std::string* data) {
  char header[5];
  if (!input->read(header, sizeof(header))) {
    EXPECT_TRUE(input->eof() && input->gcount() == 0);
    return false;
  }
  *type = static_cast<uint8_t>(header[0]);
  const uint32_t size =
      static_cast<uint8_t>(header[1]) | (static_cast<uint8_t>(header[2]) << 8) |
      (static_cast<uint8_t>(header[3]) << 16) |
      (static_cast<uint32_t>(static_cast<uint8_t>(header[4])) << 24);
  if (size > 4 * 1024 * 1024) {
    ADD_FAILURE() << "Invalid event size " << size;
    return false;
  }
  data->resize(size);
  if (!input->read(data->data(), size)) {
    ADD_FAILURE() << "Truncated replay event";
    return false;
  }
  return true;
}

TEST(NovatelRecordReplayTest, Cgi230MatchesRecordedPositionHeadingAndRoverObs) {
  const char* path = std::getenv("CGI230_RECORD_REPLAY");
  if (!path) GTEST_SKIP() << "Set CGI230_RECORD_REPLAY to an extracted record";
  std::ifstream input(path, std::ios::binary);
  ASSERT_TRUE(input.is_open());
  std::map<int64_t, GnssBestPose> positions;
  std::map<int64_t, Heading> headings;
  std::map<int64_t, EpochObservation> observations;
  std::map<int64_t, Imu> raw_imus;
  std::map<int64_t, localization::CorrectedImu> corrected_imus;
  uint8_t type;
  std::string bytes;
  while (ReadEvent(&input, &type, &bytes)) {
    if (type == 1) Load(&positions, bytes, PositionKey);
    if (type == 2) Load(&headings, bytes, HeadingKey);
    if (type == 3) Load(&observations, bytes, ObservationKey);
    if (type == 4) Load(&raw_imus, bytes, RawImuKey);
    if (type == 5) Load(&corrected_imus, bytes, CorrectedImuKey);
  }
  ASSERT_FALSE(positions.empty());
  ASSERT_FALSE(headings.empty());
  ASSERT_FALSE(observations.empty());
  ASSERT_FALSE(raw_imus.empty());
  ASSERT_FALSE(corrected_imus.empty());
  input.clear();
  input.seekg(0);
  config::Config config;
  config.mutable_novatel_config()->set_receiver_model(
      config::NovatelConfig::CGI230);
  NovatelParser parser(config);
  size_t decoded[5] = {};
  size_t matched[5] = {};
  size_t different[5] = {};
  size_t initial_slip_differences = 0;
  std::set<SignalKey> seen_signals;
  while (ReadEvent(&input, &type, &bytes)) {
    if (type != 0) continue;
    parser.AppendData(bytes);
    for (const auto& event : parser.ParseAllMessages()) {
      if (!std::holds_alternative<Parser::ProtoMessagePtr>(event.second))
        continue;
      const auto& message = std::get<Parser::ProtoMessagePtr>(event.second);
      if (event.first == Parser::MessageType::BEST_GNSS_POS) {
        const auto& value = static_cast<const GnssBestPose&>(*message);
        ++decoded[0];
        auto found = positions.find(PositionKey(value));
        if (found != positions.end()) {
          ++matched[0];
          different[0] += !SamePosition(value, found->second);
        }
      } else if (event.first == Parser::MessageType::HEADING) {
        const auto& value = static_cast<const Heading&>(*message);
        ++decoded[1];
        auto found = headings.find(HeadingKey(value));
        if (found != headings.end()) {
          ++matched[1];
          different[1] += !SameHeading(value, found->second);
        }
      } else if (event.first == Parser::MessageType::OBSERVATION) {
        const auto& value = static_cast<const EpochObservation&>(*message);
        ++decoded[2];
        auto found = observations.find(ObservationKey(value));
        if (found != observations.end()) {
          ++matched[2];
          EXPECT_TRUE(value.has_receiver_id());
          EXPECT_EQ(value.receiver_id(), 0u);
          EXPECT_EQ(value.receiver_id(), found->second.receiver_id());
          different[2] += !SameObservation(value, found->second, &seen_signals,
                                           &initial_slip_differences);
        }
      } else if (event.first == Parser::MessageType::IMU) {
        const auto& value = static_cast<const Imu&>(*message);
        ++decoded[3];
        auto found = raw_imus.find(RawImuKey(value));
        if (found != raw_imus.end()) {
          ++matched[3];
          different[3] += !SameRfuVector(value.linear_acceleration(),
                                         found->second.linear_acceleration()) ||
                          !SameRfuVector(value.angular_velocity(),
                                         found->second.angular_velocity()) ||
                          !Near(value.measurement_span(),
                                found->second.measurement_span(), 1e-7);
        }
      } else if (event.first == Parser::MessageType::CORRECTED_IMU) {
        const auto& value = static_cast<const Ins&>(*message);
        ++decoded[4];
        auto found =
            corrected_imus.find(Milliseconds(value.measurement_time()));
        if (found != corrected_imus.end()) {
          ++matched[4];
          different[4] +=
              !SameRfuVector(value.linear_acceleration(),
                             found->second.imu().linear_acceleration()) ||
              !SameRfuVector(value.angular_velocity(),
                             found->second.imu().angular_velocity());
        }
      }
    }
  }
  const size_t recorded[] = {positions.size(), headings.size(),
                             observations.size(), raw_imus.size(),
                             corrected_imus.size()};
  const char* names[] = {"best_pose", "heading", "rover_observation", "raw_imu",
                         "corrected_imu"};
  for (int i = 0; i < 5; ++i) {
    std::cout << names[i] << ": recorded=" << recorded[i]
              << " decoded=" << decoded[i] << " matched=" << matched[i]
              << " different=" << different[i] << '\n';
    EXPECT_GT(matched[i], 0u);
    EXPECT_EQ(decoded[i], matched[i]) << names[i];
    EXPECT_EQ(different[i], 0u) << names[i];
  }
  std::cout << "first-seen signal slip differences (pre-record lock history "
               "unavailable): "
            << initial_slip_differences << '\n';
}

TEST_F(Rtcm3ParserTest, RecordedCorrectionsMatchBaseObservations) {
  const char* path = std::getenv("CGI230_RECORD_REPLAY");
  if (!path) GTEST_SKIP() << "Set CGI230_RECORD_REPLAY to an extracted record";
  std::ifstream input(path, std::ios::binary);
  ASSERT_TRUE(input.is_open());
  std::map<int64_t, EpochObservation> references;
  uint8_t type;
  std::string bytes;
  while (ReadEvent(&input, &type, &bytes)) {
    if (type == 7) Load(&references, bytes, ObservationKey);
  }
  ASSERT_FALSE(references.empty());
  const auto& first = references.begin()->second;
  Rtcm3Parser parser(true);
  SetReferenceTime(&parser, first.gnss_week(), first.gnss_second_s());
  input.clear();
  input.seekg(0);
  size_t decoded = 0, matched = 0, different = 0, initial_slip_differences = 0;
  std::set<SignalKey> seen_signals;
  while (ReadEvent(&input, &type, &bytes)) {
    if (type != 6) continue;
    parser.AppendData(bytes);
    for (const auto& event : parser.ParseAllMessages()) {
      if (event.first != Parser::MessageType::OBSERVATION) continue;
      const auto& msg = std::get<Parser::ProtoMessagePtr>(event.second);
      const auto& value = static_cast<const EpochObservation&>(*msg);
      ++decoded;
      const auto found = references.find(ObservationKey(value));
      if (found != references.end()) {
        ++matched;
        different += !SameObservation(value, found->second, &seen_signals,
                                      &initial_slip_differences);
        EXPECT_EQ(value.receiver_id(), found->second.receiver_id());
      }
    }
  }
  std::cout << "base_observation: recorded=" << references.size()
            << " decoded=" << decoded << " matched=" << matched
            << " different=" << different
            << " first-seen slip differences=" << initial_slip_differences
            << '\n';
  EXPECT_GT(matched, 0u);
  EXPECT_EQ(decoded, matched);
  EXPECT_EQ(different, 0u);
}

}  // namespace
}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
