target_sources(hyprcapture-plasma-acquisition PRIVATE effect_text.cpp "${PROJECT_SOURCE_DIR}/src/ui/i18n.cpp")
add_library(hyprcapture_plasma_effect MODULE effect.cpp
  "${PROJECT_SOURCE_DIR}/src/shared/trusted_path.cpp" "${PROJECT_SOURCE_DIR}/src/shared/process_environment.cpp"
  "${PROJECT_SOURCE_DIR}/src/plugin/recording_state.cpp")
set_property(TARGET hyprcapture_plasma_effect APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED)
set_target_properties(hyprcapture_plasma_effect PROPERTIES PREFIX "")
target_link_libraries(hyprcapture_plasma_effect PRIVATE hyprcapture-plasma-acquisition hyprcapture-plasma-ipc nlohmann_json::nlohmann_json)
target_compile_definitions(hyprcapture_plasma_effect PRIVATE HYPRCAPTURE_PLASMA_EDITOR_PATH="${CMAKE_INSTALL_FULL_BINDIR}/hyprcapture-plasma")

if(BUILD_TESTING)
  # The effect serves the shared recording state socket; run its unit test in Plasma-only builds too.
  if(NOT TARGET hyprcapture-recording-state-test)
    add_executable(hyprcapture-recording-state-test "${PROJECT_SOURCE_DIR}/tests/recording_state_test.cpp"
      "${PROJECT_SOURCE_DIR}/src/plugin/recording_state.cpp")
    target_include_directories(hyprcapture-recording-state-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(hyprcapture-recording-state-test PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME hyprcapture-recording-state-test COMMAND hyprcapture-recording-state-test)
  endif()
  add_executable(hyprcapture-plasma-effect-text-test "${PROJECT_SOURCE_DIR}/tests/plasma_effect_text_test.cpp")
  target_link_libraries(hyprcapture-plasma-effect-text-test PRIVATE hyprcapture-plasma-acquisition)
  target_compile_options(hyprcapture-plasma-effect-text-test PRIVATE -UNDEBUG)
  add_test(NAME plasma-effect-text COMMAND hyprcapture-plasma-effect-text-test)
  add_test(NAME plasma-shot-authority COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_shot_authority.py"
    "${CMAKE_CURRENT_BINARY_DIR}/test-plugins")
  set_tests_properties(plasma-shot-authority PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_test(NAME plasma-scroll-protocol COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_scroll_protocol.py"
    "${CMAKE_CURRENT_BINARY_DIR}/test-plugins")
  set_tests_properties(plasma-scroll-protocol PROPERTIES TIMEOUT 40 SKIP_RETURN_CODE 77)
  add_test(NAME plasma-recording-protocol COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_scroll_protocol.py"
    "${CMAKE_CURRENT_BINARY_DIR}/test-plugins" record)
  set_tests_properties(plasma-recording-protocol PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
  find_package(KF6WindowSystem REQUIRED)
  add_executable(hyprcapture-plasma-blur-panel "${PROJECT_SOURCE_DIR}/tests/plasma_blur_panel.cpp")
  target_link_libraries(hyprcapture-plasma-blur-panel PRIVATE KF6::WindowSystem LayerShellQt::Interface Qt6::Widgets)
  add_library(hyprcapture_blur_probe MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_blur_probe.cpp")
  set_property(TARGET hyprcapture_blur_probe APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
  set(blur_test_root "${CMAKE_CURRENT_BINARY_DIR}/test-plugins")
  set_target_properties(hyprcapture_blur_probe PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${blur_test_root}/kwin/effects/plugins")
  target_link_libraries(hyprcapture_blur_probe PRIVATE hyprcapture-plasma-acquisition)
  add_library(hyprcapture_cursor_probe MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_cursor_probe.cpp")
  set_property(TARGET hyprcapture_cursor_probe APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
  set_target_properties(hyprcapture_cursor_probe PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${blur_test_root}/kwin/effects/plugins")
  target_link_libraries(hyprcapture_cursor_probe PRIVATE hyprcapture-plasma-acquisition)
  add_test(NAME plasma-cursor-native-grid COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_cursor_gate.py" "${blur_test_root}")
  set_tests_properties(plasma-cursor-native-grid PROPERTIES TIMEOUT 35 SKIP_RETURN_CODE 77)
  add_test(NAME plasma-blur-exclusion COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_blur_gate.py"
    "${blur_test_root}" "$<TARGET_FILE:hyprcapture-plasma-blur-panel>")
  add_test(NAME plasma-window-blur-edges COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_blur_gate.py"
    "${blur_test_root}" "$<TARGET_FILE:hyprcapture-plasma-blur-panel>" window)
  add_test(NAME plasma-translucency-blur-exclusion COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_blur_gate.py"
    "${blur_test_root}" "$<TARGET_FILE:hyprcapture-plasma-blur-panel>" opacity)
  add_test(NAME plasma-translucency-brightness-rejected COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_blur_gate.py"
    "${blur_test_root}" "$<TARGET_FILE:hyprcapture-plasma-blur-panel>" brightness)
  set_tests_properties(plasma-blur-exclusion plasma-window-blur-edges plasma-translucency-blur-exclusion plasma-translucency-brightness-rejected
    PROPERTIES TIMEOUT 35 SKIP_RETURN_CODE 77)
endif()
