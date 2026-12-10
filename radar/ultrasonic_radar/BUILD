load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "conf/*.conf",
        "dag/*.dag",
        "launch/*.launch",
    ]),
)

cc_library(
    name = "ultrasonic_radar_message_manager",
    srcs = ["ultrasonic_radar_message_manager.cc"],
    hdrs = ["ultrasonic_radar_message_manager.h"],
    include_prefix = "modules/drivers/radar/ultrasonic_radar",
    strip_include_prefix = "/ultrasonic_radar",
    deps = [
        "@hardware.canbus//:sensor_gflags",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_sender",
        "@hardware.canbus//can_comm:message_manager_base",
        "@wheelos_common//modules/common/util:util_tool",
        "@wheelos_msgs//wheelos_msgs/basic_msgs:header_cc_proto",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:ultrasonic_radar_cc_proto",
    ],
)

#  cc_test(
#    name = "ultrasonic_radar_message_manager_test",
#    size = "small",
#     srcs = ["ultrasonic_radar_message_manager_test.cc"],
#     deps = [
#         "ultrasonic_radar_message_manager",
#         "@com_google_googletest//:gtest_main",
#     ],
# )

cc_library(
    name = "ultrasonic_radar_canbus_lib",
    srcs = ["ultrasonic_radar_canbus.cc"],
    hdrs = ["ultrasonic_radar_canbus.h"],
    include_prefix = "modules/drivers/radar/ultrasonic_radar",
    strip_include_prefix = "/ultrasonic_radar",
    deps = [
        ":ultrasonic_radar_message_manager",
        "//ultrasonic_radar/proto:ultrasonic_radar_conf_cc_proto",
        "@hardware.canbus//:sensor_gflags",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_receiver",
        "@hardware.canbus//can_comm:message_manager_base",
        "@hardware.canbus//proto:sensor_canbus_conf_cc_proto",
        "@wheelos_common//modules/common/monitor_log",
        "@wheelos_common//modules/common/status",
    ],
)

# cc_test(
#     name = "ultrasonic_radar_canbus_test",
#     size = "small",
#     srcs = ["ultrasonic_radar_canbus_test.cc"],
#     deps = [
#         ":ultrasonic_radar_canbus_lib",
#         ":ultrasonic_radar_message_manager",
#         "@com_google_googletest//:gtest_main",
#     ],
# )

cc_library(
    name = "ultrasonic_radar_canbus_component_lib",
    srcs = ["ultrasonic_radar_canbus_component.cc"],
    hdrs = ["ultrasonic_radar_canbus_component.h"],
    copts = ['-DMODULE_NAME=\\"ultrasonic_radar_canbus\\"'],
    include_prefix = "modules/drivers/radar/ultrasonic_radar",
    strip_include_prefix = "/ultrasonic_radar",
    deps = [
        ":ultrasonic_radar_canbus_lib",
        "@wheelos_common//modules/common/adapters:adapter_gflags",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:ultrasonic_radar_cc_proto",
    ],
    alwayslink = True,
)

cc_binary(
    name = "libultrasonic_radar_canbus_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [":ultrasonic_radar_canbus_component_lib"],
)

filegroup(
    name = "runtime_confs",
    srcs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
)

filegroup(
    name = "runtime_dags",
    srcs = glob(["dag/*.dag"], allow_empty = True),
)

filegroup(
    name = "runtime_launches",
    srcs = glob(["launch/*.launch"], allow_empty = True),
)

runtime_module(
    name = "ultrasonic_radar",
    module_name = "radar",
    components = [":libultrasonic_radar_canbus_component.so"],
    files = {f: "conf/radar/ultrasonic_radar/" + f.split("/")[-1] for f in glob(["conf/*.txt", "conf/*.conf"], allow_empty = True)} |
            {f: "dag/radar/ultrasonic_radar/" + f.split("/")[-1] for f in glob(["dag/*.dag"], allow_empty = True)} |
            {f: "launch/radar/ultrasonic_radar/" + f.split("/")[-1] for f in glob(["launch/*.launch"], allow_empty = True)},
)
