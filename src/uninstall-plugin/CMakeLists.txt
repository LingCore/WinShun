# WinShunUninstall.exe: the winshun.uninstall plugin ("应用卸载") that comes
# with Win顺 (plugins/winshun.uninstall; the bundled_plugins target copies it
# in), a resident C++ plugin on the single-header SDK (src/plugins-sdk/winshun.h).
# Runs with the user's normal rights so machine-wide desktop uninstallers trigger
# Windows UAC naturally and PackageManager targets the logged-in user. No Qt,
# the C runtime linked in.
add_executable(WinShunUninstall
    main.cpp
    Catalog.cpp Catalog.h
    ${PROJECT_SOURCE_DIR}/src/core/Pinyin.cpp
    ${PROJECT_SOURCE_DIR}/src/core/PinyinTable.cpp
    ${PROJECT_SOURCE_DIR}/resources/WinShunUninstall.rc
)
target_include_directories(WinShunUninstall PRIVATE
    ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/plugins-common
    ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(WinShunUninstall PRIVATE
    winshun_options advapi32 ole32 psapi shell32 shlwapi user32 windowsapp)
set_target_properties(WinShunUninstall PROPERTIES
    AUTOMOC OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
