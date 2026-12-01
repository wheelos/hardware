load("@core//runtime:runtime.bzl", "runtime_module", "runtime_resources")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

ROBOSENSE_COPTS = ['-DMODULE_NAME=\\"rslidar\\"']

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
    ]),
)

runtime_resources(
    name = "runtime_resources",
    files = [":runtime_data"],
    module_name = "rslidar",
)

runtime_module(
    name = "rslidar",
    components = [":librslidar_component.so"],
    resources = [":runtime_resources"],
)

cc_binary(
    name = "librslidar_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [
        ":rslidar_component_lib",
    ],
)

cc_library(
    name = "rslidar_component_lib",
    srcs = [
        "driver/rslidar_component.cpp",
    ],
    hdrs = [
        "driver/rslidar_component.h",
    ],
    copts = ROBOSENSE_COPTS,
    include_prefix = "modules/drivers/lidar/rslidar",
    linkopts = [
        "-lpcap",
    ],
    strip_include_prefix = "/rslidar",
    deps = [
        "//common:lidar_common",
        "//rslidar/proto:rslidar_cc_proto",
        "//rslidar/proto:rslidar_config_cc_proto",
        "@robosense-lidar-sdk//:rs_driver",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:pointcloud_cc_proto",
    ],
    alwayslink = True,
)
