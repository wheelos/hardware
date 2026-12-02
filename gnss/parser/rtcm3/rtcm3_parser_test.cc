// Copyright 2026 WheelOS. All Rights Reserved.

#include "modules/drivers/gnss/parser/rtcm3/rtcm3_parser.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

#include "gtest/gtest.h"

#include "modules/drivers/gnss/parser/rtcm_decode.h"

namespace apollo {
namespace drivers {
namespace gnss {

class Rtcm3ParserTest : public ::testing::Test {
 protected:
  bool Ephemeris(Rtcm3Parser* parser, int type, GnssEphemeris* output) {
    parser->rtcm_.buff[3] = static_cast<uint8_t>(type >> 4);
    parser->rtcm_.buff[4] = static_cast<uint8_t>((type & 15) << 4);
    if (!parser->ProcessEphemerides()) {
      return false;
    }
    output->CopyFrom(parser->ephemeris_);
    return true;
  }
  rtcm_t* State(Rtcm3Parser* parser) { return &parser->rtcm_; }
};

namespace {

TEST_F(Rtcm3ParserTest, PreservesSparseCodePhaseAndDopplerObservations) {
  obsd_t samples[3]{};
  samples[0].sat = satno(SYS_GLO, 19);
  samples[0].code[1] = CODE_L2P;
  samples[0].P[1] = 20000000;
  samples[0].SNR[1] = 43000;
  samples[0].LLI[1] = 1;
  samples[1].sat = satno(SYS_CMP, 60);
  samples[1].code[2] = CODE_L7I;
  samples[1].L[2] = 100000000;
  samples[1].SNR[2] = 40000;
  samples[2].sat = satno(SYS_GPS, 3);
  samples[2].code[0] = CODE_L2W;
  samples[2].code[4] = CODE_L1C;
  samples[2].D[4] = -123.5f;
  samples[2].SNR[4] = 42000;
  obs_t input{};
  input.n = 3;
  input.data = samples;
  EpochObservation output;
  FillObservation(input, &output);
  ASSERT_EQ(output.sat_obs_size(), 3);
  ASSERT_EQ(output.sat_obs(0).band_obs_size(), 1);
  const auto& band = output.sat_obs(0).band_obs(0);
  EXPECT_EQ(band.band_id(), GLO_G2);
  EXPECT_EQ(band.signal_code(), "2P");
  EXPECT_EQ(band.loss_lock_index(), 1);
  EXPECT_FLOAT_EQ(band.snr(), 43);
  EXPECT_EQ(output.sat_obs(1).band_obs(0).band_id(), BDS_B2);
  ASSERT_EQ(output.sat_obs(2).band_obs_size(), 1);
  const auto& doppler = output.sat_obs(2).band_obs(0);
  EXPECT_EQ(doppler.band_id(), GPS_L1);
  EXPECT_EQ(doppler.signal_code(), "1C");
  EXPECT_DOUBLE_EQ(doppler.pseudo_range(), 0);
  EXPECT_DOUBLE_EQ(doppler.carrier_phase(), 0);
  EXPECT_DOUBLE_EQ(doppler.doppler(), -123.5);
  EXPECT_FLOAT_EQ(doppler.snr(), 42);
}

TEST_F(Rtcm3ParserTest, ModernBdsBandsDoNotBecomeLegacyPCode) {
  obsd_t sample{};
  sample.sat = satno(SYS_CMP, 60);
  sample.code[0] = CODE_L1P;
  sample.code[1] = CODE_L5P;
  sample.code[3] = CODE_L6I;
  for (int index : {0, 1, 3}) {
    sample.P[index] = 20000000;
    sample.SNR[index] = 45000;
  }
  obs_t input{};
  input.n = 1;
  input.data = &sample;
  EpochObservation output;
  FillObservation(input, &output);
  ASSERT_EQ(output.sat_obs_size(), 1);
  ASSERT_EQ(output.sat_obs(0).band_obs_size(), 3);
  EXPECT_EQ(output.sat_obs(0).band_obs(0).band_id(), BDS_B1C);
  EXPECT_FALSE(output.sat_obs(0).band_obs(0).has_pseudo_type());
  EXPECT_EQ(output.sat_obs(0).band_obs(1).band_id(), BDS_B2A);
  EXPECT_EQ(output.sat_obs(0).band_obs(2).band_id(), BDS_B3);
  EXPECT_FLOAT_EQ(output.sat_obs(0).band_obs(2).snr(), 45);
}

TEST_F(Rtcm3ParserTest, GlonassEphemerisUsesPrnIndexAndKeepsHealth) {
  Rtcm3Parser parser(true);
  auto* state = State(&parser);
  state->ephsat = satno(SYS_GLO, 19);
  auto& orbit = state->nav.geph[18];
  orbit.sat = state->ephsat;
  orbit.pos[0] = 12345678;
  orbit.toe = gpst2time(2446, 100);
  orbit.tof = gpst2time(2446, 90);
  orbit.svh = 1;
  GnssEphemeris output;
  ASSERT_TRUE(Ephemeris(&parser, 1020, &output));
  EXPECT_EQ(output.gnss_type(), GLO_SYS);
  EXPECT_EQ(output.glonass_orbit().slot_prn(), 19);
  EXPECT_DOUBLE_EQ(output.glonass_orbit().position_x(), 12345678);
  EXPECT_EQ(output.glonass_orbit().raw_health(), 1);
  EXPECT_EQ(output.glonass_orbit().health(), 1);
  orbit.svh = 0;
  ASSERT_TRUE(Ephemeris(&parser, 1020, &output));
  EXPECT_EQ(output.glonass_orbit().raw_health(), 0);
  EXPECT_EQ(output.glonass_orbit().health(), 0);
}

TEST_F(Rtcm3ParserTest, GalileoEphemerisSelectsSdkSetAndSensorTime) {
  Rtcm3Parser parser(true);
  auto* state = State(&parser);
  state->ephsat = satno(SYS_GAL, 34);
  state->ephset = 1;
  auto& orbit = state->nav.eph[state->ephsat - 1 + MAXSAT];
  orbit.sat = state->ephsat;
  orbit.A = 5440.0 * 5440.0;
  orbit.toe = gpst2time(2446, 100);
  orbit.toc = gpst2time(2446, 90);
  orbit.f0 = 0.125;
  orbit.svh = 257;
  GnssEphemeris output;
  ASSERT_TRUE(Ephemeris(&parser, 1045, &output));
  EXPECT_EQ(output.gnss_type(), GAL_SYS);
  EXPECT_EQ(output.keppler_orbit().week_num(), 2446);
  EXPECT_DOUBLE_EQ(output.keppler_orbit().toc(), 90);
  EXPECT_DOUBLE_EQ(output.keppler_orbit().af0(), 0.125);
  EXPECT_EQ(output.keppler_orbit().navigation_message_source(), 1);
  EXPECT_EQ(output.keppler_orbit().health(), 257);
  EXPECT_EQ(output.keppler_orbit().health_status(), SAT_HEALTH_BAD);
  state->ephset = 0;
  state->nav.eph[state->ephsat - 1] = orbit;
  state->nav.eph[state->ephsat - 1].f0 = 0.25;
  ASSERT_TRUE(Ephemeris(&parser, 1046, &output));
  EXPECT_DOUBLE_EQ(output.keppler_orbit().af0(), 0.25);
  EXPECT_EQ(output.keppler_orbit().navigation_message_source(), 0);
}

TEST_F(Rtcm3ParserTest, RecordedCorrectionsContainAllFiveConstellations) {
  const auto* path = std::getenv("CGI230_RTCM_FILE");
  if (path == nullptr) {
    GTEST_SKIP() << "Set CGI230_RTCM_FILE to replay private correction data";
  }
  std::ifstream input(path, std::ios::binary);
  ASSERT_TRUE(input.is_open()) << path;
  Rtcm3Parser parser(true);
  std::map<GnssType, uint64_t> satellites;
  std::map<GnssBandID, uint64_t> bands;
  uint64_t epochs = 0;
  uint64_t input_signals = 0;
  uint64_t omitted_signals = 0;
  char bytes[997];
  while (input.read(bytes, sizeof(bytes)) || input.gcount() > 0) {
    parser.AppendData(std::string_view(bytes, input.gcount()));
    for (const auto& parsed : parser.ParseAllMessages()) {
      if (parsed.first != Parser::MessageType::OBSERVATION) {
        continue;
      }
      const auto obs = std::dynamic_pointer_cast<EpochObservation>(
          std::get<Parser::ProtoMessagePtr>(parsed.second));
      ASSERT_NE(obs, nullptr);
      ++epochs;
      input_signals += obs->input_signal_count();
      omitted_signals += obs->omitted_signal_count();
      EXPECT_EQ(obs->health_flag(), obs->sat_obs_size() == 0 ? 1u : 0u);
      EXPECT_EQ(obs->receiver_id(), 0x80000000u + 864);
      for (const auto& satellite : obs->sat_obs()) {
        ++satellites[satellite.sat_sys()];
        ASSERT_GT(satellite.band_obs_size(), 0);
        for (const auto& band : satellite.band_obs()) {
          ++bands[band.band_id()];
          EXPECT_LE(band.snr(), 63.75);
          EXPECT_LE(band.loss_lock_index(), 7);
        }
      }
    }
  }
  EXPECT_GT(epochs, 0);
  const auto* expected_epochs = std::getenv("CGI230_EXPECT_RTCM_EPOCHS");
  if (expected_epochs != nullptr) {
    EXPECT_EQ(epochs, std::stoull(expected_epochs));
  }
  const auto* expected_input = std::getenv("CGI230_EXPECT_RTCM_INPUT");
  if (expected_input != nullptr) {
    EXPECT_EQ(input_signals, std::stoull(expected_input));
  }
  const auto* expected_omitted = std::getenv("CGI230_EXPECT_RTCM_OMITTED");
  if (expected_omitted != nullptr) {
    EXPECT_EQ(omitted_signals, std::stoull(expected_omitted));
  }
  for (auto system : {GPS_SYS, GLO_SYS, GAL_SYS, BDS_SYS, QZS_SYS}) {
    EXPECT_GT(satellites[system], 0);
    std::cout << "rtcm_system=" << system
              << " satellite_epochs=" << satellites[system] << "\n";
  }
  for (auto band : {GPS_L1, GPS_L2, GPS_L5, GLO_G1, GLO_G2, GAL_E1, GAL_E5A,
                    GAL_E5B, BDS_B1, BDS_B3, QZS_L1, QZS_L2, QZS_L5}) {
    EXPECT_GT(bands[band], 0);
  }
  std::cout << "rtcm_observation_epochs=" << epochs
            << " input_signals=" << input_signals
            << " omitted_signals=" << omitted_signals << "\n";
}

}  // namespace
}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
