cmake_minimum_required(VERSION 3.16)
project(tarang_ros2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(std_srvs REQUIRED)
find_package(builtin_interfaces REQUIRED)
find_package(rosidl_default_generators REQUIRED)

# tarang_core lives next to this package in the repository; override with
# -DTARANG_CORE_DIR=... when the package is copied elsewhere.
set(TARANG_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../core" CACHE PATH "Path to tarang_core")
set(TARANG_CORE_INSTALL OFF CACHE BOOL "" FORCE)  # linked statically into the node
add_subdirectory(${TARANG_CORE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/tarang_core EXCLUDE_FROM_ALL)

rosidl_generate_interfaces(${PROJECT_NAME}
  msg/RxPacket.msg
  msg/TxRequest.msg
  msg/TxResult.msg
  msg/LinkQuality.msg
  DEPENDENCIES builtin_interfaces
)
rosidl_get_typesupport_target(TYPESUPPORT_TARGET ${PROJECT_NAME} rosidl_typesupport_cpp)

add_executable(tarang_bridge src/tarang_bridge_node.cpp)
target_link_libraries(tarang_bridge tarang::core "${TYPESUPPORT_TARGET}")
ament_target_dependencies(tarang_bridge rclcpp std_msgs std_srvs builtin_interfaces)

install(TARGETS tarang_bridge DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY launch config DESTINATION share/${PROJECT_NAME})

ament_export_dependencies(rosidl_default_runtime)
ament_package()
