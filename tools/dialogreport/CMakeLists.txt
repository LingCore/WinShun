add_executable(WinShunDialogReport main.cpp ../../src/plugin/runner/Json.cpp ../../resources/plugin.manifest)
target_include_directories(WinShunDialogReport PRIVATE ../../src)
target_link_libraries(WinShunDialogReport PRIVATE winshun_options advapi32 dwmapi ole32 shell32 user32 version)
winshun_standalone(WinShunDialogReport "Win顺 文件对话框诊断 · WinShun dialog report")

add_executable(WinShunDialogFixture fixture.cpp ../../src/plugin/runner/Json.cpp)
target_include_directories(WinShunDialogFixture PRIVATE ../../src)
target_link_libraries(WinShunDialogFixture PRIVATE winshun_options ole32 shell32 user32)
winshun_standalone(WinShunDialogFixture)
