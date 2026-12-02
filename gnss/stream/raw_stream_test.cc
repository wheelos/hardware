// Copyright 2026 WheelOS. All Rights Reserved.

#include "modules/drivers/gnss/stream/raw_stream.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace apollo {
namespace drivers {
namespace gnss {
namespace {

class CommandStream : public hal::Stream {
 public:
  CommandStream() { status_ = Status::CONNECTED; }
  bool Connect() override {
    status_ = Status::CONNECTED;
    return true;
  }
  bool Disconnect() override {
    status_ = Status::DISCONNECTED;
    return true;
  }
  size_t read(uint8_t*, size_t) override { return 0; }
  size_t write(const uint8_t* data, size_t length) override {
    if (throw_on_write) {
      throw std::runtime_error("test write failure");
    }
    const auto size = std::min(length, max_write);
    writes.emplace_back(reinterpret_cast<const char*>(data), size);
    return size;
  }
  size_t max_write = std::numeric_limits<size_t>::max();
  bool throw_on_write = false;
  std::vector<std::string> writes;
};

}  // namespace

class RawStreamTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* database = std::getenv("GNSS_TEST_PROJ_DB");
    ASSERT_NE(database, nullptr);
    const std::string path(database);
    ASSERT_EQ(
        setenv("PROJ_DATA", path.substr(0, path.find_last_of('/')).c_str(), 1),
        0);
  }
  config::Config Config() {
    config::Config config;
    config.set_proj4_text(
        "+proj=utm +zone=50 +ellps=WGS84 +datum=WGS84 +units=m +no_defs");
    config.add_login_commands("LOG INSPVA ONTIME 0.01\r\n");
    config.add_logout_commands("UNLOGALL\r\n");
    return config;
  }
  void Streams(RawStream* raw, const std::shared_ptr<CommandStream>& data,
               const std::shared_ptr<CommandStream>& command) {
    raw->data_stream_ = data;
    raw->command_stream_ = command;
  }
  bool Login(RawStream* raw) { return raw->Login(); }
  bool Logout(RawStream* raw) { return raw->Logout(); }
  size_t Forward(RawStream* raw, const std::shared_ptr<CommandStream>& stream,
                 const std::string& data) {
    raw->out_rtk_stream_ = stream;
    return raw->ForwardRtcm(reinterpret_cast<const uint8_t*>(data.data()),
                            data.size());
  }
  uint64_t Forwarded(RawStream* raw) {
    return raw->rtk_forwarded_bytes_.load();
  }
  void Gga(RawStream* raw, const std::shared_ptr<CommandStream>& stream,
           const std::string& data) {
    raw->in_rtk_stream_ = stream;
    raw->PushGGAFromRtkTo(reinterpret_cast<const uint8_t*>(data.data()),
                          data.size());
  }
};

TEST_F(RawStreamTest, LoginAndLogoutUseCommandPortAndRegisterReconnectData) {
  RawStream raw(Config(), nullptr);
  auto data = std::make_shared<CommandStream>();
  auto command = std::make_shared<CommandStream>();
  Streams(&raw, data, command);
  ASSERT_TRUE(Login(&raw));
  ASSERT_EQ(command->writes.size(), 1);
  EXPECT_EQ(command->writes[0], Config().login_commands(0));
  ASSERT_TRUE(command->Login());
  ASSERT_EQ(command->writes.size(), 2);
  EXPECT_EQ(command->writes[1], Config().login_commands(0));
  EXPECT_TRUE(Logout(&raw));
  EXPECT_EQ(command->writes.back(), Config().logout_commands(0));
  EXPECT_TRUE(data->writes.empty());
}

TEST_F(RawStreamTest, DefaultCommandPortCanAliasDataPort) {
  RawStream raw(Config(), nullptr);
  auto data = std::make_shared<CommandStream>();
  Streams(&raw, data, data);
  EXPECT_TRUE(Login(&raw));
  EXPECT_TRUE(Logout(&raw));
  ASSERT_EQ(data->writes.size(), 2);
  EXPECT_EQ(data->writes[0], Config().login_commands(0));
  EXPECT_EQ(data->writes[1], Config().logout_commands(0));
}

TEST_F(RawStreamTest, PartialAndThrowingCommandWritesFailWithoutFalseSuccess) {
  auto config = Config();
  config.set_wheel_parameters("WHEELVELOCITYCONFIG\r\n");
  RawStream raw(config, nullptr);
  auto data = std::make_shared<CommandStream>();
  auto command = std::make_shared<CommandStream>();
  Streams(&raw, data, command);
  command->max_write = 1;
  EXPECT_FALSE(Login(&raw));
  EXPECT_FALSE(Logout(&raw));
  command->throw_on_write = true;
  EXPECT_FALSE(Login(&raw));
  EXPECT_FALSE(Logout(&raw));
  EXPECT_TRUE(data->writes.empty());
}

TEST_F(RawStreamTest, WheelParametersParticipateInCheckedReconnectLogin) {
  auto config = Config();
  config.clear_login_commands();
  config.set_wheel_parameters("WHEELVELOCITYCONFIG\r\n");
  RawStream raw(config, nullptr);
  auto data = std::make_shared<CommandStream>();
  auto command = std::make_shared<CommandStream>();
  Streams(&raw, data, command);
  command->max_write = 1;
  EXPECT_FALSE(Login(&raw));
  command->max_write = std::numeric_limits<size_t>::max();
  ASSERT_TRUE(Login(&raw));
  EXPECT_EQ(command->writes.back(), config.wheel_parameters());
  ASSERT_TRUE(command->Login());
  EXPECT_EQ(command->writes.back(), config.wheel_parameters());
  EXPECT_TRUE(data->writes.empty());
}

TEST_F(RawStreamTest, CorrectionForwardingHandlesPartialAndFailedWrites) {
  RawStream raw(Config(), nullptr);
  auto stream = std::make_shared<CommandStream>();
  stream->max_write = 2;
  EXPECT_EQ(5u, Forward(&raw, stream, "abcde"));
  EXPECT_EQ(5u, Forwarded(&raw));
  ASSERT_EQ(3u, stream->writes.size());
  EXPECT_EQ("ab", stream->writes[0]);
  EXPECT_EQ("cd", stream->writes[1]);
  EXPECT_EQ("e", stream->writes[2]);
  stream->max_write = 0;
  EXPECT_EQ(0u, Forward(&raw, stream, "ab"));
  stream->throw_on_write = true;
  EXPECT_EQ(0u, Forward(&raw, stream, "ab"));
  EXPECT_EQ(5u, Forwarded(&raw));
}

TEST_F(RawStreamTest, DuplexGgaForwardsOnlyCompleteValidSentences) {
  RawStream raw(Config(), nullptr);
  auto stream = std::make_shared<CommandStream>();
  const std::string sentence =
      "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n";
  Gga(&raw, stream, sentence.substr(0, 15));
  EXPECT_TRUE(stream->writes.empty());
  Gga(&raw, stream, sentence.substr(15));
  ASSERT_EQ(1u, stream->writes.size());
  EXPECT_EQ(sentence, stream->writes[0]);
  Gga(&raw, stream, "$GPGGA,invalid*00\r\n");
  EXPECT_EQ(1u, stream->writes.size());
}

}  // namespace gnss
}  // namespace drivers
}  // namespace apollo
