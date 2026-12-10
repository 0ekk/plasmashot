# Included by src/plasma under BUILD_TESTING. None of these targets are installed.
add_library(plasmashot_app_input MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_app_input.cpp")
set_property(TARGET plasmashot_app_input APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
set_target_properties(plasmashot_app_input PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${plugin_root}/kwin/effects/plugins")
target_link_libraries(plasmashot_app_input PRIVATE plasmashot-plasma-acquisition)
add_test(NAME plasma-installed-menu-actions COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
add_test(NAME plasma-installed-language COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --language "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
set_tests_properties(plasma-installed-language PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
add_test(NAME plasma-installed-ocr COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --ocr "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
add_test(NAME plasma-installed-result-feedback COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --feedback "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
add_test(NAME plasma-installed-output-preferences COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --preferences "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
set_tests_properties(plasma-installed-menu-actions plasma-installed-ocr plasma-installed-result-feedback plasma-installed-output-preferences
  PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
add_executable(plasmashot-plasma-window-pattern "${PROJECT_SOURCE_DIR}/tests/plasma_window_pattern.cpp")
target_link_libraries(plasmashot-plasma-window-pattern PRIVATE KF6::WindowSystem Qt6::Widgets)
add_test(NAME plasma-installed-window-capture COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --windows "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-window-pattern>")
add_test(NAME plasma-installed-shot-cli COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --cli "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-window-pattern>")
set_tests_properties(plasma-installed-window-capture plasma-installed-shot-cli PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
add_test(NAME plasma-installed-lock-revocation COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_installed_lock.py")
add_library(plasmashot_grace_activity MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_grace_activity.cpp")
set_property(TARGET plasmashot_grace_activity APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
set_target_properties(plasmashot_grace_activity PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${plugin_root}/kwin/effects/plugins")
target_link_libraries(plasmashot_grace_activity PRIVATE KWin::kwin)
add_test(NAME plasma-installed-idle-grace COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_installed_lock.py" "${plugin_root}")
add_test(NAME plasma-installed-lock-before-frames COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_installed_lock.py" --acquiring)
set_tests_properties(plasma-installed-lock-revocation plasma-installed-lock-before-frames plasma-installed-idle-grace PROPERTIES TIMEOUT 45 SKIP_RETURN_CODE 77)
add_library(plasmashot_geometry_input MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_geometry_input.cpp")
set_property(TARGET plasmashot_geometry_input APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
set_target_properties(plasmashot_geometry_input PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${plugin_root}/kwin/effects/plugins")
target_link_libraries(plasmashot_geometry_input PRIVATE KWin::kwin)
add_executable(plasmashot-plasma-record-pattern "${PROJECT_SOURCE_DIR}/tests/plasma_record_pattern.cpp")
target_link_libraries(plasmashot-plasma-record-pattern PRIVATE Qt6::Widgets)
add_test(NAME plasma-installed-recording COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --recording "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-record-pattern>")
set_tests_properties(plasma-installed-recording PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
add_executable(plasmashot-plasma-scroll-pattern "${PROJECT_SOURCE_DIR}/tests/plasma_scroll_pattern.cpp")
target_link_libraries(plasmashot-plasma-scroll-pattern PRIVATE Qt6::Widgets)
add_test(NAME plasma-installed-scrolling COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --scrolling "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-scroll-pattern>")
set_tests_properties(plasma-installed-scrolling PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
add_executable(plasmashot-plasma-geometry-pattern "${PROJECT_SOURCE_DIR}/tests/plasma_geometry_pattern.cpp")
target_link_libraries(plasmashot-plasma-geometry-pattern PRIVATE LayerShellQt::Interface Qt6::Widgets)
add_test(NAME plasma-installed-output-geometry COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --geometry "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-geometry-pattern>")
add_test(NAME plasma-installed-desktop-pins COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --pins "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-geometry-pattern>")
add_test(NAME plasma-installed-output-composition COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --composition "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-geometry-pattern>")
add_test(NAME plasma-installed-fifo-export COMMAND ${Python3_EXECUTABLE} -I "${PROJECT_SOURCE_DIR}/tests/plasma_app_gate.py"
  --fifo "${plugin_root}" "$<TARGET_FILE:plasmashot-plasma-geometry-pattern>")
set_tests_properties(plasma-installed-fifo-export plasma-installed-output-geometry plasma-installed-desktop-pins plasma-installed-output-composition
  PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
if(PLASMASHOT_GAINMAP_HEIC)
  set(ps_test_dir "${PROJECT_SOURCE_DIR}/tests")
  add_library(plasmashot-plasma-hdr-check STATIC "${ps_test_dir}/plasma_hdr_roundtrip.cpp"
    "${PROJECT_SOURCE_DIR}/src/ui/annotation_editor.cpp" "${PROJECT_SOURCE_DIR}/src/shared/config.cpp")
  set_target_properties(plasmashot-plasma-hdr-check PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_include_directories(plasmashot-plasma-hdr-check PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_link_libraries(plasmashot-plasma-hdr-check PUBLIC Qt6::Widgets PRIVATE plasmashot-hdr plasmashot-hdr-backdrop
    plasmashot-live-text Qt6::Svg nlohmann_json::nlohmann_json ${PLASMASHOT_ULTRAHDR_TARGET})
  add_executable(plasmashot-plasma-hdr-control "${ps_test_dir}/plasma_hdr_control.cpp")
  target_link_libraries(plasmashot-plasma-hdr-control PRIVATE plasmashot-plasma-hdr-check)
  add_test(NAME plasma-annotated-hdr-control COMMAND plasmashot-plasma-hdr-control)
  set_tests_properties(plasma-annotated-hdr-control PROPERTIES TIMEOUT 30)
  add_library(plasmashot_hdr_probe MODULE "${ps_test_dir}/plasma_hdr_probe.cpp")
  set_property(TARGET plasmashot_hdr_probe APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
  set_target_properties(plasmashot_hdr_probe PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${plugin_root}/kwin/effects/plugins")
  target_link_libraries(plasmashot_hdr_probe PRIVATE plasmashot-plasma-acquisition)
  target_compile_definitions(plasmashot_hdr_probe PRIVATE PS_TEST_VERIFIER="$<TARGET_FILE:plasmashot-plasma-hdr-control>")
  add_dependencies(plasmashot_hdr_probe plasmashot-plasma-hdr-control)
  add_test(NAME plasma-hdr-scene-roundtrip COMMAND ${Python3_EXECUTABLE} -I "${ps_test_dir}/plasma_hdr_gate.py"
    "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>")
  set_tests_properties(plasma-hdr-scene-roundtrip PROPERTIES TIMEOUT 85 SKIP_RETURN_CODE 77)
  add_test(NAME plasma-installed-hdr-save COMMAND ${Python3_EXECUTABLE} -I "${ps_test_dir}/plasma_app_gate.py"
    "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>" "$<TARGET_FILE:plasmashot-hdr-test>")
  foreach(mode IN ITEMS hdr-exports hdr-write-error hdr-recording)
    add_test(NAME plasma-installed-${mode} COMMAND ${Python3_EXECUTABLE} -I "${ps_test_dir}/plasma_app_gate.py"
      --${mode} "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>" "$<TARGET_FILE:plasmashot-hdr-test>")
    set_tests_properties(plasma-installed-${mode} PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
  endforeach()
  if(TARGET Qt6::GuiPrivate AND TARGET PkgConfig::WAYLAND_CLIENT AND WAYLAND_SCANNER AND EXISTS "${WAYLAND_PROTOCOLS_DIR}/staging/color-management/color-management-v1.xml")
    add_executable(plasmashot-plasma-hdr-limit-client "${ps_test_dir}/plasma_hdr_limit_client.cpp")
    target_include_directories(plasmashot-plasma-hdr-limit-client PRIVATE "${PROJECT_BINARY_DIR}")
    target_link_libraries(plasmashot-plasma-hdr-limit-client PRIVATE plasmashot-hdr-backdrop Qt6::GuiPrivate Qt6::Widgets LayerShellQt::Interface PkgConfig::WAYLAND_CLIENT)
    add_test(NAME plasma-installed-hdr-sdr-consent COMMAND ${Python3_EXECUTABLE} -I "${ps_test_dir}/plasma_app_gate.py"
      --hdr-fallback "${plugin_root}" "$<TARGET_FILE:plasmashot-hdr-backdrop-test>" "$<TARGET_FILE:plasmashot-plasma-hdr-limit-client>")
    set_tests_properties(plasma-installed-hdr-sdr-consent PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
  endif()
  set_tests_properties(plasma-installed-hdr-save PROPERTIES TIMEOUT 100 SKIP_RETURN_CODE 77)
endif()
