include("${PROJECT_SOURCE_DIR}/cmake/PlasmaKWin.cmake")
add_library(plasmashot-plasma-acquisition STATIC hdr_capture.cpp capture_authority.cpp result_receipt.cpp)
set_target_properties(plasmashot-plasma-acquisition PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(plasmashot-plasma-acquisition PUBLIC KWin::kwin PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(plasmashot-plasma-acquisition PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(plasmashot-plasma-acquisition PRIVATE PLASMASHOT_KWIN_SDK="${KWin_VERSION}")

add_library(plasmashot-plasma-ipc STATIC ipc.cpp shot_cli.cpp export_pipe_cli.cpp export_pipe.cpp)
set_target_properties(plasmashot-plasma-ipc PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(plasmashot-plasma-ipc PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(plasmashot-plasma-ipc PUBLIC Qt6::DBus Qt6::Gui)

include("${CMAKE_CURRENT_SOURCE_DIR}/editor.cmake")
add_executable(plasmashot-plasma main.cpp "${PROJECT_SOURCE_DIR}/src/ui/session_lock_guard.cpp")
target_link_libraries(plasmashot-plasma PRIVATE plasmashot-plasma-editor plasmashot-plasma-ipc plasmashot-hdr-backdrop
  LayerShellQt::Interface)
include("${CMAKE_CURRENT_SOURCE_DIR}/effect.cmake")
# The target keeps the edition suffix because the Hyprland plugin target is named plasmashot.
set_target_properties(plasmashot-plasma PROPERTIES OUTPUT_NAME plasmashot)
install(TARGETS plasmashot-plasma RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT plasma)
install(TARGETS plasmashot_effect LIBRARY DESTINATION "${QT6_INSTALL_PLUGINS}/kwin/effects/plugins" COMPONENT plasma)
install(FILES org.plasmashot.Plasma.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" COMPONENT plasma)
# KDE registers the entry's X-KDE-Shortcuts as global shortcuts from this directory, as Spectacle does.
install(FILES org.plasmashot.Plasma.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/kglobalaccel" COMPONENT plasma)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/plasmashot" COMPONENT plasma)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/resources/licenses/" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/plasmashot" COMPONENT plasma)
if(PLASMASHOT_OPENCV_LICENSE)
  install(FILES "${PLASMASHOT_OPENCV_LICENSE}" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/plasmashot"
    RENAME opencv-LICENSE COMPONENT plasma)
endif()

if(BUILD_TESTING)
  add_executable(plasmashot-plasma-ipc-test "${PROJECT_SOURCE_DIR}/tests/plasma_ipc_test.cpp")
  target_link_libraries(plasmashot-plasma-ipc-test PRIVATE plasmashot-plasma-ipc Qt6::Test)
  add_test(NAME plasma-private-ipc COMMAND plasmashot-plasma-ipc-test)
  add_executable(plasmashot-plasma-color-target-test "${PROJECT_SOURCE_DIR}/tests/plasma_color_target_test.cpp")
  target_link_libraries(plasmashot-plasma-color-target-test PRIVATE plasmashot-plasma-acquisition)
  target_compile_options(plasmashot-plasma-color-target-test PRIVATE -UNDEBUG)
  add_test(NAME plasma-hdr-color-target COMMAND plasmashot-plasma-color-target-test)
  set_tests_properties(plasma-hdr-color-target PROPERTIES TIMEOUT 20 SKIP_RETURN_CODE 77
    ENVIRONMENT "EGL_PLATFORM=surfaceless;LIBGL_ALWAYS_SOFTWARE=1")

  set(plugin_root "${CMAKE_CURRENT_BINARY_DIR}/test-plugins")
  add_library(plasmashot_negative_probe MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_negative_effect.cpp")
  add_library(plasmashot_commit_probe MODULE "${PROJECT_SOURCE_DIR}/tests/plasma_commit_probe.cpp")
  foreach(probe IN ITEMS plasmashot_negative_probe plasmashot_commit_probe)
    set_property(TARGET ${probe} APPEND PROPERTY AUTOMOC_MACRO_NAMES KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED)
    set_target_properties(${probe} PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${plugin_root}/kwin/effects/plugins")
    target_link_libraries(${probe} PRIVATE plasmashot-plasma-acquisition)
  endforeach()
  add_test(NAME plasma-lock-publication COMMAND ${Python3_EXECUTABLE} -I
    "${PROJECT_SOURCE_DIR}/tests/plasma_negative_gate.py" "${plugin_root}" --commits)
  set_tests_properties(plasma-lock-publication PROPERTIES TIMEOUT 95 SKIP_RETURN_CODE 77)
  add_test(NAME plasma-reject-unavailable-capture COMMAND ${Python3_EXECUTABLE} -I
    "${PROJECT_SOURCE_DIR}/tests/plasma_negative_gate.py" "${plugin_root}")
  set_tests_properties(plasma-reject-unavailable-capture PROPERTIES TIMEOUT 95 SKIP_RETURN_CODE 77)
  include("${PROJECT_SOURCE_DIR}/tests/plasma_hdr_test.cmake")
  include("${PROJECT_SOURCE_DIR}/tests/plasma_editor_cancel.cmake")
endif()
