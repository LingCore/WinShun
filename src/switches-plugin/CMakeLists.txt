# Optional native switch provider. The application links only its async UI
# adapter; device watchers and power handles are confined to this process.
set(app_dir "${PROJECT_SOURCE_DIR}/src/app")
set(core_dir "${PROJECT_SOURCE_DIR}/src/core")
set(native_sources)
foreach(name IN ITEMS LidOverride SwitchAudio SwitchExplorer SwitchKeepAwake SwitchRadios SwitchTheme SystemSwitches)
    list(APPEND native_sources "platform/${name}.cpp" "platform/${name}.h")
endforeach()
qt_add_library(wsswitch_native STATIC ${native_sources}
    ${app_dir}/platform/RegistryWatch.cpp ${app_dir}/platform/SettingBroadcast.cpp
    ${core_dir}/Win32Util.cpp)
target_include_directories(wsswitch_native PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${app_dir} ${core_dir})
target_link_libraries(wsswitch_native PUBLIC winshun_options Qt6::Core
    PRIVATE ole32 oleaut32 shell32 advapi32 user32 gdi32 powrprof iphlpapi windowsapp)

qt_add_library(wsswitch_service STATIC SwitchProtocol.cpp SwitchProtocol.h SwitchService.cpp SwitchService.h
    ${app_dir}/platform/ComWorker.cpp)
target_include_directories(wsswitch_service PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${app_dir} ${core_dir})
target_link_libraries(wsswitch_service PUBLIC winshun_options Qt6::Core PRIVATE ole32 user32)

add_executable(WinShunSwitches WIN32 stub.cpp)
target_include_directories(WinShunSwitches PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-common)
target_link_libraries(WinShunSwitches PRIVATE winshun_options)
winshun_standalone(WinShunSwitches "Win顺 系统开关插件 · WinShun system switches plugin")
qt_add_library(WinShunSwitchesApp SHARED PluginMain.cpp)
target_link_libraries(WinShunSwitchesApp PRIVATE wsswitch_native wsswitch_service)

# Reuse the existing switch translations without running a second lupdate
# over the shared catalog. Relative paths also work on non-Chinese Windows.
winshun_translations(WinShunSwitchesApp switch_translations ../app/i18n/winshun)
