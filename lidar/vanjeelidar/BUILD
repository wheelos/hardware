load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

VANJEE_COPTS = ['-DMODULE_NAME=\\"vanjeelidar\\"']

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
        "params/*.csv",
    ]),
)

filegroup(
    name = "runtime_confs",
    srcs = glob(["conf/*.txt"], allow_empty = True),
)

filegroup(
    name = "runtime_dags",
    srcs = glob(["dag/*.dag"], allow_empty = True),
)

filegroup(
    name = "runtime_launches",
    srcs = glob(["launch/*.launch"], allow_empty = True),
)

filegroup(
    name = "runtime_assets",
    srcs = glob(["params/*.csv"]),
)

runtime_module(
    name = "vanjeelidar",
    module_name = "lidar",
    components = [":libvanjeelidar_component.so"],
    confs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
    dags = glob(["dag/*.dag"], allow_empty = True),
    launches = glob(["launch/*.launch"], allow_empty = True),
    assets = [":runtime_assets"],
)

cc_binary(
    name = "libvanjeelidar_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [
        ":vanjeelidar_component_lib",
    ],
)

cc_library(
    name = "measurement_conversion",
    srcs = ["src/measurement_conversion.cc"],
    hdrs = ["src/measurement_conversion.h"],
    include_prefix = "modules/drivers/lidar/vanjeelidar",
    strip_include_prefix = "/vanjeelidar",
    deps = [
        "//vanjeelidar/proto:vanjeelidar_cc_proto",
        "@vanjee-lidar-sdk//:vanjee_driver",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:pointcloud_cc_proto",
    ],
)

cc_test(
    name = "measurement_conversion_test",
    size = "small",
    srcs = ["src/measurement_conversion_test.cc"],
    deps = [
        ":measurement_conversion",
        "@com_google_googletest//:gtest_main",
    ],
)

cc_library(
    name = "vanjeelidar_component_lib",
    srcs = [
        "src/vanjeelidar_component.cpp",
    ],
    hdrs = [
        "src/vanjeelidar_component.h",
    ],
    copts = VANJEE_COPTS,
    include_prefix = "modules/drivers/lidar/vanjeelidar",
    strip_include_prefix = "/vanjeelidar",
    deps = [
        ":measurement_conversion",
        "//common:lidar_common",
        "//vanjeelidar/proto:vanjeelidar_cc_proto",
        "//vanjeelidar/proto:vanjeelidar_config_cc_proto",
        "@core//cyber/common:resource_manager",
        "@vanjee-lidar-sdk//:vanjee_driver",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:pointcloud_cc_proto",
    ],
    alwayslink = True,
)
