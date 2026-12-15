# A private, in-process view of frozen frames. Only the compositor commits an export.
add_library(plasmashot-plasma-editor STATIC
  editor.cpp editor.hpp editor_scroll.cpp result_feedback.cpp output_preferences.cpp shortcut_settings.cpp shortcut_settings.hpp
  editor_recording.cpp record_controls.cpp record_controls.hpp media_encoder.cpp
  "${PROJECT_SOURCE_DIR}/src/plugin/timestamped_rgba.cpp"
  "${PROJECT_SOURCE_DIR}/src/audio/helper.cpp"
  "${PROJECT_SOURCE_DIR}/src/audio/echo_source.cpp"
  "${PROJECT_SOURCE_DIR}/src/audio/aec_policy.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/watermark.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/overlay_paint.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/annotation_editor.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/pinned_image.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/result_thumbnail.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/capture_output.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/remembered_settings.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/scroll_stitcher.cpp"
  "${PROJECT_SOURCE_DIR}/src/shared/config.cpp")
target_include_directories(plasmashot-plasma-editor PUBLIC "${PROJECT_SOURCE_DIR}/src" PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(plasmashot-plasma-editor PRIVATE ${OpenCV_LIBS} PkgConfig::FFMPEG_MUX PkgConfig::PULSE)
target_link_libraries(plasmashot-plasma-editor PUBLIC Qt6::Widgets PRIVATE plasmashot-hdr plasmashot-hdr-backdrop
  plasmashot-live-text plasmashot-plasma-ipc LayerShellQt::Interface Qt6::Svg Qt6::DBus PkgConfig::GIO nlohmann_json::nlohmann_json)
if(BUILD_TESTING)
  include("${PROJECT_SOURCE_DIR}/tests/plasma_action_test.cmake")
  add_executable(plasmashot-plasma-media-fixture "${PROJECT_SOURCE_DIR}/tests/plasma_media_fixture.cpp")
  target_link_libraries(plasmashot-plasma-media-fixture PRIVATE plasmashot-plasma-editor)
  add_test(NAME plasma-recording-media COMMAND ${Python3_EXECUTABLE} -I
    "${PROJECT_SOURCE_DIR}/tests/plasma_media_test.py" "$<TARGET_FILE:plasmashot-plasma-media-fixture>")
  set_tests_properties(plasma-recording-media PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
  add_executable(plasmashot-plasma-pin-text-test "${PROJECT_SOURCE_DIR}/tests/plasma_pin_text_test.cpp")
  target_link_libraries(plasmashot-plasma-pin-text-test PRIVATE plasmashot-plasma-editor Qt6::Test)
  add_test(NAME plasma-pin-text COMMAND plasmashot-plasma-pin-text-test "${PROJECT_SOURCE_DIR}/resources/ocr-probe.png")
  set_tests_properties(plasma-pin-text PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 SKIP_RETURN_CODE 77)
  add_executable(plasmashot-plasma-editor-test "${PROJECT_SOURCE_DIR}/tests/plasma_editor_test.cpp")
  target_link_libraries(plasmashot-plasma-editor-test PRIVATE plasmashot-plasma-editor Qt6::Test)
  add_test(NAME plasma-editor-actions COMMAND plasmashot-plasma-editor-test)
  if(PLASMASHOT_GAINMAP_HEIC)
    add_test(NAME plasma-editor-native-preview COMMAND ${Python3_EXECUTABLE} -I
      "${PROJECT_SOURCE_DIR}/tests/plasma_hdr_gate.py" --editor-preview "$<TARGET_FILE:plasmashot-plasma-editor-test>")
    set_tests_properties(plasma-editor-native-preview PROPERTIES TIMEOUT 45 SKIP_RETURN_CODE 77)
  endif()
  add_test(NAME plasma-result-helper COMMAND ${Python3_EXECUTABLE} -I
    "${PROJECT_SOURCE_DIR}/tests/plasma_result_helper.py" $<TARGET_FILE:plasmashot-plasma>
    "${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json")
  set_tests_properties(plasma-result-helper PROPERTIES TIMEOUT 20)
  add_executable(plasmashot-plasma-feedback-wire-test "${PROJECT_SOURCE_DIR}/tests/plasma_feedback_wire.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/session_lock_guard.cpp")
  target_link_libraries(plasmashot-plasma-feedback-wire-test PRIVATE plasmashot-plasma-editor plasmashot-plasma-ipc
    LayerShellQt::Interface Qt6::Test)
  foreach(mode IN ITEMS copy save legacy-copy legacy-save disabled notify-only record-client)
    add_test(NAME plasma-feedback-${mode} COMMAND plasmashot-plasma-feedback-wire-test ${mode}
      "${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json")
    set_tests_properties(plasma-feedback-${mode} PROPERTIES TIMEOUT 15)
  endforeach()
  set_tests_properties(plasma-feedback-record-client PROPERTIES TIMEOUT 30)
  set_tests_properties(plasma-editor-actions PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen:configfile=${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json" TIMEOUT 40)
endif()
