"""Run only the derived visualisation/diagnostic nodes.

Use this together with `ros2 bag play` to rebuild RViz markers, the point cloud
and diagnostics from recorded /dji_radar/detections and /dji_radar/status.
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
    range_max_m = LaunchConfiguration("range_max_m")
    target_frame = LaunchConfiguration("target_frame")

    args = [
        DeclareLaunchArgument("rviz", default_value="true"),
        DeclareLaunchArgument("range_max_m", default_value="70.0"),
        DeclareLaunchArgument("target_frame", default_value="",
                              description="Optional TF target for /dji_radar/points; empty keeps source frame"),
    ]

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
        Node(
            package="dji_rd2484r_visualization",
            executable="pointcloud_publisher",
            name="pointcloud_publisher",
            parameters=[{"target_frame": ParameterValue(target_frame, value_type=str)}],
            output="screen",
        ),
        Node(
            package="dji_rd2484r_visualization",
            executable="marker_publisher",
            name="marker_publisher",
            parameters=[{
                "frame_id": "rd2484r_link",
                "range_max_m": ParameterValue(range_max_m, value_type=float),
                "gap_threshold_deg": 10.0,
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
