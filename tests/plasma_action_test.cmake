add_test(NAME plasma-installed-configured-actions COMMAND ${Python3_EXECUTABLE} -I
  "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py" --actions "${CMAKE_CURRENT_BINARY_DIR}/test-plugins"
  "$<TARGET_FILE:hyprcapture-plasma-window-pattern>")
set_tests_properties(plasma-installed-configured-actions PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
