load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

LIVOX_COPTS = ['-DMODULE_NAME=\\"livox\\"']

cc_binary(
    name = "liblivox_component.so",
    linkshared = True,
    linkstatic = False,
    deps = [":livox_component_lib"],
)

cc_library(
    name = "livox_component_lib",
    srcs = [
        "component/livox_component.cpp",
    ],
    hdrs = [
        "component/livox_component.h",
    ],
    copts = LIVOX_COPTS,
    include_prefix = "modules/drivers/lidar/livox",
    strip_include_prefix = "/livox",
    deps = [
        "//common:lidar_common",
        "//livox/proto:livox_cc_proto",
        "@livox-sdk",
    ],
    alwayslink = True,
)

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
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
    name = "livox",
    module_name = "lidar",
    components = [":liblivox_component.so"],
    confs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
    dags = glob(["dag/*.dag"], allow_empty = True),
    launches = glob(["launch/*.launch"], allow_empty = True),
    assets = glob(["correction/*/*.dat", "correction/*/*.csv", "params/*.yaml"], allow_empty = True),
)
