load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
        "params/*.yaml",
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
    name = "lslidar",
    module_name = "lidar",
    components = [":liblslidar_component.so"],
    confs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
    dags = glob(["dag/*.dag"], allow_empty = True),
    launches = glob(["launch/*.launch"], allow_empty = True),
    assets = glob(["correction/*/*.dat", "correction/*/*.csv", "params/*.yaml"], allow_empty = True),
)

cc_binary(
    name = "liblslidar_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [
        ":lslidar_component_lib",
    ],
)

cc_library(
    name = "lslidar_component_lib",
    srcs = ["component/lslidar_component.cpp"],
    hdrs = ["component/lslidar_component.h"],
    copts = ['-DMODULE_NAME=\\"lslidar\\"'],
    include_prefix = "modules/drivers/lidar/lslidar",
    strip_include_prefix = "/lslidar",
    deps = [
        "//common:lidar_common",
        "//lslidar/driver",
        "//lslidar/parser:convert",
        "@core//cyber",
    ],
    alwayslink = True,
)
