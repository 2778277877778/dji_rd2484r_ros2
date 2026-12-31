"""EXPERIMENTAL / UNVERIFIED read-only hardware ingress.

This launch never commands the motor, writes CAN, accesses radar memory or
flashes firmware.  It only reads:
  * hardware_bridge: read-only TCP client of the upstream T40R bridge
    (sends HEARTBEAT only to keep the connection alive), or
  * hardware_udp: passive UDP listener on port 40204.

The pinout, supply, motor and bridge setup are NOT validated by this project.
Read docs/hardware.md before connecting anything.
"""

import os

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument
from launch.conditions import IfCondition
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from launch_ros.parameter_descriptions import ParameterValue


def generate_launch_description():
    bringup_share = get_package_share_directory("dji_rd2484r_bringup")
    rviz_config = os.path.join(bringup_share, "rviz", "radar.rviz")

    mode = LaunchConfiguration("mode")
    host = LaunchConfiguration("host")
    port = LaunchConfiguration("port")
    bind_address = LaunchConfiguration("bind_address")
    udp_port = LaunchConfiguration("udp_port")
    rviz = LaunchConfiguration("rviz")
    range_max_m = LaunchConfiguration("range_max_m")

    args = [
        DeclareLaunchArgument("mode", default_value="hardware_bridge",
                              description="hardware_bridge or hardware_udp (read-only)"),
        DeclareLaunchArgument("host", default_value="192.168.9.1",
                              description="Upstream T40R bridge host"),
        DeclareLaunchArgument("port", default_value="46000",
                              description="Upstream T40R bridge TCP port"),
        DeclareLaunchArgument("bind_address", default_value="0.0.0.0"),
        DeclareLaunchArgument("udp_port", default_value="40204"),
        DeclareLaunchArgument("rviz", default_value="true"),
        DeclareLaunchArgument("range_max_m", default_value="70.0"),
    ]

    radar_node = Node(
        package="dji_rd2484r_driver",
        executable="radar_node",
        name="radar_node",
        parameters=[{
            "mode": ParameterValue(mode, value_type=str),
            "frame_id": "rd2484r_link",
            "bridge_host": ParameterValue(host, value_type=str),
            "bridge_port": ParameterValue(port, value_type=int),
            "udp_bind_address": ParameterValue(bind_address, value_type=str),
            "udp_port": ParameterValue(udp_port, value_type=int),
        }],
        output="screen",
    )

    return LaunchDescription(args + [
        Node(
            package="tf2_ros",
            executable="static_transform_publisher",
            name="radar_static_tf",
            arguments=[
                "--x", "0", "--y", "0", "--z", "0",
                "--roll", "0", "--pitch", "0", "--yaw", "0",
                "--frame-id", "radar_world", "--child-frame-id", "rd2484r_link",
            ],
            output="log",
        ),
        radar_node,
        Node(
            package="dji_rd2484r_visualization",
            executable="pointcloud_publisher",
            name="pointcloud_publisher",
            output="screen",
        ),
        Node(
            package="dji_rd2484r_visualization",
            executable="marker_publisher",
            name="marker_publisher",
            parameters=[{
                "frame_id": "rd2484r_link",
                "range_max_m": ParameterValue(range_max_m, value_type=float),
            }],
            output="screen",
        ),
        Node(
            package="dji_rd2484r_driver",
            executable="diagnostics_node",
            name="diagnostics_node",
            output="screen",
        ),
        Node(
            package="rviz2",
            executable="rviz2",
            name="rviz2",
            arguments=["-d", rviz_config],
            condition=IfCondition(rviz),
            output="log",
        ),
    ])
