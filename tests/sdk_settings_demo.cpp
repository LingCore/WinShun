#include "winshun.h"

#include <fstream>
#include <string>

namespace {

// What a plugin does with its data folder: make it, write a file in it.
bool writeState(const std::filesystem::path& folder)
{
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    std::ofstream out(folder / "state.json", std::ios::binary | std::ios::trunc);
    out << "{}";
    return out.good();
}

// A plugin on the SDK for tst_pluginsdk: query() reports what the settings
// hooks saw. DemoPluginBase keeps the default showSettings(), DemoPlugin
// overrides it.
class DemoPluginBase : public winshun::Plugin {
protected:
    winshun::Items query(const winshun::Query& q) override
    {
        if (q.text == "write")
            return {winshun::Item("sdk-write", "state written").withData(winshun::Json::Object {
                {"written", writeState(dataPath())}})};
        return {winshun::Item("sdk-settings", "SDK settings demo").withData(winshun::Json::Object {
            {"showSettingsCalls", m_showSettingsCalls},
            {"settingsChangedCalls", m_settingsChangedCalls},
            {"settings", settings()}})};
    }

    void initialized() override
    {
        updateSettings(winshun::Json::Object {
            {"text", "from SDK"},
            {"number", 12.5},
            {"enabled", true},
            {"choice", "fast"}});
    }

    void settingsChanged(const winshun::Json&) override { ++m_settingsChangedCalls; }

    int m_showSettingsCalls = 0;
    int m_settingsChangedCalls = 0;
};

class DemoPlugin : public DemoPluginBase {
protected:
    void showSettings() override
    {
        ++m_showSettingsCalls;
    }
};

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--default")
        return DemoPluginBase().serve();
    return DemoPlugin().serve();
}
