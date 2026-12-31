"""Replay the bundled real 0x00F0 capture (or another length-prefixed stream).

The default file is the 60-frame real-hardware fixture redistributed from
qiaoen_python/RD2484R.  replay rate is a user-chosen playback speed, not a
measured radar frame rate.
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
    default_capture = os.path.join(
        bringup_share, "data", "qiaoen_real_0x00f0_frames.bin")

    capture_path = LaunchConfiguration("capture_path")
    rate_hz = LaunchConfiguration("rate_hz")
    loop = LaunchConfiguration("loop")
    rviz = LaunchConfiguration("rviz")
    range_max_m = LaunchConfiguration("range_max_m")

    args = [
        DeclareLaunchArgument("capture_path", default_value=default_capture,
                              description="Length-prefixed u32le UDP payload stream"),
        DeclareLaunchArgument("rate_hz", default_value="10.0",
                              description="Playback rate; 0 = unpaced. Not a sensor rate claim"),
        DeclareLaunchArgument("loop", default_value="true",
                              description="Loop the capture at EOF"),
        DeclareLaunchArgument("rviz", default_value="true",
                              description="Start RViz2"),
        DeclareLaunchArgument("range_max_m", default_value="70.0",
                              description="Visualisation range [m]"),
    ]

    static_tf = Node(
        package="tf2_ros",
        executable="static_transform_publisher",
        name="radar_static_tf",
        arguments=[
            "--x", "0", "--y", "0", "--z", "0",
            "--roll", "0", "--pitch", "0", "--yaw", "0",
            "--frame-id", "radar_world", "--child-frame-id", "rd2484r_link",
        ],
        output="log",
    )

    radar_node = Node(
        package="dji_rd2484r_driver",
        executable="radar_node",
        name="radar_node",
        parameters=[{
            "mode": "offline",
            "frame_id": "rd2484r_link",
            "offline_path": ParameterValue(capture_path, value_type=str),
            "offline_rate_hz": ParameterValue(rate_hz, value_type=float),
            "loop": ParameterValue(loop, value_type=bool),
            "mark_simulated": False,
        }],
        output="screen",
    )

    pointcloud_publisher = Node(
        package="dji_rd2484r_visualization",
        executable="pointcloud_publisher",
        name="pointcloud_publisher",
        parameters=[{"target_frame": ""}],
        output="screen",
    )

    marker_publisher = Node(
        package="dji_rd2484r_visualization",
        executable="marker_publisher",
        name="marker_publisher",
        parameters=[{
            "frame_id": "rd2484r_link",
            "range_max_m": ParameterValue(range_max_m, value_type=float),
            "gap_threshold_deg": 10.0,
        }],
        output="screen",
    )

    diagnostics_node = Node(
        package="dji_rd2484r_driver",
        executable="diagnostics_node",
        name="diagnostics_node",
        output="screen",
    )

    rviz_node = Node(
        package="rviz2",
        executable="rviz2",
        name="rviz2",
        arguments=["-d", rviz_config],
        condition=IfCondition(rviz),
        output="log",
    )

    return LaunchDescription(args + [
        static_tf,
        radar_node,
        pointcloud_publisher,
        marker_publisher,
        diagnostics_node,
        rviz_node,
    ])
