load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")
load("@rules_pkg//pkg:mappings.bzl", "pkg_attributes", "pkg_filegroup", "pkg_files", "strip_prefix")

package(default_visibility = ["//visibility:public"])

pkg_files(
    name = "package_files_data",
    srcs = [":runtime_data"],
    attributes = pkg_attributes(mode = "0644"),
    prefix = "drivers/addition_data/conti_radar",
    strip_prefix = strip_prefix.from_root("conti_radar"),
)

pkg_files(
    name = "package_files_libraries",
    srcs = [":libconti_radar.so"],
    attributes = pkg_attributes(mode = "0755"),
    prefix = "drivers/lib/conti_radar",
    strip_prefix = strip_prefix.from_root("conti_radar"),
)

pkg_filegroup(
    name = "package_files",
    srcs = [
        ":package_files_data",
        ":package_files_libraries",
    ],
)

filegroup(
    name = "runtime_data",
    srcs = glob([
        "conf/*.txt",
        "dag/*.dag",
        "launch/*.launch",
    ]),
)

cc_library(
    name = "conti_radar_message_manager",
    srcs = ["conti_radar_message_manager.cc"],
    hdrs = ["conti_radar_message_manager.h"],
    include_prefix = "modules/drivers/radar/conti_radar",
    strip_include_prefix = "/conti_radar",
    deps = [
        "//conti_radar/protocol:drivers_conti_radar_protocol",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_sender",
        "@hardware.canbus//can_comm:message_manager_base",
        "@wheelos_common//modules/common/util:util_tool",
    ],
)

cc_library(
    name = "conti_radar_canbus_lib",
    srcs = ["conti_radar_canbus_component.cc"],
    hdrs = ["conti_radar_canbus_component.h"],
    copts = ['-DMODULE_NAME=\\"conti_radar\\"'],
    include_prefix = "modules/drivers/radar/conti_radar",
    strip_include_prefix = "/conti_radar",
    deps = [
        ":conti_radar_message_manager",
        "//conti_radar/protocol:drivers_conti_radar_protocol",
        "@core//cyber",
        "@eigen",
        "@hardware.canbus//can_client:can_client_factory",
        "@hardware.canbus//can_comm:can_receiver",
        "@hardware.canbus//can_comm:message_manager_base",
        "@hardware.canbus//proto:sensor_canbus_conf_cc_proto",
        "@wheelos_common//modules/common/adapters:adapter_gflags",
        "@wheelos_common//modules/common/monitor_log",
        "@wheelos_msgs//wheelos_msgs/localization_msgs:localization_cc_proto",
        "@wheelos_msgs//wheelos_msgs/localization_msgs:pose_cc_proto",
    ],
    alwayslink = True,
)

cc_binary(
    name = "libconti_radar.so",
    linkshared = True,
    linkstatic = False,
    deps = [":conti_radar_canbus_lib"],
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
    name = "conti_radar",
    module_name = "radar",
    components = [":libconti_radar.so"],
    files = {f: "conf/radar/conti_radar/" + f.split("/")[-1] for f in glob(["conf/*.txt", "conf/*.conf"], allow_empty = True)} |
            {f: "dag/radar/conti_radar/" + f.split("/")[-1] for f in glob(["dag/*.dag"], allow_empty = True)} |
            {f: "launch/radar/conti_radar/" + f.split("/")[-1] for f in glob(["launch/*.launch"], allow_empty = True)},
)
