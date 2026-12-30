winshun_window_starter(WinShunCalendar "Win顺 时钟与日历")
winshun_window(WinShunCalendarApp
    SOURCES Main.cpp Calendar.h Planner.h Planner.cpp Clock.h Clock.cpp ../capture-plugin/Protocol.cpp
    SHARED ChoiceBox ComboPopup InputBox
    OWN qml/CalendarPanel.qml qml/MonthGrid.qml qml/EventEditor.qml qml/ClockEditor.qml qml/CalendarKey.qml
    LIBRARIES uiautomationcore)
qt_add_lupdate(WinShunCalendarApp LUPDATE_TARGET calendar_lupdate
    TS_FILES i18n/calendar_en.ts i18n/calendar_ru.ts i18n/calendar_zh_TW.ts)
winshun_translations(WinShunCalendarApp calendar_translation i18n/calendar)
winshun_library_plugin(winshun.calendar PROGRAMS WinShunCalendar WinShunCalendarApp NEEDS_THIS_VERSION)
