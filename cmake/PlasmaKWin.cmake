# KWin's effect IID includes the patch version. Build one binary per reviewed SDK;
# this list is not a range of runtime ABIs that any single binary can serve.
find_package(KWin REQUIRED CONFIG)
set(reviewed_kwin_sdks 6.8.3 6.8.4)
if(NOT KWin_VERSION IN_LIST reviewed_kwin_sdks)
  message(FATAL_ERROR "Unreviewed KWin SDK: ${KWin_VERSION}. The native capture effect supports builds against: ${reviewed_kwin_sdks}.")
endif()
