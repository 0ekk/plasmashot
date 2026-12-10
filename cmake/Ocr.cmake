find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(ICU REQUIRED COMPONENTS uc i18n)

# Qt-free engine layer; also usable by the standalone offline test project.
add_library(plasmashot-ocr STATIC
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/ocr_api.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/ocr_engine.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/ocr_result.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/ocr_refine.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/config.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/process_environment.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/supervised_process.cpp
  ${CMAKE_CURRENT_LIST_DIR}/../src/shared/trusted_path.cpp)
set_target_properties(plasmashot-ocr PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF)
target_include_directories(plasmashot-ocr PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../src)
target_link_libraries(plasmashot-ocr PUBLIC nlohmann_json::nlohmann_json OpenSSL::Crypto ICU::uc ICU::i18n)
if(BUILD_TESTING OR NOT DEFINED PLASMASHOT_BUILD_HYPRLAND OR PLASMASHOT_BUILD_HYPRLAND)
  add_executable(plasmashot-ocr-cli ${CMAKE_CURRENT_LIST_DIR}/../src/ocr/main.cpp)
  set_target_properties(plasmashot-ocr-cli PROPERTIES OUTPUT_NAME plasmashot-ocr AUTOMOC OFF)
  target_link_libraries(plasmashot-ocr-cli PRIVATE plasmashot-ocr)
  if(NOT DEFINED PLASMASHOT_BUILD_HYPRLAND OR PLASMASHOT_BUILD_HYPRLAND)
    include(GNUInstallDirs)
    install(TARGETS plasmashot-ocr-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
endif()
if(BUILD_TESTING)
  add_executable(plasmashot-ocr-refine-test ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_refine_test.cpp)
  set_target_properties(plasmashot-ocr-refine-test PROPERTIES AUTOMOC OFF)
  target_link_libraries(plasmashot-ocr-refine-test PRIVATE plasmashot-ocr)
  target_compile_options(plasmashot-ocr-refine-test PRIVATE -UNDEBUG)
  add_test(NAME ocr-refine COMMAND plasmashot-ocr-refine-test)
  find_package(PNG REQUIRED)
  add_executable(plasmashot-ocr-refine-driver ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_refine_driver.cpp)
  set_target_properties(plasmashot-ocr-refine-driver PROPERTIES AUTOMOC OFF)
  target_link_libraries(plasmashot-ocr-refine-driver PRIVATE plasmashot-ocr PNG::PNG)
  add_executable(plasmashot-ocr-test ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_test.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../src/shared/protocol.cpp)
  set_target_properties(plasmashot-ocr-test PROPERTIES AUTOMOC OFF)
  target_link_libraries(plasmashot-ocr-test PRIVATE plasmashot-ocr)
  target_compile_options(plasmashot-ocr-test PRIVATE -UNDEBUG)
  find_program(PLASMASHOT_OCR_BWRAP bwrap)
  foreach(suite parser api-parser api-cache config adapters runner join)
    if(PLASMASHOT_OCR_BWRAP AND (suite STREQUAL "adapters" OR suite STREQUAL "runner"))
      # Keep fake executables in the build dir, but give their parent chain a
      # trusted namespace path even when the checkout has a writable ancestor.
      # Root-owned tools are unmapped in bwrap's user namespace. A read-only
      # synthetic Nix store exercises the existing unmapped-owner trust path.
      # Only the build directory is writable on the host; networking is off.
      add_test(NAME ocr-${suite} COMMAND ${PLASMASHOT_OCR_BWRAP}
        --die-with-parent --unshare-net --tmpfs /
        --ro-bind /usr /usr --ro-bind /lib /lib --ro-bind /lib64 /lib64
        --symlink usr/bin /bin --ro-bind /etc /etc --proc /proc --dev /dev
        --dir /nix/store --ro-bind /usr /nix/store/ocr-system
        --bind ${CMAKE_CURRENT_BINARY_DIR} /nix/store/ocr-build
        --setenv PATH /nix/store/ocr-system/bin
        --chdir /nix/store/ocr-build /nix/store/ocr-build/plasmashot-ocr-test ${suite})
    else()
      add_test(NAME ocr-${suite} COMMAND plasmashot-ocr-test ${suite})
    endif()
    set_tests_properties(ocr-${suite} PROPERTIES TIMEOUT 20)
  endforeach()
  add_executable(plasmashot-ocr-api-driver ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_api_driver.cpp)
  set_target_properties(plasmashot-ocr-api-driver PROPERTIES AUTOMOC OFF)
  target_link_libraries(plasmashot-ocr-api-driver PRIVATE plasmashot-ocr)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ocr-refine-accuracy COMMAND ${Python3_EXECUTABLE} -I
    ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_refine_accuracy_test.py $<TARGET_FILE:plasmashot-ocr-refine-driver>)
  set_tests_properties(ocr-refine-accuracy PROPERTIES TIMEOUT 30)
  if(PLASMASHOT_OCR_BWRAP)
    find_program(PLASMASHOT_OCR_SYSTEM_PYTHON NAMES python3 PATHS /usr/bin NO_DEFAULT_PATH REQUIRED)
    add_test(NAME ocr-api-http COMMAND ${PLASMASHOT_OCR_BWRAP}
      --die-with-parent --unshare-net --tmpfs /
      --ro-bind /usr /usr --ro-bind /lib /lib --ro-bind /lib64 /lib64
      --symlink usr/bin /bin --ro-bind /etc /etc --proc /proc --dev /dev
      --dir /nix/store --ro-bind /usr /nix/store/ocr-system
      --bind ${CMAKE_CURRENT_BINARY_DIR} /nix/store/ocr-build
      --ro-bind ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_api_http_test.py /ocr_api_http_test.py
      --ro-bind ${CMAKE_CURRENT_LIST_DIR}/../resources/ocr-probe.png /ocr-probe.png
      --setenv PATH /nix/store/ocr-system/bin
      --chdir /nix/store/ocr-build ${PLASMASHOT_OCR_SYSTEM_PYTHON} -I /ocr_api_http_test.py /nix/store/ocr-build/plasmashot-ocr-api-driver /nix/store/ocr-build/plasmashot-ocr /ocr-probe.png)
  else()
    add_test(NAME ocr-api-http COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tests/ocr_api_http_test.py $<TARGET_FILE:plasmashot-ocr-api-driver> $<TARGET_FILE:plasmashot-ocr-cli> ${CMAKE_CURRENT_LIST_DIR}/../resources/ocr-probe.png)
  endif()
  set_tests_properties(ocr-api-http PROPERTIES TIMEOUT 60)
  foreach(engine tesseract paddleocr)
    add_test(NAME ocr-live-${engine} COMMAND plasmashot-ocr-test live-${engine})
    set_tests_properties(ocr-live-${engine} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
  endforeach()
endif()
