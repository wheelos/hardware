"""Profile-selected LiDAR runtime inputs."""

load("@hardware.build//tools/hardware:defs.bzl", "enabled")

def selected_inputs(category):
    return enabled("with_lidar_hesai", ["//hesai:runtime_" + category]) + \
           enabled("with_lidar_livox", ["//livox:runtime_" + category]) + \
           enabled("with_lidar_lslidar", ["//lslidar:runtime_" + category]) + \
           enabled("with_lidar_rslidar", ["//rslidar:runtime_" + category]) + \
           enabled("with_lidar_seyond", ["//seyond:runtime_" + category]) + \
           enabled("with_lidar_vanjeelidar", ["//vanjeelidar:runtime_" + category]) + \
           enabled("with_lidar_velodyne", ["//velodyne:runtime_" + category])
