"""Configure a tiny project to exercise missing-dependency diagnostics offline."""
import os
import pathlib
import re
import subprocess
import tempfile

repo = pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="plasmashot-dependencies-") as folder:
    root = pathlib.Path(folder)
    modules = root / "modules"
    modules.mkdir()
    (modules / "FindPkgConfig.cmake").write_text("""
set(PkgConfig_FOUND TRUE)
macro(pkg_check_modules prefix)
  if(NOT PLASMASHOT_BUILD_HYPRLAND AND ("${prefix}" STREQUAL "HYPR_DEPS" OR "${prefix}" STREQUAL "LUA"))
    message(FATAL_ERROR "Plasma-only configuration probed ${prefix}")
  endif()
  set(${prefix}_FOUND TRUE)
  set(${prefix}_INCLUDE_DIRS fixture-include)
  if("${prefix}" STREQUAL "${FIXTURE_MISSING_PKG}")
    set(${prefix}_FOUND FALSE)
  else()
    add_library(PkgConfig::${prefix} INTERFACE IMPORTED)
  endif()
endmacro()
""")
    for package in ("LayerShellQt", "nlohmann_json", "OpenCV"):
        (modules / f"Find{package}.cmake").write_text(f"set({package}_FOUND TRUE)\n")
    (modules / "FindQt6.cmake").write_text("""
set(Qt6_FOUND TRUE)
foreach(component IN LISTS Qt6_FIND_COMPONENTS)
  set(Qt6${component}_FOUND TRUE)
  if("${component}" STREQUAL "${FIXTURE_MISSING_QT}")
    set(Qt6${component}_FOUND FALSE)
    set(Qt6_FOUND FALSE)
  endif()
endforeach()
""")
    (root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.19)
project(dependency-diagnostics NONE)
option(PLASMASHOT_BUILD_HYPRLAND "Build Hyprland integration" ON)
list(PREPEND CMAKE_MODULE_PATH "{modules.as_posix()}")
include("{(repo / 'cmake/Dependencies.cmake').as_posix()}")
if(PLASMASHOT_BUILD_HYPRLAND AND (NOT TARGET PkgConfig::PULSE OR NOT TARGET PkgConfig::FFTW OR
   NOT HYPR_DEPS_INCLUDE_DIRS STREQUAL "fixture-include"))
  message(FATAL_ERROR "Dependency results were lost outside the checker")
endif()
""")
    use_system_opencv = "-DPLASMASHOT_USE_SYSTEM_OPENCV=ON"
    plasma_only = ["-DPLASMASHOT_BUILD_HYPRLAND=OFF", "-DPLASMASHOT_BUILD_PLASMA=ON"]
    cases = [
        (plasma_only, []),
        ([*plasma_only, use_system_opencv, "-DCMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE"],
         ["OpenCV core/imgproc", "--needed opencv"]),
        ([*plasma_only, "-DFIXTURE_MISSING_PKG=GIO"], ["gio-2.0;gio-unix-2.0 (pkg-config)", "--needed glib2"]),
        ([*plasma_only, "-DFIXTURE_MISSING_PKG=FFMPEG_MUX"], ["libavformat;libavcodec;libavutil (pkg-config)", "--needed ffmpeg"]),
        ([*plasma_only, "-DFIXTURE_MISSING_PKG=PULSE"], ["libpulse (pkg-config)", "--needed libpulse"]),
        (["-DCMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE"], []),  # The default builds its own OpenCV.
        ([use_system_opencv], []),
        ([use_system_opencv, "-DCMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE"], ["OpenCV core/imgproc", "--needed opencv"]),
        ([use_system_opencv, "-DCMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE",
          "-DCMAKE_DISABLE_FIND_PACKAGE_LayerShellQt=TRUE"], ["LayerShellQt", "OpenCV core/imgproc", "--needed layer-shell-qt opencv"]),
        (["-DFIXTURE_MISSING_PKG=PIPEWIRE"], ["libpipewire-0.3 (pkg-config)", "--needed libpipewire"]),
        (["-DFIXTURE_MISSING_QT=Svg"], ["Qt6Svg", "--needed qt6-svg"]),
        (["-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE"], ["pkg-config (required", "--needed pkgconf"]),
    ]
    for index, (options, expected) in enumerate(cases):
        result = subprocess.run(
            ["cmake", "-S", str(root), "-B", str(root / f"build-{index}"), *options],
            capture_output=True, text=True, timeout=30, check=False,
        )
        output = result.stdout + result.stderr
        if expected:
            assert result.returncode != 0, output
            assert "PlasmaShot: missing required build dependencies:" in output, output
            assert ("hyprpm update -v" in output) == ("-DPLASMASHOT_BUILD_HYPRLAND=OFF" not in options), output
            for value in expected:
                assert value in output, output
        else:
            assert result.returncode == 0, output
    # The distribution may update KWin independently. Only reviewed SDKs build a native effect unless the builder opts in.
    (root / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.25)
project(kwin-abi NONE)
include("{(repo / 'cmake/PlasmaKWin.cmake').as_posix()}")
''')
    (modules / "KWinConfig.cmake").write_text("set(KWin_FOUND TRUE)\n")
    plain_env = {k: v for k, v in os.environ.items() if k != "PLASMASHOT_ALLOW_UNREVIEWED_KWIN"}
    cases = [("6.8.3", None, True), ("6.8.4", None, True), ("6.8.5", None, False), ("6.9.0", None, False),
             ("6.8.5", "yes", False), ("6.8.5", "1", True), ("6.9.0", "1", True), ("6.8.4", "1", True)]
    for index, (version, allow, accepted) in enumerate(cases):
        (modules / "KWinConfigVersion.cmake").write_text(f'set(PACKAGE_VERSION "{version}")\n')
        env = plain_env if allow is None else {**plain_env, "PLASMASHOT_ALLOW_UNREVIEWED_KWIN": allow}
        result = subprocess.run(["cmake", "-S", str(root), "-B", str(root / f"kwin-{index}"),
                                 f"-DKWin_DIR={modules}"], capture_output=True, text=True, timeout=30, check=False, env=env)
        assert (result.returncode == 0) == accepted, result.stdout + result.stderr
        unreviewed = version not in ("6.8.3", "6.8.4")
        assert (f"Unreviewed KWin SDK: {version}" in result.stderr) == (unreviewed and not accepted), result.stderr
        assert (f"unreviewed KWin SDK {version}" in result.stderr) == (unreviewed and accepted), result.stderr
metadata = (repo / "packaging/plasmashot/.SRCINFO").read_text()
runtime_deps = re.findall(r"^\s*depends\s*=\s*(\S+)", metadata, re.MULTILINE)
assert [d for d in runtime_deps if re.split(r"[<>=]", d)[0] == "kwin"] == ["kwin"], runtime_deps
assert {"ffmpeg", "libpulse"}.issubset(runtime_deps), runtime_deps
print("PASS: dependency diagnostics, reviewed KWin SDKs, the unreviewed-SDK opt-in and Arch runtime dependencies")
