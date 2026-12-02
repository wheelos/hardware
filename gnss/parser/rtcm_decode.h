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

#include "rtklib.h"
// RTKLIB's function-like macros collide with C++ mutex names.
#undef lock
#undef unlock

#include "wheelos_msgs/sensor_msgs/gnss_raw_observation.pb.h"

namespace apollo {
namespace drivers {
namespace gnss {

static inline int baud_obs_num(int type) {
  switch (type) {
    case 1002:  // gps L1 only
      return 1;

    case 1004:  // gps L1/L1
      return 2;

    case 1010:  // glonass L1 only
      return 0;

    case 1012:  // glonass L1 & L2
      return 2;

    case 1125:
    case 1005:  // station arp, for pose, no antenna height
    case 1006:  // station arp, with antenna height
    case 1007:  // antenna descriptor
    case 1008:  // antenna descriptor&  serial number
    case 1019:  // gps ephemerides
    case 1020:  // glonass ephemerides
    case 1033:  // receiver and antenna descriptor, for station
    case 1044:  // qzss ephemerides
    case 1045:  // galileo F/NAV
    case 1046:  // galileo I/NAV
    default:
      return 0;
  }
}

static inline bool gnss_sys(int message_type,
                            apollo::drivers::gnss::GnssType* gnss_type) {
  switch (message_type) {
    case 1019:  // gps ephemerides
      *gnss_type = apollo::drivers::gnss::GnssType::GPS_SYS;
      break;

    case 1020:  // glonass ephemerides
      *gnss_type = apollo::drivers::gnss::GnssType::GLO_SYS;
      break;

    case 1045:  // galileo F/NAV
    case 1046:  // galileo I/NAV
      *gnss_type = apollo::drivers::gnss::GnssType::GAL_SYS;
      break;

    case 1042:  // beidou ephemerides
      *gnss_type = apollo::drivers::gnss::GnssType::BDS_SYS;
      break;

    case 1044:  // qzss ephemerides
      *gnss_type = QZS_SYS;
      break;
    default:
      return false;
  }
  return true;
}

static inline bool gnss_sys_type(int sys_id,
                                 apollo::drivers::gnss::GnssType* gnss_type) {
  switch (sys_id) {
    case SYS_GPS:
      *gnss_type = apollo::drivers::gnss::GnssType::GPS_SYS;
      break;

    case SYS_CMP:
      *gnss_type = apollo::drivers::gnss::GnssType::BDS_SYS;
      break;

    case SYS_GLO:
      *gnss_type = apollo::drivers::gnss::GnssType::GLO_SYS;
      break;

    case SYS_GAL:
      *gnss_type = apollo::drivers::gnss::GnssType::GAL_SYS;
      break;
    case SYS_QZS:
      *gnss_type = QZS_SYS;
      break;
    case SYS_SBS:
      *gnss_type = SBAS_SYS;
      break;

    default:
      AINFO << "Not support sys id: " << sys_id;
      return false;
  }
  return true;
}

static inline bool gnss_baud_id(apollo::drivers::gnss::GnssType sys_type,
                                int seq,
                                apollo::drivers::gnss::GnssBandID* baud_id) {
  switch (sys_type) {
    case apollo::drivers::gnss::GnssType::GPS_SYS:
      if (seq == 0) {
        *baud_id = apollo::drivers::gnss::GnssBandID::GPS_L1;
      } else if (seq == 1) {
        *baud_id = apollo::drivers::gnss::GnssBandID::GPS_L2;
      } else if (seq == 2) {
        *baud_id = apollo::drivers::gnss::GnssBandID::GPS_L5;
      } else {
        AINFO << "Not support gps baud seq : " << seq;
        return false;
      }
      break;

    case apollo::drivers::gnss::GnssType::BDS_SYS:
      if (seq == 0) {
        *baud_id = apollo::drivers::gnss::GnssBandID::BDS_B1;
      } else if (seq == 1) {
        *baud_id = apollo::drivers::gnss::GnssBandID::BDS_B2;
      } else if (seq == 2) {
        *baud_id = apollo::drivers::gnss::GnssBandID::BDS_B3;
      } else {
        AINFO << "Not support beidou baud seq : " << seq;
        return false;
      }
      break;

    case apollo::drivers::gnss::GnssType::GLO_SYS:
      if (seq == 0) {
        *baud_id = apollo::drivers::gnss::GnssBandID::GLO_G1;
      } else if (seq == 1) {
        *baud_id = apollo::drivers::gnss::GnssBandID::GLO_G2;
      } else {
        AINFO << "Not support beidou glonass seq : " << seq;
        return false;
      }
      break;

    default:
      AINFO << "Not support sys " << static_cast<int>(sys_type) << ", seq "
            << seq;
      return false;
  }
  return true;
}

static inline bool gnss_time_type(
    apollo::drivers::gnss::GnssType sys_type,
    apollo::drivers::gnss::GnssTimeType* time_type) {
  switch (sys_type) {
    case apollo::drivers::gnss::GnssType::GPS_SYS:
      *time_type = apollo::drivers::gnss::GnssTimeType::GPS_TIME;
      break;

    case apollo::drivers::gnss::GnssType::BDS_SYS:
      *time_type = apollo::drivers::gnss::GnssTimeType::BDS_TIME;
      break;

    case apollo::drivers::gnss::GnssType::GLO_SYS:
      *time_type = apollo::drivers::gnss::GnssTimeType::GLO_TIME;
      break;

    case apollo::drivers::gnss::GnssType::GAL_SYS:
      *time_type = apollo::drivers::gnss::GnssTimeType::GAL_TIME;
      break;
    case QZS_SYS:
    case SBAS_SYS:
      *time_type = GPS_TIME;
      break;

    default:
      AINFO << "Not support sys " << static_cast<int>(sys_type);
      return false;
  }
  return true;
}

static inline GnssBandID ObservationBand(GnssType system, unsigned char code) {
  const char frequency = code2obs(code)[0];
  switch (system) {
    case GPS_SYS:
      return frequency == '1'   ? GPS_L1
             : frequency == '2' ? GPS_L2
             : frequency == '5' ? GPS_L5
                                : BAND_UNKNOWN;
    case GLO_SYS:
      return frequency == '1'   ? GLO_G1
             : frequency == '2' ? GLO_G2
             : frequency == '3' ? GLO_G3
                                : BAND_UNKNOWN;
    case BDS_SYS:
      return frequency == '1' ? BDS_B1C
             : code == CODE_L2I || code == CODE_L2Q || code == CODE_L2X ? BDS_B1
             : frequency == '7'                                         ? BDS_B2
             : frequency == '6'                                         ? BDS_B3
             : frequency == '5' ? BDS_B2A
             : frequency == '8' ? BDS_B2AB
                                : BAND_UNKNOWN;
    case GAL_SYS:
      return frequency == '1'   ? GAL_E1
             : frequency == '5' ? GAL_E5A
             : frequency == '7' ? GAL_E5B
             : frequency == '6' ? GAL_E6
             : frequency == '8' ? GAL_E5
                                : BAND_UNKNOWN;
    case QZS_SYS:
      return frequency == '1'   ? QZS_L1
             : frequency == '2' ? QZS_L2
             : frequency == '5' ? QZS_L5
             : frequency == '6' ? QZS_L6
                                : BAND_UNKNOWN;
    case SBAS_SYS:
      return frequency == '1'   ? SBAS_L1
             : frequency == '5' ? SBAS_L5
                                : BAND_UNKNOWN;
    default:
      return BAND_UNKNOWN;
  }
}

static inline void FillObservation(const obs_t& observations,
                                   EpochObservation* output) {
  output->clear_sat_obs();
  for (int i = 0; i < observations.n; ++i) {
    const auto& input = observations.data[i];
    int prn = 0;
    GnssType system;
    if (!gnss_sys_type(satsys(input.sat, &prn), &system)) {
      continue;
    }
    SatelliteObservation satellite;
    satellite.set_sat_prn(prn);
    satellite.set_sat_sys(system);
    for (int j = 0; j < NFREQ + NEXOBS; ++j) {
      if (input.code[j] == CODE_NONE ||
          (input.L[j] == 0.0 && input.P[j] == 0.0 && input.D[j] == 0.0)) {
        continue;
      }
      auto* band = satellite.add_band_obs();
      band->set_band_id(ObservationBand(system, input.code[j]));
      band->set_signal_code(code2obs(input.code[j]));
      const bool legacy_code = system == GPS_SYS || system == GLO_SYS ||
                               system == QZS_SYS || system == SBAS_SYS;
      if (legacy_code && input.code[j] == CODE_L1C) {
        band->set_pseudo_type(CORSE_CODE);
      } else if (legacy_code &&
                 (input.code[j] == CODE_L1P || input.code[j] == CODE_L2P)) {
        band->set_pseudo_type(PRECISION_CODE);
      }
      band->set_pseudo_range(input.P[j]);
      band->set_carrier_phase(input.L[j]);
      band->set_doppler(input.D[j]);
      band->set_loss_lock_index(input.LLI[j]);
      band->set_snr(input.SNR[j] * SNR_UNIT);
    }
    if (satellite.band_obs_size() != 0) {
      satellite.set_band_obs_num(satellite.band_obs_size());
      output->add_sat_obs()->Swap(&satellite);
    }
  }
  output->set_sat_obs_num(output->sat_obs_size());
  if (output->sat_obs_size() == 0) {
    output->set_health_flag(1);
  }
}

static inline void FillBroadcastHealth(uint32_t raw_health,
                                       KepplerOrbit* output) {
  output->set_health(raw_health);
  output->set_health_status(raw_health == 0 ? SAT_HEALTH_GOOD : SAT_HEALTH_BAD);
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
