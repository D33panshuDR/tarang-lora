# FTXUI front-end. The view-independent parts (model + controller) are kept in
# a library so they can be unit-tested and reused by other front-ends.
add_library(tarang_tui_lib STATIC
  app_model.cpp
  controller.cpp
  widgets.cpp
  app.cpp
)
target_include_directories(tarang_tui_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tarang_tui_lib PUBLIC tarang::core ftxui::screen ftxui::dom ftxui::component)
target_compile_options(tarang_tui_lib PRIVATE ${TARANG_WARNINGS})

add_executable(tarang_tui main.cpp)
target_link_libraries(tarang_tui PRIVATE tarang_tui_lib)
target_compile_options(tarang_tui PRIVATE ${TARANG_WARNINGS})

if(TARANG_BUILD_TESTS)
  add_executable(tarang_tui_tests tui_tests.cpp)
  target_link_libraries(tarang_tui_tests PRIVATE tarang_tui_lib GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(tarang_tui_tests DISCOVERY_TIMEOUT 30)
endif()
