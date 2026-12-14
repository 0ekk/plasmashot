# KWin's effect IID includes the patch version. Build one binary per reviewed SDK;
# this list is not a range of runtime ABIs that any single binary can serve.
find_package(KWin REQUIRED CONFIG)
set(reviewed_kwin_sdks 6.8.3 6.8.4)
if(NOT KWin_VERSION IN_LIST reviewed_kwin_sdks)
  set(kwin_risk "The effect then uses unreviewed private KWin interfaces: capture can fail, leak excluded windows or crash KWin.")
  if(NOT "$ENV{PLASMASHOT_ALLOW_UNREVIEWED_KWIN}" STREQUAL "1")
    message(FATAL_ERROR "Unreviewed KWin SDK: ${KWin_VERSION}. The native capture effect supports builds against: ${reviewed_kwin_sdks}. "
      "To build anyway at your own risk, set PLASMASHOT_ALLOW_UNREVIEWED_KWIN=1. ${kwin_risk}")
  endif()
  message(WARNING "Building against unreviewed KWin SDK ${KWin_VERSION} because PLASMASHOT_ALLOW_UNREVIEWED_KWIN=1. ${kwin_risk}")
endif()
