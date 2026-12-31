"""Start the complete synthetic RD2484R pipeline.

All detections produced by this launch are SIMULATED.  No hardware access is
attempted.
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

    rviz = LaunchConfiguration("rviz")
    rate_hz = LaunchConfiguration("rate_hz")
    seed = LaunchConfiguration("seed")
    drop_every_n = LaunchConfiguration("drop_every_n")
    range_max_m = LaunchConfiguration("range_max_m")

    args = [
        DeclareLaunchArgument("rviz", default_value="true",
                              description="Start RViz2 with the radar layout"),
        DeclareLaunchArgument("rate_hz", default_value="10.0",
                              description="SIMULATED publication rate; not a measured radar rate"),
        DeclareLaunchArgument("seed", default_value="2484",
                              description="Deterministic synthetic scene seed"),
        DeclareLaunchArgument("drop_every_n", default_value="0",
                              description="Synthetic packet loss: drop every Nth tick (0 = off)"),
        DeclareLaunchArgument("range_max_m", default_value="25.0",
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
            "mode": "simulation",
            "frame_id": "rd2484r_link",
            "sim_rate_hz": ParameterValue(rate_hz, value_type=float),
            "sim_seed": ParameterValue(seed, value_type=int),
            "sim_drop_every_n": ParameterValue(drop_every_n, value_type=int),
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
