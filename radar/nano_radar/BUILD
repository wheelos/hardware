load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")

package(default_visibility = ["//visibility:public"])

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
    name = "nano_radar",
    module_name = "radar",
    components = [":libnano_radar.so"],
    files = {f: "conf/radar/nano_radar/" + f.split("/")[-1] for f in glob(["conf/*.txt", "conf/*.conf"], allow_empty = True)} |
            {f: "dag/radar/nano_radar/" + f.split("/")[-1] for f in glob(["dag/*.dag"], allow_empty = True)} |
            {f: "launch/radar/nano_radar/" + f.split("/")[-1] for f in glob(["launch/*.launch"], allow_empty = True)},
)

cc_library(
    name = "nano_radar_message_manager",
    srcs = ["nano_radar_message_manager.cc"],
    hdrs = ["nano_radar_message_manager.h"],
    include_prefix = "modules/drivers/radar/nano_radar",
    strip_include_prefix = "/nano_radar",
    deps = [
        "//nano_radar/protocol:drivers_nano_radar_protocol",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_sender",
        "@hardware.canbus//can_comm:message_manager_base",
        "@wheelos_common//modules/common/util:message_util",
    ],
)

cc_library(
    name = "nano_radar_lib",
    srcs = ["nano_radar_canbus_component.cc"],
    hdrs = ["nano_radar_canbus_component.h"],
    copts = ['-DMODULE_NAME=\\"nano_radar\\"'],
    include_prefix = "modules/drivers/radar/nano_radar",
    strip_include_prefix = "/nano_radar",
    deps = [
        ":nano_radar_message_manager",
        "//nano_radar/protocol:drivers_nano_radar_protocol",
        "@core//cyber",
        "@eigen",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_receiver",
        "@hardware.canbus//can_comm:message_manager_base",
        "@hardware.canbus//proto:sensor_canbus_conf_cc_proto",
        "@wheelos_common//modules/common/adapters:adapter_gflags",
        "@wheelos_common//modules/common/monitor_log",
    ],
    alwayslink = True,
)

cc_binary(
    name = "libnano_radar.so",
    linkshared = True,
    linkstatic = False,
    deps = [":nano_radar_lib"],
)
