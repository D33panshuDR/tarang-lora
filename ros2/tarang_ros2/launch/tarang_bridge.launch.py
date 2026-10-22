"""Launch the Tarang LoRa bridge with the example parameter file."""
import os

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node


def generate_launch_description():
    params = os.path.join(get_package_share_directory("tarang_ros2"), "config", "tarang.yaml")
    return LaunchDescription([
        DeclareLaunchArgument("port", default_value="/dev/ttyUSB0"),
        DeclareLaunchArgument("namespace", default_value="tarang"),
        Node(
            package="tarang_ros2",
            executable="tarang_bridge",
            name="tarang_bridge",
            namespace=LaunchConfiguration("namespace"),
            parameters=[params, {"port": LaunchConfiguration("port")}],
            output="screen",
        ),
    ])
