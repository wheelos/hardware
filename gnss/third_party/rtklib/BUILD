load("@rules_cc//cc:cc_binary.bzl", "cc_binary")
load("@rules_cc//cc:defs.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "rtklib",
    srcs = [
        "novatel.c",
        "rcvraw.c",
        "rtcm.c",
        "rtcm3.c",
        "rtkcmn.c",
    ],
    hdrs = ["rtklib.h"],
    copts = ["-Dcrc32=rtk_crc32"],
    linkstatic = True,
    alwayslink = True,
)

cc_binary(
    name = "librtklib.so",
    linkshared = True,
    linkstatic = False,
    deps = [":rtklib"],
)
