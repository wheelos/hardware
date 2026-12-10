load("@core//runtime:runtime.bzl", "runtime_module")
load("@rules_pkg//pkg:mappings.bzl", "pkg_attributes", "pkg_filegroup", "pkg_files", "strip_prefix")

package(default_visibility = ["//visibility:public"])

pkg_files(
    name = "package_files_data",
    srcs = [":runtime_data"],
    attributes = pkg_attributes(mode = "0644"),
    prefix = "drivers/addition_data/lidar/velodyne",
    strip_prefix = strip_prefix.from_root("velodyne"),
)

pkg_files(
    name = "package_files_libraries",
    srcs = [
        "//velodyne/compensator:libvelodyne_compensator_component.so",
        "//velodyne/driver:libvelodyne_driver_component.so",
        "//velodyne/fusion:libvelodyne_fusion_component.so",
        "//velodyne/parser:libvelodyne_convert_component.so",
    ],
    attributes = pkg_attributes(mode = "0755"),
    prefix = "drivers/lib/lidar/velodyne",
    strip_prefix = strip_prefix.from_pkg(),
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
    name = "velodyne",
    module_name = "lidar",
    components = [
        "//velodyne/compensator:libvelodyne_compensator_component.so",
        "//velodyne/driver:libvelodyne_driver_component.so",
        "//velodyne/fusion:libvelodyne_fusion_component.so",
        "//velodyne/parser:libvelodyne_convert_component.so",
    ],
    confs = glob(["conf/*.txt", "conf/*.conf"], allow_empty = True),
    dags = glob(["dag/*.dag"], allow_empty = True),
    launches = glob(["launch/*.launch"], allow_empty = True),
    assets = glob(["correction/*/*.dat", "correction/*/*.csv", "params/*.yaml"], allow_empty = True),
)
