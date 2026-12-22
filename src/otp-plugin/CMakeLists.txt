# WinShunOtp.exe: the winshun.otp plugin for the plugin library (package/,
# "两步验证码", GitHub #812; not in the setup), a resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h): the codes of two-step
# sign-in. No Qt, the C runtime linked in; its window is Win顺's (hostUi).
# The codes (Otp), what is read from a file (Import) and what is kept (Store)
# are plain C++ that tests/tst_otp.cpp builds in again.
add_executable(WinShunOtp
    main.cpp
    Import.cpp Import.h
    Otp.cpp Otp.h
    Store.cpp Store.h
)
target_include_directories(WinShunOtp PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(WinShunOtp PRIVATE winshun_options bcrypt crypt32 ole32 user32)
winshun_standalone(WinShunOtp "Win顺 两步验证码")
# Codes copied without a trace in the clipboard histories (`secret`) need this Win顺.
winshun_library_plugin(winshun.otp NEEDS_THIS_VERSION PROGRAMS WinShunOtp)
