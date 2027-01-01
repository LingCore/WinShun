winshun_window_starter(WinShunCalendar "Win顺 时钟与日历")
add_library(WinShunCalendarFace SHARED NativeClock.cpp NativeClock.def ClockLink.h)
target_link_libraries(WinShunCalendarFace PRIVATE winshun_options ole32 oleaut32 user32)
set_target_properties(WinShunCalendarFace PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
winshun_window(WinShunCalendarApp
    SOURCES Main.cpp Calendar.h Planner.h Planner.cpp Clock.h Clock.cpp QuietTime.h ../capture-plugin/Protocol.cpp
        ../app/FrameReveal.cpp ../app/PopupReveal.cpp ../app/PopupReveal.h
    SHARED ChoiceBox ComboPopup InputBox ToggleSwitch ToggleGlow
    OWN qml/CalendarPanel.qml qml/MonthGrid.qml qml/EventEditor.qml qml/ClockEditor.qml qml/CalendarKey.qml
        qml/ReminderAlert.qml)
qt_add_lupdate(WinShunCalendarApp LUPDATE_TARGET calendar_lupdate
    TS_FILES i18n/calendar_en.ts i18n/calendar_ru.ts i18n/calendar_zh_TW.ts)
winshun_translations(WinShunCalendarApp calendar_translation i18n/calendar)
winshun_library_plugin(winshun.calendar PROGRAMS WinShunCalendar WinShunCalendarApp WinShunCalendarFace NEEDS_THIS_VERSION)
