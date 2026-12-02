load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "novatel_parser",
    srcs = ["novatel_parser.cc"],
    hdrs = [
        "novatel_messages.h",
        "novatel_parser.h",
    ],
    include_prefix = "modules/drivers/gnss/parser/novatel",
    strip_include_prefix = "/parser/novatel",
    visibility = ["//visibility:public"],
    deps = [
        "//parser",
        "//parser:rtcm_decode",
        "//proto:config_cc_proto",
        "@rtklib",
        "//util",
        "@core//cyber",
        "@wheelos_common//modules/common/adapters:adapter_gflags",
        "@wheelos_common//modules/common/util:time_conversion",
        "@wheelos_msgs//wheelos_msgs/basic_msgs:error_code_cc_proto",
        "@wheelos_msgs//wheelos_msgs/basic_msgs:geometry_cc_proto",
        "@wheelos_msgs//wheelos_msgs/basic_msgs:header_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:gnss_best_pose_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:gnss_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:gnss_raw_observation_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:heading_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:imu_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:ins_cc_proto",
    ],
)

cc_test(
    name = "novatel_parser_test",
    size = "small",
    srcs = ["novatel_parser_test.cc"],
    data = ["//:test_data/novatel.bin"],
    env = {"NOVATEL_TEST_CAPTURE": "$(rlocationpath //:test_data/novatel.bin)"},
    deps = [
        ":novatel_parser",
        "@bazel_tools//tools/cpp/runfiles",
        "@com_google_googletest//:gtest_main",
        "@wheelos_common//modules/common/util:time_conversion",
    ],
)

cc_test(
    name = "record_replay_test",
    size = "large",
    srcs = ["record_replay_test.cc"],
    deps = [
        ":novatel_parser",
        "//parser/rtcm3:rtcm3_parser",
        "@com_google_googletest//:gtest_main",
        "@wheelos_msgs//wheelos_msgs/localization_msgs:imu_cc_proto",
    ],
)
