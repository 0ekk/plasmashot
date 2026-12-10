# Reuse the editor connection and the same Qt application/lock guard as the GUI.
add_executable(hyprcapture-plasma-editor-cancel-test "${PROJECT_SOURCE_DIR}/tests/plasma_editor_cancel.cpp"
  "${PROJECT_SOURCE_DIR}/src/ui/session_lock_guard.cpp")
target_link_libraries(hyprcapture-plasma-editor-cancel-test PRIVATE hyprcapture-plasma-editor hyprcapture-plasma-ipc
  hyprcapture-hdr-backdrop LayerShellQt::Interface Qt6::Test)
foreach(point IN ITEMS selection window-reply scroll-reply save-as stage-reply writing-file encoded-file encoded-set encoded-copy encoded-pin encoded-shot shot-send shot-cancel)
  add_test(NAME plasma-cancel-${point} COMMAND hyprcapture-plasma-editor-cancel-test ${point}
    "${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json")
  set_tests_properties(plasma-cancel-${point} PROPERTIES TIMEOUT 15)
endforeach()
add_test(NAME plasma-legacy-effect-clipboard COMMAND hyprcapture-plasma-editor-cancel-test legacy-effect
  "${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json")
set_tests_properties(plasma-legacy-effect-clipboard PROPERTIES TIMEOUT 15)
foreach(mode IN ITEMS display-set save-and-copy preview preview-notify preview-both no-output pin
    hdr-copy hdr-pair hdr-combined hdr-preview hdr-sdr-card hdr-set legacy-hdr-copy scroll-region scroll-window-hdr)
  add_test(NAME plasma-feedback-${mode} COMMAND hyprcapture-plasma-feedback-wire-test ${mode}
    "${PROJECT_SOURCE_DIR}/tests/plasma_editor_screens.json")
  set_tests_properties(plasma-feedback-${mode} PROPERTIES TIMEOUT 15 SKIP_RETURN_CODE 77)
endforeach()
add_test(NAME plasma-cancel-hotplug COMMAND ${Python3_EXECUTABLE} -I
  "${PROJECT_SOURCE_DIR}/tests/plasma_negative_gate.py" "${plugin_root}" --topology)
set_tests_properties(plasma-cancel-hotplug PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
