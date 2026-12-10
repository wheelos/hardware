load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

HESAI_COPTS = ['-DMODULE_NAME=\\"hesai\\"']

cc_binary(
    name = "libhesai_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [":hesai_component_lib"],
)

cc_library(
    name = "hesai_component_lib",
    srcs = [
        "driver/hesai_component.cc",
    ],
    hdrs = [
        #        "driver/driver.h",
        "driver/hesai_component.h",
    ],
    copts = HESAI_COPTS + [
        "-fopenmp",
    ],
    include_prefix = "modules/drivers/lidar/hesai",
    linkopts = [
        "-lgomp",
        "-lssl",
        "-pthread",
        "-lm",
    ],
    strip_include_prefix = "/hesai",
    deps = [
        "//common:lidar_common",
        "//hesai/proto:hesai_cc_proto",
        "//hesai/proto:hesai_config_cc_proto",
        "@core//cyber",
        "@core//cyber/common:resource_manager",
        "@hesai-lidar-sdk//:hesai_sdk_lib",
        "@wheelos_msgs//wheelos_msgs/sensor_msgs:pointcloud_cc_proto",
    ],
    alwayslink = True,
)

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
        "correction/*/*.dat",
        "correction/*/*.csv",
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
    srcs = glob(["correction/*/*.dat", "correction/*/*.csv", "params/*.yaml"], allow_empty = True),
)

runtime_module(
    name = "hesai",
    module_name = "lidar",
    components = [":libhesai_component.so"],
    confs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
    dags = glob(["dag/*.dag"], allow_empty = True),
    launches = glob(["launch/*.launch"], allow_empty = True),
    assets = glob(["correction/*/*.dat", "correction/*/*.csv", "params/*.yaml"], allow_empty = True),
)
