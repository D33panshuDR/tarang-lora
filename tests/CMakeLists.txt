add_executable(tarang_core_tests
  test_bytes.cpp
  test_frame.cpp
  test_parameters.cpp
  test_radio.cpp
  test_device.cpp
  test_task_queue.cpp
  test_logger.cpp
)
target_link_libraries(tarang_core_tests PRIVATE tarang::core GTest::gtest_main)
target_compile_options(tarang_core_tests PRIVATE ${TARANG_WARNINGS})

include(GoogleTest)
gtest_discover_tests(tarang_core_tests DISCOVERY_TIMEOUT 30)
