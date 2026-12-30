// WinShunDeskBox.exe: the winshun.deskbox plugin for the plugin library
// (package/, "桌面盒子"; not in the setup). A resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h):
//   - Wallpaper-layer real-folder portals and Win顺-indexed Smart Boxes
//     (zero Explorer DLL injection, survives Win+D and explorer.exe restarts).
//   - Instant Peek topmost overlay, Privacy Shield, roll-up header, multi-tab
//     boxes, native OLE drag-in/drag-out, and inline Pinyin filtering.
//   - Dry-run auto-organize rules with transactional Undo log.
//   - Native Win顺 hostUi Manager & Quick Note editor; Direct2D software
//     rendering + IdleTrim for low idle memory.
//
// Offscreen preview switch:
//   --preview <dir>   renders representative boxes across themes (fluent/brand/
//                     tactile/liquid), light & dark, ZH & EN, narrow (220dp) &
//                     standard widths, 100% & 150% DPI, and privacy/collapsed
//                     states to PNGs in <dir> for visual inspection (tst_deskbox).

#include "winshun.h"

#include "BoxHost.h"
#include "BoxRenderer.h"
#include "ConflictCheck.h"
#include "DesktopLayer.h"
#include "IdleTrim.h"
#include "Look.h"
#include "ManagerUi.h"
#include "Matcher.h"
#include "Model.h"
#include "Organizer.h"
#include "PopupMenu.h"
#include "SmartBox.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using winshun::Action;
using winshun::ActionRequest;
using winshun::Effects;
using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;
namespace effect = winshun::effect;

namespace {

constexpr const char* kIconMain = "ph:squares-four";
constexpr const char* kIconPeek = "ph:eye";
constexpr const char* kIconPrivacy = "ph:lock-simple";
constexpr const char* kIconFolder = "ph:folder";
constexpr const char* kIconSmart = "ph:sparkle";
constexpr const char* kIconNote = "ph:note-pencil";
constexpr const char* kIconOrganize = "ph:broom";
constexpr const char* kIconUndo = "ph:arrow-u-up-left";
constexpr const char* kIconTrash = "ph:trash";
constexpr const char* kIconInfo = "ph:info";

int intSetting(const Json& s, const char* key, int fallback, int low, int high)
{
    const Json& v = s[key];
    int n = v.isNumber() ? static_cast<int>(v.toInt(fallback)) : fallback;
    return std::clamp(n, low, high);
}

std::vector<std::string> splitCommaList(const std::string& raw)
{
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < raw.size()) {
        const std::size_t sep = raw.find_first_of(",;，； ", i);
        const std::size_t end = sep == std::string::npos ? raw.size() : sep;
        std::string token = winshun::trim(raw.substr(i, end - i));
        while (!token.empty() && token.front() == '.')
            token.erase(token.begin());
        for (char& c : token) {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        if (!token.empty())
            out.push_back(std::move(token));
        if (sep == std::string::npos)
            break;
        i = sep + 1;
    }
    return out;
}

std::string folderLeafName(const std::string& path, bool zh)
{
    const std::string resolved = deskbox::resolveKnownPath(path);
    const std::filesystem::path p = winshun::fsPath(resolved).lexically_normal();
    std::wstring leaf = p.filename().wstring();
    if (leaf.empty())
        leaf = p.parent_path().filename().wstring();
    if (leaf.empty())
        return zh ? "文件夹" : "Folder";
    return winshun::utf8(leaf);
}

// Offscreen visual verification helper invoked via `WinShunDeskBox.exe --preview <dir>`.
int runOffscreenPreview(const std::filesystem::path& outDir)
{
    deskbox::BoxRenderer renderer;
    if (!renderer.init())
        return 2;

    const std::int64_t nowSec = 1798250400; // 2026-12-26
    const std::vector<deskbox::FileEntry> sampleItems = {
        {L"\u9879\u76ee\u8d44\u6599", L"C:\\Work\\\u9879\u76ee\u8d44\u6599", L"", L"", true, 0, nowSec - 600},
        {L"2026\u5e74\u5ea6\u8ba1\u5212\u62a5\u544a.pdf", L"C:\\Work\\report.pdf", L"pdf", L"", false, 2'450'000, nowSec - 1800},
        {L"\u4ea7\u54c1\u9700\u6c42\u6e05\u5355.docx", L"C:\\Work\\spec.docx", L"docx", L"", false, 480'000, nowSec - 86400},
        {L"\u8d22\u52a1\u660e\u7ec6_Q4.xlsx", L"C:\\Work\\q4.xlsx", L"xlsx", L"", false, 128'000, nowSec - 172800},
        {L"\u754c\u9762\u8bbe\u8ba1\u7a3f.png", L"C:\\Work\\ui.png", L"png", L"", false, 1'850'000, nowSec - 300},
        {L"release-v0.99.zip", L"C:\\Work\\release.zip", L"zip", L"", false, 18'400'000, nowSec - 259200},
        {L"\u89c6\u9891\u6f14\u793a.mp4", L"C:\\Work\\demo.mp4", L"mp4", L"", false, 52'000'000, nowSec - 400000},
        {L"README.md", L"C:\\Work\\README.md", L"md", L"", false, 14'200, nowSec - 1200},
    };

    const std::vector<deskbox::FileEntry> sampleEn = {
        {L"Projects", L"C:\\Work\\Projects", L"", L"", true, 0, nowSec - 600},
        {L"Quarterly-Report-2026.pdf", L"C:\\Work\\Quarterly-Report-2026.pdf", L"pdf", L"", false, 2'450'000, nowSec - 1800},
        {L"Architecture-Spec.docx", L"C:\\Work\\Architecture-Spec.docx", L"docx", L"", false, 480'000, nowSec - 86400},
        {L"Budget-Q4.xlsx", L"C:\\Work\\Budget-Q4.xlsx", L"xlsx", L"", false, 128'000, nowSec - 172800},
        {L"Hero-Mockup.png", L"C:\\Work\\Hero-Mockup.png", L"png", L"", false, 1'850'000, nowSec - 300},
        {L"winshun-release.zip", L"C:\\Work\\winshun-release.zip", L"zip", L"", false, 18'400'000, nowSec - 259200},
    };

    auto makeBox = [](int w, int h, bool collapsed, bool privacy, deskbox::ViewMode vm, bool twoTabs, bool zh) {
        deskbox::Box b;
        b.id = "preview";
        b.width = w;
        b.height = h;
        b.collapsed = collapsed;
        b.privacy = privacy;
        b.tabs.push_back(deskbox::Tab {
            .id = "t1",
            .title = zh ? "\u684c\u9762\u6587\u4ef6" : "Desktop",
            .kind = deskbox::BoxKind::Folder,
            .folderPath = "%DESKTOP%",
            .viewMode = vm,
        });
        if (twoTabs) {
            b.tabs.push_back(deskbox::Tab {
                .id = "t2",
                .title = zh ? "\u6700\u8fd1 7 \u5929" : "Recent 7d",
                .kind = deskbox::BoxKind::Smart,
                .viewMode = vm,
            });
        }
        return b;
    };

    enum class Preview { Normal, EmptyStorage, Capsule, TabDrop, TabOrder, MergeSource, Restore, AutoRestore, DesktopIcon, Reorder };
    auto renderCase = [&](const wchar_t* fileName, const std::string& style, bool dark, const std::string& locale,
                          UINT dpi, const deskbox::Box& box, const std::vector<deskbox::FileEntry>& items,
                          const std::wstring& filter = {}, bool peek = false, const std::wstring& note = {},
                          Preview preview = Preview::Normal) {
        Json appearance = Json::Object {{"uiStyle", style}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}};
        deskbox::Look look = deskbox::lookOf(appearance, dark ? "dark" : "light", locale, 92, 0);
        const double scale = static_cast<double>(dpi) / 96.0;
        const bool standalone = preview == Preview::DesktopIcon;
        const auto metrics = standalone ? deskbox::desktopIconMetrics({48, 115, 148, 144}, dpi) : deskbox::DesktopIconMetrics {};
        const int pxW = standalone ? metrics.width : static_cast<int>(std::lround(box.width * scale));
        const int pxH = standalone ? metrics.height
            : static_cast<int>(std::lround((box.collapsed && preview != Preview::Capsule ? deskbox::kCollapsedHeight : box.height) * scale));

        deskbox::Surface surface;
        if (!surface.ensure(pxW, pxH))
            return false;
        deskbox::RenderState st;
        st.box = box;
        st.visibleItems = deskbox::filterAndSort(items, filter, deskbox::SortBy::Name, false);
        st.filterQuery = filter;
        st.peekActive = peek;
        if (preview == Preview::EmptyStorage)
            st.statusNotice = deskbox::storageDropHint(look.lang);
        st.capsuleMode = preview == Preview::Capsule;
        st.tabDropTarget = preview == Preview::TabDrop;
        if (preview == Preview::TabOrder)
            st.tabInsert = box.activeTab - 1;
        if (preview == Preview::MergeSource) {
            st.mergeTargetTitle = locale == "en" ? L"Documents" : locale == "zh_TW" ? L"\u6587\u4ef6\u8cc7\u6599" : L"\u6587\u6863\u8d44\u6599";
        }
        st.dropActive = st.dropRestore = preview == Preview::Restore || preview == Preview::AutoRestore;
        st.desktopIcon = standalone;
        st.desktopMetrics = metrics;
        st.noteText = note;
        st.nowSec = nowSec;
        st.hoverIndex = items.empty() ? -1 : 1;
        if (!st.desktopIcon || dark)
            st.selection.select(st.visibleItems, 0);

        if (preview == Preview::Reorder) {
            st.selection.select(st.visibleItems, 2, true);
            st.hoverIndex = -1;
            st.insertion.slot = 1;
        }
        if (st.dropRestore) {
            st.selection = {};
            st.hoverIndex = -1;
            st.insertion.slot = preview == Preview::Restore ? 1 : -1;
        }
        std::vector<deskbox::HitZone> hits;
        if (!renderer.render(surface, look, dpi, st, hits))
            return false;
        return deskbox::BoxRenderer::saveSurfacePng(surface, outDir / fileName);
    };

    bool ok = true;
    ok &= renderCase(L"fluent-light-zh-grid.png", "fluent", false, "zh", 96,
        makeBox(360, 290, false, false, deskbox::ViewMode::Grid, true, true), sampleItems);
    ok &= renderCase(L"fluent-dark-zh-list-150.png", "fluent", true, "zh", 144,
        makeBox(360, 300, false, false, deskbox::ViewMode::List, true, true), sampleItems, L"bg", true);
    ok &= renderCase(L"brand-dark-en-grid.png", "brand", true, "en", 96,
        makeBox(360, 280, false, false, deskbox::ViewMode::Grid, true, false), sampleEn);
    ok &= renderCase(L"tactile-light-narrow-150.png", "tactile", false, "zh", 144,
        makeBox(220, 260, false, false, deskbox::ViewMode::List, true, true), sampleItems);
    ok &= renderCase(L"liquid-dark-privacy.png", "liquid", true, "zh", 96,
        makeBox(340, 240, false, true, deskbox::ViewMode::Grid, false, true), sampleItems);
    ok &= renderCase(L"return-grid-150.png", "fluent", true, "zh", 144,
        makeBox(348, 246, false, false, deskbox::ViewMode::Grid, true, true), sampleItems, {}, false, {}, Preview::Restore);
    ok &= renderCase(L"collapsed-header.png", "brand", false, "zh", 96,
        makeBox(340, 240, true, false, deskbox::ViewMode::Grid, true, true), sampleItems);

    for (const std::string lang : {"zh", "zh_TW", "en"}) {
        const auto& items = lang == "en" ? sampleEn : sampleItems;
        auto layout = deskbox::defaultLayout({0, 0, 1440, 900}, lang != "en");
        layout.externalFolders = true;
        const auto spec = deskbox::buildManagerWindow(layout, {.activeTab = "backups"}, {},
            {{.name = "layout-20261226-091500", .boxCount = static_cast<int>(layout.boxes.size())}}, deskbox::langOf(lang));
        std::ofstream manager(outDir / ("manager-" + lang + ".json"), std::ios::binary);
        manager << spec.dump();
        manager.close();
        ok &= manager.good();
        for (const bool dark : {false, true}) {
            const std::wstring suffix = winshun::wide(lang) + (dark ? L"-dark.png" : L"-light.png");
            const UINT dpi = lang == "zh_TW" ? 120 : lang == "en" ? 168 : dark ? 144 : 96;
            auto box = makeBox(deskbox::kMinBoxWidth, deskbox::kMinBoxHeight, false, false, deskbox::ViewMode::Grid, false, lang != "en");
            if (lang == "zh_TW")
                box.tabs.front().title = "桌面檔案";
            deskbox::RenderState state;
            state.box = box;
            const auto menuLook = deskbox::lookOf(Json::Object {{"uiStyle", "fluent"}}, dark ? "dark" : "light", lang, 88);
            deskbox::Surface menu;
            ok &= deskbox::renderThemedMenuPreview(menu, menuLook, dpi,
                deskbox::ItemMenu::entries(menuLook.lang, state, items.front()), 0)
                && deskbox::BoxRenderer::saveSurfacePng(menu, outDir / (L"folder-menu-" + suffix));
            state.externalFolders = true;
            ok &= deskbox::renderThemedMenuPreview(menu, menuLook, dpi,
                deskbox::ItemMenu::entries(menuLook.lang, state, items.front()), 0)
                && deskbox::BoxRenderer::saveSurfacePng(menu, outDir / (L"external-menu-" + suffix));
            box.collapsed = true;
            ok &= renderCase((L"rolled-" + suffix).c_str(), "fluent", dark, lang, dpi, box, {});
            box.collapsed = false;
            ok &= renderCase((L"expanded-" + suffix).c_str(), "fluent", dark, lang, dpi, box, {items.front()});
            ok &= renderCase((L"storage-" + suffix).c_str(), "fluent", dark, lang, dpi, box, {},
                {}, false, {}, Preview::EmptyStorage);
            ok &= renderCase((L"restore-" + suffix).c_str(), "fluent", dark, lang, dpi, box, items,
                {}, false, {}, Preview::Restore);
            ok &= renderCase((L"auto-restore-" + suffix).c_str(), "fluent", dark, lang, dpi, box, items,
                {}, false, {}, Preview::AutoRestore);
            box.height = 230;
            ok &= renderCase((L"reorder-grid-" + suffix).c_str(), "fluent", dark, lang, dpi, box, items,
                {}, false, {}, Preview::Reorder);
            box.tabs.front().viewMode = deskbox::ViewMode::List;
            ok &= renderCase((L"restore-list-" + suffix).c_str(), "fluent", dark, lang, dpi, box, items,
                {}, false, {}, Preview::Restore);
            ok &= renderCase((L"reorder-list-" + suffix).c_str(), "fluent", dark, lang, dpi, box, items,
                {}, false, {}, Preview::Reorder);
            ok &= renderCase((L"icon-" + suffix).c_str(), "fluent", dark, lang, dpi, box, {items[1]},
                {}, false, {}, Preview::DesktopIcon);
            auto& smart = box.tabs.front();
            smart.kind = deskbox::BoxKind::Smart;
            smart.title = lang == "en" ? "Recent 7d" : "最近 7 天";
            const Json answer = Json::Object {{"items", Json::Array {
                Json::Object {{"path", "C:/Work/Project.v2"}, {"type", "folder"}, {"modified", nowSec - 3600}},
                Json::Object {{"path", "C:/Work/Plan.pdf"}, {"type", "file"}, {"modified", nowSec - 86400}},
                Json::Object {{"path", "C:/Work/Old.pdf"}, {"type", "file"}, {"modified", nowSec - 8 * 86400}},
            }}};
            ok &= renderCase((L"smart-" + suffix).c_str(), "fluent", dark, lang, dpi, box,
                deskbox::smartEntries(smart, answer, nowSec));
        }
    }

    deskbox::Box noteBox;
    noteBox.id = "note";
    noteBox.width = 320;
    noteBox.height = 220;
    noteBox.tabs.push_back(deskbox::Tab {.id = "tn", .title = "\u968f\u624b\u8bb0", .kind = deskbox::BoxKind::Note});
    ok &= renderCase(L"note-light-zh.png", "fluent", false, "zh", 96, noteBox, {}, {}, false,
        L"# \u4eca\u65e5\u5f85\u529e\n- \u5b8c\u6210 Win\u987a \u684c\u9762\u76d2\u5b50\u63d2\u4ef6\n- \u5bf9\u6bd4 100% / 150% DPI \u622a\u56fe\n- \u6574\u7406\u684c\u9762\u4e34\u65f6\u6587\u4ef6");

    // Edge-docked capsule & tab drag-merge visual previews (150% DPI).
    {
        const deskbox::RectI work {0, 0, 1920, 1040};
        deskbox::Box capRight = makeBox(340, 260, false, false, deskbox::ViewMode::Grid, false, true);
        capRight.edgeDock = true;
        capRight.dockEdge = "right";
        capRight.accentHex = "#C84B31";
        const deskbox::RectI rr = deskbox::edgeCapsuleRect(deskbox::RectI {1580, 160, 1920, 420}, work, "right");
        capRight.width = rr.width();
        capRight.height = rr.height();
        ok &= renderCase(L"edge-capsule-right-150.png", "brand", true, "zh", 144, capRight, sampleItems, {}, false, {}, Preview::Capsule);

        deskbox::Box capTop = makeBox(340, 260, false, false, deskbox::ViewMode::Grid, false, true);
        capTop.edgeDock = true;
        capTop.dockEdge = "top";
        const deskbox::RectI tr = deskbox::edgeCapsuleRect(deskbox::RectI {700, 0, 1040, 260}, work, "top");
        capTop.width = tr.width();
        capTop.height = tr.height();
        ok &= renderCase(L"edge-capsule-top-150.png", "fluent", false, "zh", 144, capTop, sampleItems, {}, false, {}, Preview::Capsule);

        deskbox::Box dropBox = makeBox(340, 260, false, false, deskbox::ViewMode::Grid, true, true);
        ok &= renderCase(L"tab-drop-target-150.png", "fluent", true, "zh", 144, dropBox, sampleItems, {}, false, {}, Preview::TabDrop);
        deskbox::Box dropCollapsed = makeBox(260, 220, true, false, deskbox::ViewMode::Grid, false, true);
        ok &= renderCase(L"tab-drop-collapsed-150.png", "brand", false, "zh", 144, dropCollapsed, sampleItems, {}, false, {}, Preview::TabDrop);

        // Whole-box merge source preview & crowded narrow multi-tab overflow across zh / zh_TW / en, light / dark.
        for (const std::string lang : {"zh", "zh_TW", "en"}) {
            const auto& items = lang == "en" ? sampleEn : sampleItems;
            for (const bool dark : {false, true}) {
                const std::wstring suffix = winshun::wide(lang) + (dark ? L"-dark.png" : L"-light.png");
                const UINT dpi = dark ? 144 : 96;
                deskbox::Box manyTabs;
                manyTabs.id = "overflow";
                manyTabs.width = deskbox::kMinBoxWidth;
                manyTabs.height = 200;
                manyTabs.activeTab = 4;
                const char* t1 = lang == "en" ? "Apps" : lang == "zh_TW" ? "\u5e38\u7528\u8edf\u9ad4" : "\u5e38\u7528\u8f6f\u4ef6";
                const char* t2 = lang == "en" ? "Docs" : lang == "zh_TW" ? "\u6587\u4ef6\u8cc7\u6599" : "\u6587\u6863\u8d44\u6599";
                const char* t3 = lang == "en" ? "Images" : lang == "zh_TW" ? "\u5716\u7247\u7d20\u6750" : "\u56fe\u7247\u7d20\u6750";
                const char* t4 = lang == "en" ? "Downloads" : lang == "zh_TW" ? "\u4e0b\u8f09" : "\u4e0b\u8f7d";
                const char* t5 = lang == "en" ? "Projects" : lang == "zh_TW" ? "\u5c08\u6848\u76ee\u9304" : "\u9879\u76ee\u76ee\u5f55";
                manyTabs.tabs = {
                    {.id = "to1", .title = t1, .kind = deskbox::BoxKind::Folder, .folderPath = "%DESKTOP%"},
                    {.id = "to2", .title = t2, .kind = deskbox::BoxKind::Folder, .folderPath = "%DOCUMENTS%"},
                    {.id = "to3", .title = t3, .kind = deskbox::BoxKind::Folder, .folderPath = "%PICTURES%"},
                    {.id = "to4", .title = t4, .kind = deskbox::BoxKind::Folder, .folderPath = "%DOWNLOADS%"},
                    {.id = "to5", .title = t5, .kind = deskbox::BoxKind::Folder, .folderPath = "%USERPROFILE%"},
                };
                ok &= renderCase((L"tab-overflow-narrow-" + suffix).c_str(), "fluent", dark, lang, dpi, manyTabs, items);
                manyTabs.tabs.back().title = lang == "en" ? "Quarterly planning and project review documents"
                    : lang == "zh_TW" ? "季度工作規劃與專案評審資料" : "季度工作规划与项目评审资料";
                const UINT dragDpi = lang == "zh_TW" ? 120 : lang == "en" ? 168 : dpi;
                ok &= renderCase((L"tab-order-" + suffix).c_str(), "fluent", dark, lang, dragDpi, manyTabs, {items.front()},
                    {}, false, {}, Preview::TabOrder);
                deskbox::Surface tip;
                const auto tipLook = deskbox::lookOf(Json::Object {{"uiStyle", "fluent"}}, dark ? "dark" : "light", lang, 92, 0);
                ok &= deskbox::renderThemedTooltip(tip, tipLook, dragDpi, winshun::wide(manyTabs.tabs.back().title), {})
                    && deskbox::BoxRenderer::saveSurfacePng(tip, outDir / (L"tab-title-" + suffix));

                deskbox::Box srcBox = makeBox(deskbox::kMinBoxWidth, 180, false, false, deskbox::ViewMode::Grid, false, lang != "en");
                if (lang == "zh_TW")
                    srcBox.tabs.front().title = "\u5e38\u7528\u8edf\u9ad4";
                ok &= renderCase((L"merge-source-narrow-" + suffix).c_str(), "brand", dark, lang, dpi, srcBox, items, {}, false, {}, Preview::MergeSource);
            }
        }
    }

    // Frosted wallpaper blur previews at 150% DPI (dark & light over a rich aurora gradient).
    {
        auto aurora = std::make_shared<deskbox::BlurredBackdrop>();
        aurora->id = 9001;
        aurora->monitorRect = RECT {0, 0, 1920, 1080};
        aurora->width = 480;
        aurora->height = 270;
        aurora->blurStrength = 65;
        aurora->pixels.resize(static_cast<std::size_t>(aurora->width) * static_cast<std::size_t>(aurora->height) * 4u);
        for (int y = 0; y < aurora->height; ++y) {
            for (int x = 0; x < aurora->width; ++x) {
                const double nx = static_cast<double>(x) / aurora->width;
                const double ny = static_cast<double>(y) / aurora->height;
                const double wave = std::sin(nx * 6.28318 * 1.4 + ny * 3.14159);
                const std::uint8_t r = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(28 + 115 * nx + 55 * wave), 0, 255));
                const std::uint8_t g = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(54 + 135 * (1.0 - ny) + 45 * std::cos(nx * 5.0)), 0, 255));
                const std::uint8_t b = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(92 + 120 * ny - 30 * wave), 0, 255));
                const std::size_t idx = (static_cast<std::size_t>(y) * aurora->width + x) * 4u;
                aurora->pixels[idx + 0] = b;
                aurora->pixels[idx + 1] = g;
                aurora->pixels[idx + 2] = r;
                aurora->pixels[idx + 3] = 255;
            }
        }
        deskbox::blurBgra32(aurora->pixels.data(), aurora->width, aurora->height, 14);

        auto renderFrosted = [&](const wchar_t* name, bool dark, int opacityPct) {
            const deskbox::Box b = makeBox(360, 290, false, false, deskbox::ViewMode::Grid, true, true);
            const deskbox::Look lk = deskbox::lookOf(Json::Object {{"uiStyle", "brand"}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}}, dark ? "dark" : "light", "zh", opacityPct, 65);
            deskbox::Surface s;
            if (!s.ensure(540, 435))
                return false;
            deskbox::RenderState st;
            st.box = b;
            st.visibleItems = sampleItems;
            st.filterQuery = L"bg";
            st.searchActive = true;
            st.searchCaretVisible = true;
            st.backdrop = aurora;
            st.windowScreenRect = RECT {1100, 120, 1640, 555};
            st.nowSec = nowSec;
            st.hoverIndex = 1;
            st.selection.select(st.visibleItems, 0);
            std::vector<deskbox::HitZone> hits;
            return renderer.render(s, lk, 144, st, hits) && deskbox::BoxRenderer::saveSurfacePng(s, outDir / name);
        };
        ok &= renderFrosted(L"frosted-dark-blur-150.png", true, 58);
        ok &= renderFrosted(L"frosted-light-blur-150.png", false, 58);
    }

    // Themed D2D popup menu previews (Phosphor icons, drop shadow, cascading & color-swatch submenu at 150% DPI).
    const std::vector<deskbox::MenuEntry> menuSample = {
        {.id = 1, .text = L"\u65b0\u5efa", .icon = deskbox::PhIcon::Plus, .children = {
            {.id = 11, .text = L"\u65b0\u5efa\u6587\u4ef6\u5939", .icon = deskbox::PhIcon::FolderPlus},
            {.id = 12, .text = L"\u65b0\u5efa\u6587\u672c\u6587\u6863 (.txt)", .icon = deskbox::PhIcon::FileText},
            {.id = 13, .text = L"\u65b0\u5efa Markdown \u7b14\u8bb0 (.md)", .icon = deskbox::PhIcon::NotePencil},
        }},
        {.id = 2, .text = L"\u7c98\u8d34", .shortcut = L"Ctrl+V", .enabled = false, .icon = deskbox::PhIcon::Clipboard},
        {.id = 3, .text = deskbox::openInFileManagerText(deskbox::Lang::Zh), .icon = deskbox::PhIcon::FolderOpen},
        {.id = 4, .text = L"\u5728\u6b64\u6253\u5f00\u7ec8\u7aef", .icon = deskbox::PhIcon::TerminalWindow},
        deskbox::MenuEntry::sep(),
        {.id = 5, .text = L"\u6392\u5e8f\u65b9\u5f0f", .icon = deskbox::PhIcon::ArrowsDownUp, .children = {
            {.id = 51, .text = L"\u6309\u540d\u79f0", .checked = true},
            {.id = 52, .text = L"\u6309\u4fee\u6539\u65f6\u95f4"},
        }},
        {.id = 6, .text = L"\u5916\u89c2\u4e0e\u884c\u4e3a", .icon = deskbox::PhIcon::Palette, .children = {
            {.id = 61, .text = L"\u56fe\u6807\u7f51\u683c\u89c6\u56fe", .checked = true, .icon = deskbox::PhIcon::SquaresFour},
            {.id = 62, .text = L"\u7d27\u51d1\u5217\u8868\u89c6\u56fe", .icon = deskbox::PhIcon::List},
        }},
        deskbox::MenuEntry::sep(),
        {.id = 7, .text = L"\u684c\u9762\u6574\u7406", .icon = deskbox::PhIcon::Broom, .children = {
            {.id = 71, .text = L"\u4e00\u952e\u6309\u7c7b\u578b\u5206\u76d2\u6574\u7406\u684c\u9762", .icon = deskbox::PhIcon::Sparkle},
        }},
        {.id = 8, .text = L"\u684c\u9762\u8bbe\u7f6e", .icon = deskbox::PhIcon::SlidersHorizontal, .children = {
            {.id = 81, .text = L"\u9690\u85cf\u7cfb\u7edf\u539f\u751f\u684c\u9762\u56fe\u6807", .checked = true},
        }},
        deskbox::MenuEntry::sep(),
        {.id = 9, .text = L"\u7ba1\u7406\u684c\u9762\u76d2\u5b50\u4e0e\u89c4\u5219\u2026", .icon = deskbox::PhIcon::GearSix},
        {.id = 10, .text = L"\u79fb\u9664\u6b64\u76d2\u5b50\uff08\u4e0d\u5220\u6587\u4ef6\uff09", .danger = true, .icon = deskbox::PhIcon::Trash},
    };
    const std::vector<deskbox::MenuEntry> swatchSubmenuSample = {
        {.id = 1, .text = L"\u56fe\u6807\u7f51\u683c\u89c6\u56fe", .checked = true, .icon = deskbox::PhIcon::SquaresFour},
        {.id = 2, .text = L"\u7d27\u51d1\u5217\u8868\u89c6\u56fe", .icon = deskbox::PhIcon::List},
        deskbox::MenuEntry::sep(),
        {.id = 3, .text = L"\u8d34\u8fb9\u81ea\u52a8\u6536\u8d77\uff08\u80f6\u56ca\uff09", .icon = deskbox::PhIcon::SidebarSimple},
        {.id = 4, .text = L"\u9501\u5b9a\u4f4d\u7f6e\u4e0e\u5927\u5c0f", .icon = deskbox::PhIcon::LockSimple},
        deskbox::MenuEntry::sep(),
        {.id = 10, .text = L"\u70b9\u7f00\u8272\uff1a\u9ed8\u8ba4\u4e3b\u9898\u8272", .checked = true, .swatchArgb = 0xFFE86F51u},
        {.id = 11, .text = L"\u70b9\u7f00\u8272\uff1a\u6696\u7ea2", .swatchArgb = 0xFFC84B31u},
        {.id = 12, .text = L"\u70b9\u7f00\u8272\uff1a\u6674\u84dd", .swatchArgb = 0xFF2B6CB0u},
        {.id = 13, .text = L"\u70b9\u7f00\u8272\uff1a\u7fe0\u7eff", .swatchArgb = 0xFF2F855Au},
        {.id = 14, .text = L"\u70b9\u7f00\u8272\uff1a\u7425\u73c0", .swatchArgb = 0xFFB7791Fu},
        {.id = 15, .text = L"\u70b9\u7f00\u8272\uff1a\u7d2b\u7f57\u5170", .swatchArgb = 0xFF6B46C1u},
    };
    {
        deskbox::Surface ms;
        const deskbox::Look brandDark = deskbox::lookOf(Json::Object {{"uiStyle", "brand"}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}}, "dark", "zh", 92);
        ok &= deskbox::renderThemedMenuPreview(ms, brandDark, 144, menuSample, 0)
            && deskbox::BoxRenderer::saveSurfacePng(ms, outDir / L"menu-brand-dark-150.png");
    }
    {
        deskbox::Surface ms;
        const deskbox::Look brandDark = deskbox::lookOf(Json::Object {{"uiStyle", "brand"}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}}, "dark", "zh", 92);
        ok &= deskbox::renderThemedMenuPreview(ms, brandDark, 144, swatchSubmenuSample, 8)
            && deskbox::BoxRenderer::saveSurfacePng(ms, outDir / L"menu-submenu-150.png");
    }
    {
        deskbox::Surface ms;
        const deskbox::Look fluentLight = deskbox::lookOf(Json::Object {{"uiStyle", "fluent"}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}}, "light", "zh", 92);
        ok &= deskbox::renderThemedMenuPreview(ms, fluentLight, 144, menuSample, 6)
            && deskbox::BoxRenderer::saveSurfacePng(ms, outDir / L"menu-fluent-light-150.png");
    }
    {
        deskbox::Surface ts;
        const deskbox::Look brandDark = deskbox::lookOf(Json::Object {{"uiStyle", "brand"}, {"corners", "round"}, {"resolvedUiFont", "Alibaba PuHuiTi 3.0"}}, "dark", "zh", 92);
        ok &= deskbox::renderThemedTooltip(ts, brandDark, 144,
                  L"Calip-0.1.8-windows-x64-portable.exe", L"18.4 MB \u00b7 \u4eca\u5929 11:05")
            && deskbox::BoxRenderer::saveSurfacePng(ts, outDir / L"tooltip-brand-dark-150.png");
    }
    for (const bool dark : {true, false}) {
        const auto icons = deskbox::ensureDesktopMenuIcons(outDir / L"menu-icons", dark);
        for (const auto& p : icons)
            ok &= !p.empty();
    }

    return ok ? 0 : 1;
}

class DeskBoxPlugin : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.deskbox"; }

    void initialized() override
    {
        wsplugin::trimWhenIdle();
        if (!loadState()) {
            notifyUser(zh("无法读取 layout.json。请检查文件占用和备份，再重新启用桌面盒子。", "Cannot read layout.json. Check file locks and backups, then re-enable Desktop Boxes."));
            return;
        }
        applySettingsAndHotkeys();

        deskbox::HostCallbacks cbs;
        cbs.onOpenPath = [this](const std::wstring& path, deskbox::PathAction action) {
            enqueue({{}, [this, path, action] { openPath(path, action); }});
        };
        cbs.onPreview = [this](HWND owner, const std::wstring& path) {
            enqueue({{}, [this, owner, path] { preview(owner, path); }});
        };
        cbs.onLayoutChanged = [this](const deskbox::LayoutState& next) {
            {
                const std::lock_guard lock(m_mutex);
                if (m_layout.nativeDesktop != next.nativeDesktop || m_layout.storageParent != next.storageParent)
                    return; // An older drag/save must not undo a mode or location switch.
                m_layout = next;
            }
            saveState();
        };
        cbs.onEditNote = [this](const std::string& boxId, const std::string& tabId) {
            openNoteWindow(boxId, tabId);
        };
        cbs.onOpenManager = [this](const std::string&) {
            openManager("boxes");
        };
        cbs.onAddNewBox = [this]() {
            openManagerWithPanel("boxes", "add_folder");
        };
        cbs.onPreviewOrganize = [this]() {
            previewOrganizeInManager();
        };
        cbs.onOpenWelcome = [this]() {
            openWelcomeWindow();
        };
        cbs.onAutoCategorizeDesktop = [this]() {
            autoCategorizeDesktop(false);
        };
        cbs.onUndoOrganize = [this]() {
            const std::string msg = runUndoFromCommand();
            notifyUser(msg);
        };
        cbs.onRemoveBox = [this](const std::string& boxId) {
            bool removed = false;
            {
                const std::lock_guard lock(m_mutex);
                const std::size_t before = m_layout.boxes.size();
                std::erase_if(m_layout.boxes, [&](const deskbox::Box& b) { return b.id == boxId; });
                removed = m_layout.boxes.size() != before;
            }
            if (removed) {
                saveState();
                syncHostLayout();
                notifyUser(zh("已移除盒子（磁盘上的原文件保持不动）", "Box removed (your files on disk are untouched)"));
            }
        };
        cbs.onToggleDesktopIcons = [this](bool hide) {
            if (nativeDesktop() || winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") == "1")
                return;
            const bool ok = deskbox::setDesktopIconsVisible(!hide);
            {
                const std::lock_guard lock(m_mutex);
                m_layout.hideDesktopIcons = !deskbox::desktopIconsVisible();
                m_layout.nativeDesktopOfferShown = true;
            }
            saveState();
            syncHostLayout();
            if (!ok) {
                log("warning", "setDesktopIconsVisible failed (hide=" + std::to_string(hide) + ")");
                notifyUser(zh("未能切换系统桌面图标显示状态，可在桌面空白处右键 › 查看 › 显示桌面图标 手动切换",
                    "Could not toggle native desktop icons; right-click desktop › View › Show desktop icons instead"));
            }
        };
        cbs.onToggleDoubleClickHide = [this](bool enabled) {
            {
                const std::lock_guard lock(m_mutex);
                m_hostSettings.doubleClickHide = enabled;
            }
            updateSettings(Json::Object {{"doubleClickHide", enabled}});
            notifyUser(enabled
                    ? zh("已开启双击桌面空白处隐藏全部（若与 Win顺 桌面文件夹菜单冲突，可在设置里将其改为中键或关闭）",
                          "Double-click blank desktop to hide all enabled (switch WinShun folder menu to middle-click if it conflicts)")
                    : zh("已关闭双击桌面空白处隐藏全部", "Double-click blank desktop to hide all disabled"));
        };
        cbs.onToggleDesktopContextMenu = [this](bool enabled) {
            {
                const std::lock_guard lock(m_mutex);
                m_hostSettings.desktopContextMenu = enabled;
            }
            syncDesktopContextMenu(enabled);
            updateSettings(Json::Object {{"desktopContextMenu", enabled}});
            notifyUser(enabled
                    ? zh("已添加到桌面右键菜单（Win11 见「显示更多选项」或 Shift+右键）",
                          "Added to desktop right-click menu (Win11: Show More Options / Shift+right-click)")
                    : zh("已从桌面右键菜单移除（注册表已清理干净）",
                          "Removed from desktop right-click menu"));
        };
        cbs.onExternalCommand = [this](const std::string& cmd) {
            if (cmd == "auto-categorize")
                autoCategorizeDesktop(false);
            else if (cmd == "toggle" && m_host)
                m_host->toggleHidden();
            else if (cmd == "peek" && m_host)
                m_host->togglePeek();
            else if (cmd == "privacy" && m_host)
                m_host->togglePrivacy();
            else if (cmd == "manage")
                openManager("boxes");
        };
        cbs.renameFile = [this](const std::wstring& path, const std::wstring& name, deskbox::Lang lang) {
            return renameFile(path, name, lang);
        };
        cbs.onRequestRenameFile = [this](const std::string& fullPathUtf8, const std::string& currentLeafUtf8) {
            openRenameWindow("file", fullPathUtf8, {}, {}, currentLeafUtf8);
        };
        cbs.onRequestRenameTab = [this](const std::string& boxId, const std::string& tabId, const std::string& currentTitle) {
            openRenameWindow("tab", {}, boxId, tabId, currentTitle);
        };
        cbs.hasUndoHistory = [this]() {
            return !deskbox::loadUndoHistory(dataPath()).empty();
        };
        cbs.onRequestSmartRefresh = [this](const std::string&, const std::string&) {
            triggerSmartRefresh();
        };
        cbs.onPersistAppearance = [this](int opacityPct, int blurPct) {
            updateSettings(Json::Object {{"boxOpacity", opacityPct}, {"boxBlur", blurPct}});
        };
        cbs.onNotify = [this](const std::string& text) {
            notifyUser(text);
        };
        cbs.onLog = [this](const std::string& level, const std::string& text) {
            log(level, text);
        };

        bool dblClickHideNow = true;
        bool needOnboarding = false;
        bool offerNative = false;
        {
            const std::lock_guard lock(m_mutex);
            dblClickHideNow = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
            needOnboarding = !m_layout.onboardingShown;
            // Offer migration once. Changing a category from a desktop filter
            // to a real folder changes what it displays, even without a move.
            offerNative = !needOnboarding && m_layout.hideDesktopIcons && !m_layout.nativeDesktopOfferShown
                && !m_layout.hidden && !m_layout.privacyMode && hasHostUi();
            if (offerNative)
                m_layout.nativeDesktopOfferShown = true;
            // BoxHost later writes a complete snapshot (drag, toggle, sort).
            // Give it the same first-run state that we persist.
            m_layout.onboardingShown = true;
        }
        const deskbox::ConflictReport conflicts = deskbox::detectDesktopConflicts(dblClickHideNow, chinese());
        const bool headlessTest = (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") == "1");

        // On first run, if another desktop organizer is already running, do NOT fight it
        // by hiding native desktop icons — keep icons visible and let the user decide in the welcome card.
        if (needOnboarding && !conflicts.thirdPartyApps.empty()) {
            const std::lock_guard lock(m_mutex);
            m_layout.hideDesktopIcons = false;
        }

        m_host = std::make_unique<deskbox::BoxHost>(dataPath(), std::move(cbs));
        deskbox::LayoutState layoutCopy;
        deskbox::Look lookCopy;
        deskbox::HostSettings settingsCopy;
        {
            const std::lock_guard lock(m_mutex);
            layoutCopy = m_layout;
            lookCopy = currentLookLocked();
            settingsCopy = m_hostSettings;
        }
        m_host->start(layoutCopy, lookCopy, settingsCopy);
        if (layoutCopy.hideDesktopIcons && !headlessTest)
            deskbox::setDesktopIconsVisible(false);
        if (!headlessTest)
            syncDesktopContextMenu(settingsCopy.desktopContextMenu);

        if (!headlessTest) {
            if (needOnboarding) {
                saveState();
                openWelcomeWindow(&conflicts);
            } else if (offerNative) {
                saveState();
                openManager("backups");
            } else if (!conflicts.thirdPartyApps.empty()) {
                std::string names;
                for (std::size_t i = 0; i < conflicts.thirdPartyApps.size(); ++i) {
                    if (i) names += chinese() ? "、" : ", ";
                    names += conflicts.thirdPartyApps[i];
                }
                log("warning", "detected running desktop organizer conflict: " + names);
                notifyUser(zh("检测到其他桌面整理软件正在运行（" + names + "），容易冲突，建议退出对方或只保留一款",
                    "Another desktop organizer is running (" + names + "). Quit one to avoid conflicts."));
            }
        }

        m_stopping = false;
        m_smartThread = std::thread([this] { smartRefreshLoop(); });
        triggerSmartRefresh();
    }

    void settingsChanged(const Json&) override
    {
        const SettingsDelta delta = applySettingsAndHotkeys(false);
        if (m_host) {
            if (delta.onlyAppearanceChanged()) {
                int op = 72, bl = 60;
                {
                    const std::lock_guard lock(m_mutex);
                    op = m_hostSettings.boxOpacityPct;
                    bl = m_hostSettings.boxBlurPct;
                }
                m_host->applyAppearanceValues(op, bl, false);
            } else if (delta.anyHostChanged()) {
                deskbox::Look l;
                deskbox::HostSettings s;
                {
                    const std::lock_guard lock(m_mutex);
                    l = currentLookLocked();
                    s = m_hostSettings;
                }
                m_host->applySettings(s);
                m_host->applyLook(l);
                if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1")
                    syncDesktopContextMenu(s.desktopContextMenu);
            }
        }
        if (delta.smartChanged)
            triggerSmartRefresh();
    }

    void appearanceChanged() override
    {
        bool ctxMenu = true;
        if (m_host) {
            deskbox::Look l;
            {
                const std::lock_guard lock(m_mutex);
                l = currentLookLocked();
                ctxMenu = m_hostSettings.desktopContextMenu;
            }
            m_host->applyLook(l);
        }
        if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1")
            syncDesktopContextMenu(ctxMenu);
    }

    void hotkey(const std::string& key) override
    {
        std::string peekKey, privKey, toggleKey;
        {
            const std::lock_guard lock(m_mutex);
            peekKey = m_peekKey;
            privKey = m_privacyKey;
            toggleKey = m_toggleKey;
        }
        if (!key.empty() && key == peekKey && m_host) {
            m_host->togglePeek();
        } else if (!key.empty() && key == privKey && m_host) {
            m_host->togglePrivacy();
            notifyUser(isPrivacyOn() ? zh("已开启桌面盒子隐私遮蔽", "Privacy shield enabled")
                                     : zh("已关闭桌面盒子隐私遮蔽", "Privacy shield disabled"));
        } else if (!key.empty() && key == toggleKey && m_host) {
            m_host->toggleHidden();
        }
    }

    Json trayMenu() override
    {
        bool hidden = false;
        bool privacy = false;
        bool hasUndo = false;
        std::string peekKey, privKey;
        {
            const std::lock_guard lock(m_mutex);
            hidden = m_layout.hidden;
            privacy = m_layout.privacyMode;
            peekKey = m_peekKey;
            privKey = m_privacyKey;
        }
        hasUndo = !deskbox::loadUndoHistory(dataPath()).empty();

        auto label = [](const std::string& text, const std::string& hk) {
            return hk.empty() ? text : text + "\t" + hk;
        };

        Json::Array items;
        items.push_back(Json::Object {{"id", "peek"}, {"title", label(zh("速览桌面盒子", "Peek Desktop Boxes"), peekKey)}});
        items.push_back(Json::Object {{"id", "toggle"}, {"title", hidden ? zh("显示全部盒子", "Show All Boxes") : zh("隐藏全部盒子", "Hide All Boxes")}});
        items.push_back(Json::Object {{"id", "privacy"}, {"title", label(zh("隐私遮蔽模式", "Privacy Shield"), privKey)}, {"checked", privacy}});
        items.push_back(Json::Object {});
        items.push_back(Json::Object {{"id", "auto_categorize"}, {"title", nativeDesktop() ? zh("预览按类型收纳…", "Preview Category Moves…") : zh("按类型收纳…", "Organize by Category…")}});
        items.push_back(Json::Object {{"id", "organize"}, {"title", zh("整理桌面文件（预览移动）…", "Organize Desktop Files (Preview)…")}});
        items.push_back(Json::Object {{"id", "undo"}, {"title", zh("撤销上次整理", "Undo Last Organize")}, {"enabled", hasUndo}});
        items.push_back(Json::Object {});
        items.push_back(Json::Object {{"id", "recycle_bin"}, {"title", zh("打开回收站", "Open Recycle Bin")}});
        items.push_back(Json::Object {{"id", "welcome"}, {"title", zh("上手提示与冲突检测…", "Quick Tips & Conflict Check…")}});
        items.push_back(Json::Object {{"id", "manage"}, {"title", zh("管理桌面盒子…", "Manage Desktop Boxes…")}});
        return Json(std::move(items));
    }

    void menu(const std::string& id) override
    {
        if (id == "peek" && m_host) {
            m_host->togglePeek();
        } else if (id == "toggle" && m_host) {
            m_host->toggleHidden();
        } else if (id == "privacy" && m_host) {
            m_host->togglePrivacy();
        } else if (id == "auto_categorize") {
            autoCategorizeDesktop(false);
        } else if (id == "organize") {
            previewOrganizeInManager();
        } else if (id == "undo") {
            notifyUser(runUndoFromCommand());
        } else if (id == "recycle_bin") {
            deskbox::shellOpenRecycleBin();
        } else if (id == "welcome") {
            openWelcomeWindow();
        } else if (id == "manage") {
            openManager("boxes");
        }
    }

    void showSettings() override
    {
        openManager("boxes");
    }

    Items query(const Query& q) override
    {
        wsplugin::Working working;
        const std::string text = winshun::trim(q.text);
        const std::wstring wFilter = winshun::wide(text);
        const bool fromCommand = q.source == "command";

        deskbox::LayoutState layout;
        {
            const std::lock_guard lock(m_mutex);
            layout = m_layout;
        }

        Items items;
        auto addCmd = [&](const std::string& id, const std::string& title, const std::string& sub, const char* icon, bool fav = true) {
            if (!wFilter.empty() && !deskbox::matchesQuery(winshun::wide(title + " " + sub), wFilter))
                return;
            Item row(id, title, sub);
            row.withIcon(icon);
            if (fav && !fromCommand)
                row.favoritable();
            items.push_back(std::move(row));
        };

        // Quick-add folder box when user typed an existing local folder path.
        if (!text.empty() && !fromCommand) {
            const std::string resolved = deskbox::resolveKnownPath(text);
            const std::filesystem::path p = winshun::fsPath(resolved);
            std::error_code ec;
            if (std::filesystem::is_directory(p, ec)) {
                Item quick("quick-folder", zh("映射为桌面盒子：", "Map as Desktop Box: ") + folderLeafName(resolved, chinese()), resolved);
                quick.withIcon(kIconFolder).withData(Json::Object {{"path", resolved}});
                items.push_back(std::move(quick));
            }
        }

        // Core instant actions.
        addCmd("peek", zh("速览桌面盒子（置顶浮出）", "Peek Desktop Boxes (Bring to Front)"),
            zh("把盒子浮到最前以便拖放或查找，按 Esc 退回桌面", "Float boxes above all windows; press Esc to dismiss"), kIconPeek);
        addCmd("toggle", layout.hidden ? zh("显示全部桌面盒子", "Show All Desktop Boxes") : zh("隐藏全部桌面盒子", "Hide All Desktop Boxes"),
            std::to_string(layout.boxes.size()) + zh(" 个盒子", " boxes"), kIconMain);
        addCmd("privacy", layout.privacyMode ? zh("关闭隐私遮蔽模式", "Turn Off Privacy Shield") : zh("开启隐私遮蔽模式", "Turn On Privacy Shield"),
            zh("投屏/录屏时隐藏所有盒子里的文件名和缩略图", "Hide filenames and thumbnails across every box"), kIconPrivacy);
        if (layout.nativeDesktop)
            addCmd("auto-categorize", zh("预览按类型收纳", "Preview Category Moves"),
                zh("确认后移动到 ", "Review moves to ") + winshun::utf8(deskbox::storageRoot(layout.storageParent, winshun::fsPath(deskbox::resolveKnownPath("%DESKTOP%"))).wstring()), kIconOrganize);
        else
            addCmd("auto-categorize", zh("按类型收纳…", "Organize by Category…"),
                zh("先切换到原生桌面，再预览要移动的文件", "Switch to the Windows desktop before reviewing moves"), kIconOrganize);
        addCmd("organize", zh("整理桌面文件（预览移动）", "Organize Desktop Files (Preview Move)"),
            zh("按规则把桌面散落文件移入真实子目录，支持事务级一键撤销", "Move desktop files into real subfolders by rule with one-click Undo"), kIconOrganize);

        const auto undos = deskbox::loadUndoHistory(dataPath());
        if (!undos.empty()) {
            addCmd("undo", zh("撤销上次自动整理", "Undo Last Auto-Organize"),
                zh("还原上次移动的 ", "Restore ") + std::to_string(undos.back().moves.size()) + zh(" 个文件", " moved files"), kIconUndo, false);
        }
        addCmd("recycle_bin", zh("打开回收站", "Open Recycle Bin"),
            zh("隐藏原生桌面图标后也能一键直达回收站", "Open Windows Recycle Bin directly"), kIconTrash, false);
        addCmd("welcome", zh("上手提示与冲突检测…", "Quick Tips & Conflict Check…"),
            zh("查看快捷操作指南，并检测酷呆/Fences/腾讯桌面等其他桌面整理软件冲突", "View quick tips and check for conflicts with other desktop organizers"), kIconInfo, false);
        addCmd("manage", zh("管理桌面盒子与规则…", "Manage Desktop Boxes & Rules…"),
            zh("新建文件夹/智能/随手记盒子、编辑归类规则与布局备份", "Create Folder/Smart/Note boxes, rules, and layout backups"), kIconMain);

        // Existing boxes (searchable by Chinese / Pinyin / English).
        for (const deskbox::Box& b : layout.boxes) {
            const deskbox::Tab* t = b.currentTab();
            if (!t) continue;
            std::string sub;
            const char* icon = kIconFolder;
            if (t->kind == deskbox::BoxKind::Folder) {
                sub = zh("文件夹盒子 · ", "Folder Box · ") + deskbox::resolveTabPath(*t, layout.storageParent);
                icon = kIconFolder;
            } else if (t->kind == deskbox::BoxKind::Smart) {
                sub = zh("智能盒子 · ", "Smart Box · ") + (t->smartQuery.empty() ? zh("最近文件", "Recent files") : t->smartQuery);
                icon = kIconSmart;
            } else {
                sub = zh("随手记盒子", "Quick Note Box");
                icon = kIconNote;
            }
            if (!wFilter.empty() && !deskbox::matchesQuery(winshun::wide(t->title + " " + sub), wFilter))
                continue;
            Item row("box:" + b.id, t->title, sub);
            row.withIcon(icon).withData(Json::Object {{"boxId", b.id}, {"folder", t->folderPath}});
            if (t->kind == deskbox::BoxKind::Folder && !t->folderPath.empty()) {
                row.withActions({
                    {"peek", zh("速览此盒子", "Peek this box"), "Enter"},
                    {"open", zh("在资源管理器中打开", "Open in Explorer"), "Ctrl+Enter"},
                });
            }
            items.push_back(std::move(row));
        }

        if (items.empty()) {
            Item empty("none", zh("没有匹配的盒子或操作", "No matching box or action"), zh("按 Enter 打开管理窗口", "Enter to open Manager"));
            empty.withIcon(kIconMain);
            items.push_back(std::move(empty));
        }
        return items;
    }

    Effects action(const ActionRequest& a) override
    {
        wsplugin::Working working;
        // File right-click trigger: map selected folder(s) directly into Desktop Boxes!
        if (a.trigger == "files") {
            int added = 0;
            for (const std::string& f : a.files) {
                std::error_code ec;
                if (std::filesystem::is_directory(winshun::fsPath(f), ec)) {
                    addFolderBox(folderLeafName(f, chinese()), f);
                    ++added;
                }
            }
            if (added > 0) {
                return {effect::notify(zh("已映射 " + std::to_string(added) + " 个文件夹为桌面盒子",
                            "Mapped " + std::to_string(added) + " folder(s) as Desktop Boxes")),
                    effect::hide()};
            }
            return {effect::notify(zh("请选择文件夹来创建桌面盒子", "Choose a folder to map as a Desktop Box")), effect::hide()};
        }

        const std::string id = a.item["id"].toString();
        if (id == "peek") {
            if (m_host) m_host->togglePeek();
            return {effect::hide()};
        }
        if (id == "toggle") {
            if (m_host) m_host->toggleHidden();
            return {effect::hide()};
        }
        if (id == "privacy") {
            if (m_host) m_host->togglePrivacy();
            return {effect::notify(isPrivacyOn() ? zh("已开启隐私遮蔽模式", "Privacy shield enabled")
                                                 : zh("已关闭隐私遮蔽模式", "Privacy shield disabled")),
                effect::hide()};
        }
        if (id == "auto-categorize") {
            autoCategorizeDesktop(false);
            return {effect::hide()};
        }
        if (id == "organize") {
            previewOrganizeInManager();
            return {effect::hide()};
        }
        if (id == "undo") {
            const std::string msg = runUndoFromCommand();
            return {effect::notify(msg), effect::hide()};
        }
        if (id == "recycle_bin") {
            deskbox::shellOpenRecycleBin();
            return {effect::hide()};
        }
        if (id == "welcome") {
            openWelcomeWindow();
            return {effect::hide()};
        }
        if (id == "manage" || id == "none") {
            openManager("boxes");
            return {effect::hide()};
        }
        if (id == "quick-folder") {
            const std::string path = a.item["data"]["path"].toString();
            if (!path.empty()) {
                addFolderBox(folderLeafName(path, chinese()), path);
                return {effect::notify(zh("已创建桌面盒子：", "Created Desktop Box: ") + folderLeafName(path, chinese())), effect::hide()};
            }
        }
        if (id.starts_with("box:")) {
            const std::string boxId = a.item["data"]["boxId"].toString();
            const std::string folder = a.item["data"]["folder"].toString();
            if (a.action == "open" && !folder.empty()) {
                const deskbox::Tab tab {.folderPath = folder};
                std::string parent;
                {
                    const std::lock_guard lock(m_mutex);
                    parent = m_layout.storageParent;
                }
                const auto path = deskbox::resolveTabPath(tab, parent);
                if (!deskbox::storageCategory(tab).empty()
                    && !deskbox::safeStorageDirectory(winshun::fsPath(path), true, parent)) {
                    log("warning", "deskbox stage=open_category error=storage_unavailable");
                    return {effect::notify(zh("请检查收纳位置、文件夹权限和目录链接。", "Check the storage location, permissions and folder links."))};
                }
                if (m_host)
                    m_host->refreshAllFolders();
                return {effect::openPath(path), effect::hide()};
            }
            if (m_host)
                m_host->setPeek(true, boxId);
            return {effect::hide()};
        }
        return {effect::hide()};
    }

    void uiEvent(const Json& ev) override
    {
        wsplugin::Working working;
        const std::string winId = ev["windowId"].toString();
        const std::string type = ev["type"].toString();
        const std::string id = ev["id"].toString();
        const Json& values = ev["values"];

        if (winId == "note") {
            if (type == "click" || type == "shortcut") {
                if (id == "save_note")
                    saveNoteFromUi(values["note_content"].toString());
            }
            return;
        }
        if (winId == "rename") {
            if ((type == "click" && id == "confirm_rename") || (type == "submit" && id == "rename_value")) {
                applyRenameFromUi(values["rename_value"].toString());
            }
            return;
        }
        if (winId == "welcome") {
            if (type == "click") {
                if (id == "welcome_takeover") {
                    bool dbl = true;
                    {
                        const std::lock_guard lock(m_mutex);
                        dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
                    }
                    const deskbox::ConflictReport c = deskbox::detectDesktopConflicts(dbl, chinese());
                    if (!c.thirdPartyApps.empty()) {
                        std::string names;
                        for (std::size_t i = 0; i < c.thirdPartyApps.size(); ++i) {
                            if (i) names += chinese() ? "、" : ", ";
                            names += c.thirdPartyApps[i];
                        }
                        updateUi(Json::Object {{"id", "welcome"}, {"notice", Json::Object {
                            {"text", zh("仍检测到 " + names + " 正在运行，请先退出它再点一次",
                                        names + " is still running — quit it first, then try again")},
                            {"tone", "warn"},
                            {"durationMs", 4000},
                        }}});
                    } else {
                        closeUi("welcome");
                    }
                } else if (id == "welcome_disable_dblclick") {
                    deskbox::HostSettings copy;
                    {
                        const std::lock_guard lock(m_mutex);
                        m_hostSettings.doubleClickHide = false;
                        copy = m_hostSettings;
                    }
                    updateSettings(Json::Object {{"doubleClickHide", false}});
                    if (m_host)
                        m_host->applySettings(copy);
                    const deskbox::ConflictReport c = deskbox::detectDesktopConflicts(false, chinese());
                    updateUi(deskbox::buildWelcomeWindow(c, false, deskbox::langOf(locale()), nativeDesktop()));
                } else if (id == "welcome_open_manager") {
                    closeUi("welcome");
                    openManager("boxes");
                }
            }
            return;
        }

        if (type == "close") {
            const std::lock_guard lock(m_mutex);
            m_ui.lastPlan = {};
            m_ui.panel = "none";
            m_ui.clearDrafts();
            return;
        }

        if (type == "tab" && id == "main_tabs") {
            {
                const std::lock_guard lock(m_mutex);
                m_ui.activeTab = ev["value"].toString();
                m_ui.panel = "none";
                m_ui.clearDrafts();
                m_ui.noticeText.clear();
            }
            refreshManagerUi();
            return;
        }

        if (type == "change") {
            if (id == "box_opacity" || id == "box_blur") {
                int op = 72, bl = 60;
                {
                    const std::lock_guard lock(m_mutex);
                    if (id == "box_opacity")
                        m_hostSettings.boxOpacityPct = static_cast<int>(std::clamp(ev["value"].toInt(72), 0ll, 100ll));
                    else
                        m_hostSettings.boxBlurPct = static_cast<int>(std::clamp(ev["value"].toInt(60), 0ll, 100ll));
                    op = m_hostSettings.boxOpacityPct;
                    bl = m_hostSettings.boxBlurPct;
                    m_ui.boxOpacityPct = op;
                    m_ui.boxBlurPct = bl;
                }
                if (m_host)
                    m_host->applyAppearanceValues(op, bl, true);
                return;
            }
            if (id == "edge_expand_delay" || id == "edge_collapse_delay") {
                deskbox::HostSettings copy;
                {
                    const std::lock_guard lock(m_mutex);
                    if (id == "edge_expand_delay")
                        m_hostSettings.edgeExpandDelayMs = static_cast<int>(std::clamp(ev["value"].toInt(0), 0ll, 2000ll));
                    else
                        m_hostSettings.edgeCollapseDelayMs = static_cast<int>(std::clamp(ev["value"].toInt(350), 0ll, 3000ll));
                    m_ui.edgeExpandDelayMs = m_hostSettings.edgeExpandDelayMs;
                    m_ui.edgeCollapseDelayMs = m_hostSettings.edgeCollapseDelayMs;
                    copy = m_hostSettings;
                }
                if (m_host)
                    m_host->applySettings(copy);
                updateSettings(Json::Object {
                    {"edgeExpandDelayMs", copy.edgeExpandDelayMs},
                    {"edgeCollapseDelayMs", copy.edgeCollapseDelayMs},
                });
                return;
            }
            if (id == "global_privacy" || id == "external_folders") {
                const bool on = ev["value"].toBool();
                {
                    const std::lock_guard lock(m_mutex);
                    if (id == "global_privacy")
                        m_layout.privacyMode = on;
                    else
                        m_layout.externalFolders = on;
                }
                saveState();
                syncHostLayout();
                return;
            }
        }

        if (type == "itemAction" || type == "activate") {
            const std::string itemId = ev["item"]["id"].toString();
            const std::string act = ev["action"].toString();
            if (id == "boxes_list") {
                if (act == "peek_box" || type == "activate") {
                    if (m_host) m_host->setPeek(true, itemId);
                } else if (act == "toggle_box_privacy") {
                    {
                        const std::lock_guard lock(m_mutex);
                        if (auto it = std::ranges::find(m_layout.boxes, itemId, &deskbox::Box::id); it != m_layout.boxes.end())
                            it->privacy = !it->privacy;
                    }
                    saveState();
                    syncHostLayout();
                    refreshManagerUi();
                } else if (act == "delete_box") {
                    {
                        const std::lock_guard lock(m_mutex);
                        std::erase_if(m_layout.boxes, [&](const deskbox::Box& b) { return b.id == itemId; });
                        m_ui.noticeTone = "ok";
                        m_ui.noticeText = zh("已移除盒子（磁盘上的原文件保持不动）", "Box removed (your files on disk are untouched)");
                    }
                    saveState();
                    syncHostLayout();
                    refreshManagerUi();
                }
            } else if (id == "rules_list") {
                if (act == "toggle_rule" || type == "activate") {
                    {
                        const std::lock_guard lock(m_mutex);
                        if (auto it = std::ranges::find(m_layout.rules, itemId, &deskbox::OrganizeRule::id); it != m_layout.rules.end())
                            it->enabled = !it->enabled;
                    }
                    saveState();
                    refreshManagerUi();
                } else if (act == "delete_rule") {
                    {
                        const std::lock_guard lock(m_mutex);
                        std::erase_if(m_layout.rules, [&](const deskbox::OrganizeRule& r) { return r.id == itemId; });
                    }
                    saveState();
                    refreshManagerUi();
                }
            } else if (id == "backups_list") {
                const auto backups = deskbox::listLayoutBackups(dataPath());
                const auto it = std::ranges::find(backups, itemId, &deskbox::BackupInfo::name);
                if (it == backups.end()) {
                    setNotice("warn", deskbox::tr(deskbox::langOf(locale()), "备份已更改，请重新选择。", "備份已變更，請重新選擇。", "Backups changed. Select one again."));
                } else if (type == "itemAction" && act == "delete_backup") {
                    {
                        const std::lock_guard lock(m_mutex);
                        m_ui.pendingDeletion = *it;
                    }
                    setUiPanel("backups", "delete_backup");
                } else if (type == "activate" || act == "restore_backup") {
                    if (auto loaded = deskbox::loadLayoutFile(it->path))
                        replaceLayout(std::move(*loaded), zh("已恢复布局。文件位置未变。", "Layout restored. No files moved."));
                }
            }
            return;
        }

        if (type != "click" && type != "submit")
            return;

        if (id == "recheck_conflicts") {
            bool dbl = true;
            {
                const std::lock_guard lock(m_mutex);
                dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
            }
            const deskbox::ConflictReport c = deskbox::detectDesktopConflicts(dbl, chinese());
            setNotice(c.any() ? "warn" : "ok",
                c.any() ? zh("仍存在冲突，请先退出上方列出的软件", "Conflict still detected — please quit the listed app first")
                        : zh("未检测到桌面整理冲突", "No desktop organizer conflicts detected"));
        } else if (id == "disable_dblclick_hide") {
            deskbox::HostSettings copy;
            {
                const std::lock_guard lock(m_mutex);
                m_hostSettings.doubleClickHide = false;
                copy = m_hostSettings;
            }
            updateSettings(Json::Object {{"doubleClickHide", false}});
            if (m_host)
                m_host->applySettings(copy);
            setNotice("ok", zh("已关闭本插件的双击桌面清屏", "Double-click desktop hide disabled"));
        } else if (id == "use_native_desktop") {
            deskbox::LayoutState next;
            {
                const std::lock_guard lock(m_mutex);
                if (m_layout.nativeDesktop)
                    return;
                next = m_layout;
            }
            deskbox::useNativeDesktop(next);
            replaceLayout(std::move(next), zh("已备份旧布局。文件仍在原处，点「预览收纳」查看移动清单。", "Layout backed up. Files stayed in place. Select Preview Moves to review them."));
        } else if (id == "auto_categorize") {
            autoCategorizeDesktop(true);
        } else if (id == "open_storage" && nativeDesktop()) {
            setUiPanel("boxes", "storage");
        } else if ((id == "save_storage" || id == "default_storage") && type == "click") {
            changeStorage(id == "default_storage", winshun::trim(values["storage_parent"].toString()));
        } else if (id == "open_add_folder") {
            setUiPanel("boxes", "add_folder");
        } else if (id == "open_add_smart") {
            setUiPanel("boxes", "add_smart");
        } else if (id == "open_add_note") {
            setUiPanel("boxes", "add_note");
        } else if (id == "open_add_rule") {
            setUiPanel("organize", "add_rule");
        } else if (id == "cancel_panel") {
            {
                const std::lock_guard lock(m_mutex);
                m_ui.panel = "none";
                m_ui.clearDrafts();
            }
            refreshManagerUi();
        } else if (id == "save_folder_box") {
            const std::string path = winshun::trim(values["folder_path"].toString());
            if (path.empty()) {
                {
                    const std::lock_guard lock(m_mutex);
                    m_ui.folderDraft = deskbox::FolderDraft {values["folder_title"].toString(), values["folder_path"].toString()};
                }
                setNotice("warn", zh("请先选择要映射的文件夹", "Please pick a folder first"));
                return;
            }
            std::string title = winshun::trim(values["folder_title"].toString());
            if (title.empty())
                title = folderLeafName(path, chinese());
            addFolderBox(title, path);
            {
                const std::lock_guard lock(m_mutex);
                m_ui.panel = "none";
                m_ui.folderDraft.reset();
                m_ui.noticeTone = "ok";
                m_ui.noticeText = zh("已创建文件夹盒子：", "Created folder box: ") + title;
            }
            refreshManagerUi();
        } else if (id == "save_smart_box") {
            std::string title = winshun::trim(values["smart_title"].toString());
            const std::string queryText = winshun::trim(values["smart_query"].toString());
            const std::string scope = values["smart_scope"].toString().empty() ? "recent" : values["smart_scope"].toString();
            const int days = static_cast<int>(std::clamp(values["smart_days"].toInt(7), 0ll, 365ll));
            if (title.empty())
                title = queryText.empty() ? zh("最近文件", "Recent Files") : queryText;
            addSmartBox(title, queryText, scope, days);
            {
                const std::lock_guard lock(m_mutex);
                m_ui.panel = "none";
                m_ui.noticeTone = "ok";
                m_ui.noticeText = zh("已创建智能盒子：", "Created smart box: ") + title;
            }
            refreshManagerUi();
        } else if (id == "save_note_box") {
            std::string title = winshun::trim(values["note_title"].toString());
            if (title.empty())
                title = zh("随手记", "Quick Note");
            addNoteBox(title);
            {
                const std::lock_guard lock(m_mutex);
                m_ui.panel = "none";
                m_ui.noticeTone = "ok";
                m_ui.noticeText = zh("已创建随手记盒子：", "Created note box: ") + title;
            }
            refreshManagerUi();
        } else if (id == "save_rule") {
            deskbox::OrganizeRule r;
            r.id = deskbox::makeId("r");
            r.name = winshun::trim(values["rule_name"].toString());
            r.sourceFolder = winshun::trim(values["rule_source"].toString());
            r.targetFolder = winshun::trim(values["rule_target"].toString());
            r.extensions = splitCommaList(values["rule_exts"].toString());
            r.namePattern = winshun::trim(values["rule_pattern"].toString());
            if (r.name.empty() || r.targetFolder.empty() || (r.extensions.empty() && r.namePattern.empty())) {
                {
                    const std::lock_guard lock(m_mutex);
                    m_ui.ruleDraft = deskbox::RuleDraft {
                        values["rule_name"].toString(),
                        values["rule_source"].toString(),
                        values["rule_target"].toString(),
                        values["rule_exts"].toString(),
                        values["rule_pattern"].toString(),
                    };
                }
                setNotice("warn", zh("请填写规则名称、目标文件夹，以及至少一个扩展名或文件名通配符",
                    "Enter a name, target folder, and at least one extension or filename pattern"));
                return;
            }
            {
                const std::lock_guard lock(m_mutex);
                m_layout.rules.push_back(std::move(r));
                m_ui.panel = "none";
                m_ui.ruleDraft.reset();
                m_ui.noticeTone = "ok";
                m_ui.noticeText = zh("已添加自动整理规则", "Organize rule added");
            }
            saveState();
            refreshManagerUi();
        } else if (id == "preview_organize") {
            previewOrganizeInManager();
        } else if (id == "execute_organize") {
            deskbox::OrganizePlan plan;
            {
                const std::lock_guard lock(m_mutex);
                if (m_transferring || m_ui.panel != "preview_organize" || m_ui.lastPlan.moves.empty())
                    return;
                plan = std::exchange(m_ui.lastPlan, {});
                m_ui.panel = "none";
            }
            if (plan.nativeDesktop && !plan.storageParent.empty()) {
                setNotice("info", deskbox::tr(deskbox::langOf(locale()), "正在收纳文件…", "正在收納檔案…", "Moving files…"));
                startStorageTask([this, plan = std::move(plan)] { finishOrganize(plan); });
            } else {
                finishOrganize(plan);
            }
        } else if (id == "undo_organize") {
            runUndoFromCommand(true);
        } else if (id == "recycle_backup" && type == "click") {
            std::optional<deskbox::BackupInfo> requested;
            {
                const std::lock_guard lock(m_mutex);
                if (m_ui.panel != "delete_backup" || m_ui.activeTab != "backups" || !m_ui.pendingDeletion)
                    return;
                m_ui.panel = "none";
                requested = std::exchange(m_ui.pendingDeletion, std::nullopt);
            }
            enqueue({{}, [this, snapshot = std::move(*requested)] {
                const auto backups = deskbox::listLayoutBackups(dataPath());
                if (std::ranges::find(backups, snapshot) == backups.end()) {
                    setNotice("warn", deskbox::tr(deskbox::langOf(locale()), "备份已更改，请重新选择。", "備份已變更，請重新選擇。", "Backups changed. Select one again."));
                    return;
                }
                const auto result = deskbox::recycleBackup(snapshot.path);
                if (SUCCEEDED(result)) {
                    setNotice("ok", deskbox::tr(deskbox::langOf(locale()), "备份已移到回收站。", "備份已移到資源回收筒。", "Backup moved to the Recycle Bin."));
                } else {
                    const auto code = std::to_string(static_cast<unsigned long>(result));
                    log("warning", "deskbox stage=recycle_backup hresult=" + code);
                    setNotice("error", zh("请检查文件占用、权限和回收站设置。若仍有问题，请导出 WinShun-diagnostics.zip。回收备份错误 " + code,
                        "Check file locks, permissions and Recycle Bin settings. If this persists, export WinShun-diagnostics.zip. Recycle error " + code));
                }
            }});
        } else if (id == "create_backup") {
            deskbox::LayoutState copy;
            {
                const std::lock_guard lock(m_mutex);
                copy = m_layout;
            }
            std::string err;
            if (deskbox::createLayoutBackup(dataPath(), copy, &err)) {
                setNotice("ok", zh("已保存当前布局快照", "Layout snapshot saved"));
            } else {
                setNotice("error", zh("备份失败：", "Backup failed: ") + err);
            }
        } else if (id == "reset_layout") {
            const auto work = deskbox::primaryWorkAreaLogical();
            auto next = nativeDesktop() ? deskbox::defaultLayout(work, chinese()) : deskbox::categorizedDesktopLayout(work, chinese());
            {
                const std::lock_guard lock(m_mutex);
                next.hideDesktopIcons = m_layout.hideDesktopIcons;
                next.rules = m_layout.rules;
            }
            replaceLayout(std::move(next), zh("已恢复默认布局，原布局已备份。", "Default layout restored. Previous layout backed up."));
        }
    }

    void shuttingDown() override
    {
        {
            const std::lock_guard smartLock(m_smartMutex);
            const std::lock_guard lock(m_mutex);
            m_stopping = true;
        }
        m_requestCv.notify_all();
        m_smartCv.notify_all();
        if (m_storageThread.joinable())
            m_storageThread.join();
        if (m_requestThread.joinable())
            m_requestThread.join();
        if (m_smartThread.joinable())
            m_smartThread.join();
        if (m_host) {
            m_host->stop();
            m_host.reset();
        }
        if (m_layoutBlocked)
            return;
        bool restoreIcons = false;
        {
            const std::lock_guard lock(m_mutex);
            restoreIcons = m_layout.hideDesktopIcons;
        }
        if (restoreIcons && winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1")
            deskbox::setDesktopIconsVisible(true);
        if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1")
            syncDesktopContextMenu(false);
    }

private:
    void syncDesktopContextMenu(bool enabled) const
    {
        wchar_t exeBuf[MAX_PATH * 2] {};
        if (::GetModuleFileNameW(nullptr, exeBuf, static_cast<DWORD>(std::size(exeBuf))) == 0)
            return;
        const std::wstring exePath(exeBuf);
        std::wstring iconSpec = exePath + L",0";
        if (const std::string appDir = winshun::env("WS_APP_DIR"); !appDir.empty()) {
            const std::filesystem::path winshunExe = winshun::fsPath(appDir) / L"WinShun.exe";
            std::error_code ec;
            if (std::filesystem::is_regular_file(winshunExe, ec))
                iconSpec = winshunExe.wstring() + L",0";
        }
        std::array<std::wstring, 5> subIcons {};
        if (enabled) {
            const bool darkMenu = deskbox::windowsExplorerMenuIsDark(theme() == "dark");
            subIcons = deskbox::ensureDesktopMenuIcons(dataPath() / L"menu-icons", darkMenu);
        }
        deskbox::applyDesktopContextMenu(enabled, exePath, iconSpec, chinese(), subIcons);
    }
    std::string zh(const std::string& cn, const std::string& en) const { return chinese() ? cn : en; }

    bool isPrivacyOn()
    {
        const std::lock_guard lock(m_mutex);
        return m_layout.privacyMode;
    }

    deskbox::Look currentLookLocked() const
    {
        return deskbox::lookOf(appearance(), theme(), locale(), m_hostSettings.boxOpacityPct, m_hostSettings.boxBlurPct);
    }

    bool nativeDesktop()
    {
        const std::lock_guard lock(m_mutex);
        return m_layout.nativeDesktop;
    }

    void changeStorage(bool useDesktop, const std::string& folder)
    {
        const auto lang = deskbox::langOf(locale());
        deskbox::LayoutState next;
        {
            const std::lock_guard lock(m_mutex);
            if (m_ui.panel != "storage" || m_ui.activeTab != "boxes" || !m_layout.nativeDesktop)
                return;
            next = m_layout;
            m_ui.storageDraft = folder;
        }
        const auto parent = useDesktop ? std::optional<std::string>("") : deskbox::chosenStorageParent(folder);
        if (!parent) {
            log("warning", "deskbox stage=storage_location error=invalid_parent");
            setNotice("warn", deskbox::tr(lang, "请选择已有的本地文件夹，避开目录链接和收纳子目录。",
                "請選取現有的本機資料夾，避開目錄連結及收納子目錄。",
                "Choose an existing local folder outside links and category subfolders."));
            return;
        }
        if (*parent == next.storageParent) {
            setUiPanel("boxes", "none");
            return;
        }
        next.storageParent = *parent;
        replaceLayout(std::move(next), deskbox::tr(lang, "已切换收纳位置，原文件没有移动。",
            "已切換收納位置，原檔案沒有移動。", "Storage changed. Existing files stayed in place."), true);
    }

    // Commit the backup and the new layout before changing either window layer.
    void replaceLayout(deskbox::LayoutState next, const std::string& notice, bool switchingStorage = false)
    {
        if (m_layoutBlocked)
            return;
        if (m_transferring) {
            setNotice("warn", zh("请等文件处理完再切换。", "Wait until the transfer finishes before switching."));
            return;
        }
        std::string err;
        bool before = false;
        next.onboardingShown = true;
        // A restored legacy backup is an explicit choice, not a new upgrade.
        next.nativeDesktopOfferShown = true;
        const bool after = next.hideDesktopIcons;
        {
            const std::lock_guard diskLock(m_layoutWrite);
            const std::lock_guard lock(m_mutex);
            before = m_layout.hideDesktopIcons;
            // Restoring box positions should not change how folders open.
            next.externalFolders = m_layout.externalFolders;
            // The collection is local to this machine, not a layout preference.
            if (!switchingStorage)
                next.storageParent = m_layout.storageParent;
            if (deskbox::createLayoutBackup(dataPath(), m_layout, &err)
                && deskbox::saveLayoutFile(dataPath() / L"layout.json", next, &err)) {
                if (!m_layout.nativeDesktop && next.nativeDesktop)
                    m_ui.activeTab = "boxes";
                m_layout = std::move(next);
                m_ui.panel = "none";
                m_ui.clearDrafts();
                m_ui.lastPlan = {};
                m_ui.noticeTone = "ok";
                m_ui.noticeText = notice;
            } else if (err.empty()) {
                err = "layout.json";
            }
        }
        if (!err.empty()) {
            log("warning", "layout switch: " + err);
            setNotice("error", zh("无法保存布局，请检查目录权限或磁盘空间。", "Cannot save layout. Check folder access and disk space."));
            return;
        }
        syncHostLayout();
        triggerSmartRefresh();
        if (before != after && winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1"
            && !deskbox::setDesktopIconsVisible(!after)) {
            log("warning", "layout switch: Explorer icon visibility");
            setNotice("warn", zh("请在桌面右键菜单的「查看」中检查「显示桌面图标」。", "Check View > Show desktop icons on the Windows desktop."));
            return;
        }
        refreshManagerUi();
    }

    bool loadState()
    {
        const std::filesystem::path file = dataPath() / L"layout.json";
        std::string err;
        auto loaded = deskbox::loadLayoutFile(file, &err);
        if (!loaded && !err.empty()) {
            log("warning", "layout.json: read or parse failure");
            m_layoutBlocked = true;
            return false;
        }
        const bool firstRun = !loaded;
        {
            const std::lock_guard lock(m_mutex);
            if (loaded) {
                m_layout = std::move(*loaded);
                // Earlier builds could write the first-run flag back to false.
                // An existing layout is not a new installation.
                m_layout.onboardingShown = true;
                if (m_layout.rules.empty())
                    m_layout.rules = deskbox::defaultOrganizeRules(chinese());
            } else {
                m_layout = deskbox::defaultLayout(deskbox::primaryWorkAreaLogical(), chinese());
            }
        }
        if (firstRun)
            saveState();
        return true;
    }

    void saveState()
    {
        if (m_layoutBlocked)
            return;
        const std::lock_guard diskLock(m_layoutWrite);
        deskbox::LayoutState copy;
        {
            const std::lock_guard lock(m_mutex);
            copy = m_layout;
        }
        std::string err;
        if (!deskbox::saveLayoutFile(dataPath() / L"layout.json", copy, &err))
            log("warning", "saveLayoutFile failed: " + err);
    }

    void syncHostLayout()
    {
        if (!m_host)
            return;
        deskbox::LayoutState copy;
        {
            const std::lock_guard lock(m_mutex);
            copy = m_layout;
        }
        m_host->applyLayout(copy);
    }

    struct SettingsDelta {
        bool appearanceChanged = false;
        bool behaviorChanged = false;
        bool hotkeysChanged = false;
        bool smartChanged = false;
        bool onlyAppearanceChanged() const noexcept { return appearanceChanged && !behaviorChanged && !hotkeysChanged && !smartChanged; }
        bool anyHostChanged() const noexcept { return appearanceChanged || behaviorChanged; }
    };

    SettingsDelta applySettingsAndHotkeys(bool initial = true)
    {
        const Json& s = settings();
        SettingsDelta delta;
        std::vector<std::string> keys;
        {
            const std::lock_guard lock(m_mutex);
            const bool nextSnap = !s["snapToGrid"].isBool() || s["snapToGrid"].toBool();
            const bool nextExt = s["showExtensions"].toBool(false);
            const bool nextList = s["viewMode"].toString() == "list";
            const bool nextDbl = !s["doubleClickHide"].isBool() || s["doubleClickHide"].toBool();
            const bool nextDeskMenu = !s["desktopContextMenu"].isBool() || s["desktopContextMenu"].toBool();
            const int nextOpacity = intSetting(s, "boxOpacity", 72, 0, 100);
            const int nextBlur = intSetting(s, "boxBlur", 60, 0, 100);
            const int nextEdgeExpand = intSetting(s, "edgeExpandDelayMs", 0, 0, 2000);
            const int nextEdgeCollapse = intSetting(s, "edgeCollapseDelayMs", 350, 0, 3000);
            const int nextSmartSec = intSetting(s, "smartRefreshSec", 30, 10, 300);
            const std::string nextPeek = winshun::trim(s["peekHotkey"].toString());
            const std::string nextPriv = winshun::trim(s["privacyHotkey"].toString());
            const std::string nextToggle = winshun::trim(s["toggleHotkey"].toString());

            delta.appearanceChanged = initial || nextOpacity != m_hostSettings.boxOpacityPct || nextBlur != m_hostSettings.boxBlurPct;
            delta.behaviorChanged = initial || nextSnap != m_hostSettings.snapToGrid || nextExt != m_hostSettings.showExtensions
                || nextList != m_hostSettings.defaultListView || nextDbl != m_hostSettings.doubleClickHide
                || nextDeskMenu != m_hostSettings.desktopContextMenu
                || nextEdgeExpand != m_hostSettings.edgeExpandDelayMs
                || nextEdgeCollapse != m_hostSettings.edgeCollapseDelayMs;
            delta.hotkeysChanged = initial || nextPeek != m_peekKey || nextPriv != m_privacyKey || nextToggle != m_toggleKey;
            delta.smartChanged = initial || nextSmartSec != m_smartRefreshSec;

            m_hostSettings.snapToGrid = nextSnap;
            m_hostSettings.showExtensions = nextExt;
            m_hostSettings.defaultListView = nextList;
            m_hostSettings.doubleClickHide = nextDbl;
            m_hostSettings.desktopContextMenu = nextDeskMenu;
            m_hostSettings.boxOpacityPct = nextOpacity;
            m_hostSettings.boxBlurPct = nextBlur;
            m_hostSettings.edgeExpandDelayMs = nextEdgeExpand;
            m_hostSettings.edgeCollapseDelayMs = nextEdgeCollapse;
            m_ui.boxOpacityPct = nextOpacity;
            m_ui.boxBlurPct = nextBlur;
            m_ui.edgeExpandDelayMs = nextEdgeExpand;
            m_ui.edgeCollapseDelayMs = nextEdgeCollapse;
            m_smartRefreshSec = nextSmartSec;
            m_peekKey = nextPeek;
            m_privacyKey = nextPriv;
            m_toggleKey = nextToggle;
            if (!m_peekKey.empty()) keys.push_back(m_peekKey);
            if (!m_privacyKey.empty()) keys.push_back(m_privacyKey);
            if (!m_toggleKey.empty()) keys.push_back(m_toggleKey);
        }
        if (delta.hotkeysChanged && capabilities()["hostHotkeys"].toBool()) {
            const auto refused = registerHotkeys(keys);
            for (const auto& [k, code] : refused)
                log("warning", "hotkey not registered: " + k + " (error " + std::to_string(code) + ")");
        }
        return delta;
    }

    void addBoxInternal(deskbox::Tab tab)
    {
        const deskbox::RectI work = deskbox::primaryWorkAreaLogical();
        deskbox::Box b;
        b.id = deskbox::makeId("b");
        b.width = 348;
        b.height = 290;
        {
            const std::lock_guard lock(m_mutex);
            const int offset = static_cast<int>(m_layout.boxes.size() % 6) * 28;
            b.x = std::max(work.left + 24, work.right - b.width - 24 - offset);
            b.y = work.top + 24 + offset;
            b.tabs.push_back(std::move(tab));
            m_layout.boxes.push_back(std::move(b));
            m_layout.hidden = false;
        }
        saveState();
        syncHostLayout();
    }

    void addFolderBox(const std::string& title, const std::string& folderPath)
    {
        deskbox::Tab t;
        t.id = deskbox::makeId("t");
        t.title = title;
        t.kind = deskbox::BoxKind::Folder;
        t.folderPath = folderPath;
        t.sortBy = deskbox::SortBy::Modified;
        t.sortDesc = true;
        addBoxInternal(std::move(t));
    }

    void addSmartBox(const std::string& title, const std::string& queryText, const std::string& scope, int days)
    {
        deskbox::Tab t;
        t.id = deskbox::makeId("t");
        t.title = title;
        t.kind = deskbox::BoxKind::Smart;
        t.smartQuery = queryText;
        t.smartScope = scope;
        t.smartDays = days;
        t.smartLimit = 40;
        t.sortBy = deskbox::SortBy::Modified;
        t.sortDesc = true;
        t.viewMode = deskbox::ViewMode::List;
        addBoxInternal(std::move(t));
        triggerSmartRefresh();
    }

    void addNoteBox(const std::string& title)
    {
        deskbox::Tab t;
        t.id = deskbox::makeId("t");
        t.title = title;
        t.kind = deskbox::BoxKind::Note;
        addBoxInternal(std::move(t));
    }

    // Only the worker waits for host replies. A desktop STA blocked on a
    // round trip cannot process input, paint or service Shell callbacks.
    struct HostRequest {
        std::string windowId;
        std::function<void()> run;
    };

    void enqueue(HostRequest request)
    {
        {
            const std::lock_guard lock(m_mutex);
            if (m_stopping)
                return;
            if (!m_requestThread.joinable())
                m_requestThread = std::thread([this] { requestLoop(); });
            if (!request.windowId.empty())
                std::erase_if(m_requests, [&](const HostRequest& pending) { return pending.windowId == request.windowId; });
            m_requests.push_back(std::move(request));
        }
        m_requestCv.notify_one();
    }

    void requestLoop()
    {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            HostRequest next;
            {
                std::unique_lock lock(m_mutex);
                m_requestCv.wait(lock, [this] { return m_stopping || !m_requests.empty(); });
                if (m_stopping)
                    break;
                next = std::move(m_requests.front());
                m_requests.pop_front();
            }
            try {
                next.run();
            } catch (...) {
                log("warning", "deskbox stage=host_request error=exception");
            }
        }
        if (SUCCEEDED(com))
            ::CoUninitialize();
    }

    HWND hostWindow()
    {
        const HWND target = ::FindWindowExW(HWND_MESSAGE, nullptr, L"WinShun.SearchHere", nullptr);
        DWORD pid = 0;
        if (target)
            ::GetWindowThreadProcessId(target, &pid);
        if (pid && !::AllowSetForegroundWindow(pid))
            log("warning", "deskbox stage=foreground error=" + std::to_string(::GetLastError()));
        return target;
    }

    void openPath(const std::wstring& path, deskbox::PathAction action)
    {
        if (path.empty())
            return;
        const bool reveal = action == deskbox::PathAction::Reveal;
        // An arbitrary UNC mapping need not be an indexed remote root.
        // Keep direct network access for these paths, outside open_item's scope.
        const bool network = path.starts_with(L"\\\\");
        long long error = 0;
        const bool terminal = action == deskbox::PathAction::Terminal;
        if (terminal || network) {
            const HRESULT hr = terminal ? deskbox::openTerminalAt(path)
                : reveal ? deskbox::shellRevealPath(path) : deskbox::shellOpenPath(path);
            if (SUCCEEDED(hr))
                return;
            error = hr;
        } else {
            // A child started here would inherit our job's memory limit and
            // be killed with the plugin. Let the host launch the item.
            hostWindow();
            const auto target = reveal ? path : deskbox::openTarget(path);
            const auto answer = tool(reveal ? "show_in_folder" : "open_item",
                Json::Object {{"path", winshun::utf8(target)}}, &m_stopping);
            if (m_stopping || answer["opened"].toBool())
                return;
            error = answer["error"]["code"].toInt(-1);
        }
        const auto code = std::to_string(error);
        log("warning", "deskbox stage=open_item network=" + std::to_string(network)
            + " reveal=" + std::to_string(reveal) + " terminal=" + std::to_string(terminal) + " error=" + code);
        notifyUser(zh("无法打开，请检查文件位置、快捷方式目标和访问权限。若仍有问题，请导出 WinShun-diagnostics.zip。打开阶段错误 " + code,
            "Check the file location, shortcut target and access. If this persists, export WinShun-diagnostics.zip. Open error " + code));
    }

    void preview(HWND owner, const std::wstring& path)
    {
        if (!::IsWindow(owner) || path.empty())
            return;
        // Same external preview contract as WinShunSearch.exe --preview.
        const HWND target = hostWindow();
        auto text = std::to_wstring(reinterpret_cast<std::uintptr_t>(owner)) + L'\n' + path;
        COPYDATASTRUCT data {0x57535056, static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)), text.data()};
        DWORD_PTR accepted = 0;
        ::SetLastError(ERROR_SUCCESS);
        if (target && ::SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &accepted) && accepted)
            return;
        const auto code = std::to_string(target ? ::GetLastError() : ERROR_INVALID_WINDOW_HANDLE);
        log("warning", "deskbox stage=preview error=" + code);
        notifyUser(zh("预览未响应，请检查 Win顺 是否正在运行并更新到最新版。若仍有问题，请导出 WinShun-diagnostics.zip。预览错误 " + code,
            "Check that WinShun is running and up to date. If this persists, export WinShun-diagnostics.zip. Preview error " + code));
    }

    void requestWindow(Json spec)
    {
        const auto id = spec["id"].toString();
        enqueue({id, [this, id, spec = std::move(spec)]() mutable {
            const auto start = ::GetTickCount64();
            const auto reply = openUi(std::move(spec), &m_stopping);
            const auto ms = ::GetTickCount64() - start;
            if (!m_stopping && (reply.has("error") || ms >= 150))
                log("warning", "ui_open " + id + " elapsed_ms=" + std::to_string(ms)
                    + " error=" + std::to_string(reply["error"]["code"].toInt(0)));
        }});
    }

    void openManager(const std::string& tab)
    {
        openManagerWithPanel(tab, "none");
    }

    void openWelcomeWindow(const deskbox::ConflictReport* precomputed = nullptr)
    {
        if (!hasHostUi())
            return;
        bool dbl = true;
        {
            const std::lock_guard lock(m_mutex);
            dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
        }
        const deskbox::ConflictReport conflicts = precomputed
            ? *precomputed
            : deskbox::detectDesktopConflicts(dbl, chinese());
        requestWindow(deskbox::buildWelcomeWindow(conflicts, dbl, deskbox::langOf(locale()), nativeDesktop()));
    }

    void openManagerWithPanel(const std::string& tab, const std::string& panel)
    {
        if (!hasHostUi()) {
            notifyUser(zh("当前 Win顺 版本不支持插件原生管理窗口", "This WinShun version does not support host UI windows"));
            return;
        }
        deskbox::LayoutState layout;
        deskbox::ManagerState ui;
        bool dbl = true;
        {
            const std::lock_guard lock(m_mutex);
            m_ui.activeTab = tab;
            m_ui.panel = panel;
            m_ui.clearDrafts();
            m_ui.noticeText.clear();
            m_ui.boxOpacityPct = m_hostSettings.boxOpacityPct;
            m_ui.boxBlurPct = m_hostSettings.boxBlurPct;
            m_ui.edgeExpandDelayMs = m_hostSettings.edgeExpandDelayMs;
            m_ui.edgeCollapseDelayMs = m_hostSettings.edgeCollapseDelayMs;
            layout = m_layout;
            ui = m_ui;
            dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
        }
        const deskbox::ConflictReport conflicts = deskbox::detectDesktopConflicts(dbl, chinese());
        requestWindow(deskbox::buildManagerWindow(layout, ui, deskbox::loadUndoHistory(dataPath()),
            deskbox::listLayoutBackups(dataPath()), deskbox::langOf(locale()), conflicts));
    }

    void autoCategorizeDesktop(bool updateManager)
    {
        if (m_layoutBlocked)
            return;
        if (nativeDesktop()) {
            previewOrganizeInManager(true, updateManager);
            return;
        }
        // Legacy auto-categorization hid the entire Explorer list, including
        // This PC and the Recycle Bin. Never switch modes or move files here.
        if (updateManager)
            setUiPanel("backups", "none");
        else
            openManager("backups");
    }

    void refreshManagerUi()
    {
        if (!hasHostUi())
            return;
        deskbox::LayoutState layout;
        deskbox::ManagerState ui;
        bool dbl = true;
        {
            const std::lock_guard lock(m_mutex);
            m_ui.boxOpacityPct = m_hostSettings.boxOpacityPct;
            m_ui.boxBlurPct = m_hostSettings.boxBlurPct;
            m_ui.edgeExpandDelayMs = m_hostSettings.edgeExpandDelayMs;
            m_ui.edgeCollapseDelayMs = m_hostSettings.edgeCollapseDelayMs;
            layout = m_layout;
            ui = m_ui;
            dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
        }
        const deskbox::ConflictReport conflicts = deskbox::detectDesktopConflicts(dbl, chinese());
        updateUi(deskbox::buildManagerWindow(layout, ui, deskbox::loadUndoHistory(dataPath()),
            deskbox::listLayoutBackups(dataPath()), deskbox::langOf(locale()), conflicts), &m_stopping);
    }

    void setUiPanel(const std::string& tab, const std::string& panel)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_ui.activeTab = tab;
            m_ui.panel = panel;
            m_ui.clearDrafts();
            m_ui.noticeText.clear();
        }
        refreshManagerUi();
    }

    void setNotice(const std::string& tone, const std::string& text)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_ui.noticeTone = tone;
            m_ui.noticeText = text;
        }
        refreshManagerUi();
    }

    void previewOrganizeInManager(bool categories = false, bool updateManager = false)
    {
        deskbox::LayoutState layout;
        {
            const std::lock_guard lock(m_mutex);
            layout = m_layout;
        }
        deskbox::OrganizePlan plan = categories
            ? deskbox::planNativeDesktop(layout, winshun::fsPath(deskbox::resolveKnownPath("%DESKTOP%")))
            : deskbox::planOrganize(layout.rules);
        if (plan.storageUnavailable)
            log("warning", "deskbox stage=preview_category error=storage_unavailable");
        deskbox::ManagerState ui;
        bool dbl = true;
        {
            const std::lock_guard lock(m_mutex);
            if (layout.nativeDesktop != m_layout.nativeDesktop || layout.storageParent != m_layout.storageParent)
                return;
            m_ui.activeTab = "organize";
            m_ui.panel = "preview_organize";
            m_ui.lastPlan = std::move(plan);
            m_ui.noticeText.clear();
            layout = m_layout;
            ui = m_ui;
            dbl = m_hostSettings.doubleClickHide && !m_layout.nativeDesktop;
        }
        if (updateManager) {
            refreshManagerUi();
        } else if (hasHostUi()) {
            const deskbox::ConflictReport conflicts = deskbox::detectDesktopConflicts(dbl, chinese());
            requestWindow(deskbox::buildManagerWindow(layout, ui, deskbox::loadUndoHistory(dataPath()),
                deskbox::listLayoutBackups(dataPath()), deskbox::langOf(locale()), conflicts));
        }
    }

    // A collection on a different drive can take minutes to copy. Keep it
    // off both the desktop STA and the queue used for opening files/previews.
    void startStorageTask(std::function<void()> task)
    {
        const std::lock_guard lock(m_mutex);
        if (m_stopping || m_transferring.exchange(true))
            return;
        m_storageThread = std::jthread([this, task = std::move(task)] {
            try {
                task();
            } catch (...) {
                log("warning", "deskbox stage=storage_transfer error=exception");
                notifyUser(zh("收纳中断，请检查收纳目录和磁盘空间。", "Transfer interrupted. Check storage and free space."));
            }
            m_transferring = false;
        });
    }

    void finishOrganize(const deskbox::OrganizePlan& plan)
    {
        const deskbox::OrganizeResult res = deskbox::executeOrganizePlan(plan, dataPath(), true, &m_stopping);
        {
            const std::lock_guard lock(m_mutex);
            if (plan.nativeDesktop) {
                for (auto& box : m_layout.boxes) {
                    for (auto& tab : box.tabs) {
                        if (deskbox::storageCategory(tab).empty())
                            continue;
                        auto order = tab.manualOrders.find(L"");
                        if (order == tab.manualOrders.end())
                            continue;
                        for (const auto& move : res.completed)
                            std::ranges::replace(order->second, winshun::wide(move.from), winshun::wide(move.to));
                    }
                }
            }
            if (res.lastError == "undo.json") {
                log("warning", "organize: undo.json unavailable");
                m_ui.noticeTone = "warn";
                m_ui.noticeText = zh("已移动 ", "Moved ") + std::to_string(res.moved)
                    + zh(" 个文件。无法读写撤销记录，请检查 undo.json 和磁盘空间。", " files. Check undo.json permissions and disk space.");
            } else if (res.failed == 0) {
                m_ui.noticeTone = "ok";
                m_ui.noticeText = zh("已整理 ", "Organized ") + std::to_string(res.moved) + zh(" 个文件，随时可一键撤销", " files (Undo available)");
            } else {
                m_ui.noticeTone = "warn";
                m_ui.noticeText = zh("已移动 ", "Moved ") + std::to_string(res.moved) + zh(" 个文件，", " files, ")
                    + std::to_string(res.failed) + (plan.nativeDesktop
                        ? zh(" 个未完成。请检查重名、文件占用、权限和磁盘空间。跨盘中断时可能保留两份文件。",
                            " incomplete. Check names, locks, permissions and free space. Interrupted transfers may leave both copies.")
                        : zh(" 个失败（", " failed (") + res.lastError + ")");
            }
        }
        if (res.failed && plan.nativeDesktop)
            log("warning", "deskbox stage=category_move failed=" + std::to_string(res.failed));
        if (plan.nativeDesktop) {
            saveState();
            syncHostLayout();
        } else if (m_host) {
            m_host->refreshAllFolders();
        }
        refreshManagerUi();
    }

    std::string runUndoFromCommand(bool updateManager = false)
    {
        const auto busy = deskbox::tr(deskbox::langOf(locale()), "正在处理文件，请稍候。", "正在處理檔案，請稍候。", "File transfer in progress. Please wait.");
        if (m_transferring)
            return busy;
        const auto history = deskbox::loadUndoHistory(dataPath());
        if (history.empty() || history.back().storageParent.empty())
            return finishUndo(updateManager);
        if (updateManager)
            setNotice("info", busy);
        startStorageTask([this, updateManager] {
            const auto result = finishUndo(updateManager);
            if (!updateManager)
                notifyUser(result);
        });
        return busy;
    }

    std::string finishUndo(bool updateManager)
    {
        const deskbox::UndoResult res = deskbox::undoLastOrganize(dataPath(), &m_stopping);
        if (m_host)
            m_host->refreshAllFolders();
        const int pending = res.failed + res.skipped;
        std::string message;
        if (res.batchId.empty()) {
            message = zh("没有可撤销的整理记录", "No organize history to undo");
        } else if (pending == 0) {
            message = zh("已撤销上次整理，还原了 ", "Undid last organize: restored ") + std::to_string(res.restored) + zh(" 个文件", " files");
        } else {
            log("warning", "deskbox stage=undo_organize pending=" + std::to_string(pending));
            message = zh("已还原 ", "Restored ") + std::to_string(res.restored) + zh(" 个文件，", " files, ")
                + std::to_string(pending) + zh(" 个未恢复。请检查收纳位置、同名文件、权限、占用和磁盘空间。", " not restored. Check storage, conflicts, permissions, locks and free space.");
        }
        if (updateManager)
            setNotice(!res.batchId.empty() && pending == 0 ? "ok" : "warn", message);
        return message;
    }

    void openNoteWindow(const std::string& boxId, const std::string& tabId)
    {
        if (!hasHostUi())
            return;
        deskbox::Tab foundTab;
        bool ok = false;
        {
            const std::lock_guard lock(m_mutex);
            for (const deskbox::Box& b : m_layout.boxes) {
                if (b.id != boxId) continue;
                for (const deskbox::Tab& t : b.tabs) {
                    if (t.id == tabId) {
                        foundTab = t;
                        ok = true;
                        break;
                    }
                }
            }
        }
        if (!ok)
            return;

        const std::filesystem::path file = foundTab.notePath.empty()
            ? (dataPath() / L"notes" / (winshun::wide(foundTab.id) + L".md"))
            : winshun::fsPath(deskbox::resolveKnownPath(foundTab.notePath));
        std::string content;
        if (std::ifstream in(file, std::ios::binary); in)
            content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());

        deskbox::ManagerState uiCopy;
        {
            const std::lock_guard lock(m_mutex);
            m_ui.editingNoteBoxId = boxId;
            m_ui.editingNoteTabId = tabId;
            m_ui.editingNoteTitle = foundTab.title;
            m_ui.editingNoteText = content;
            uiCopy = m_ui;
        }
        requestWindow(deskbox::buildNoteEditorWindow(uiCopy, deskbox::langOf(locale())));
    }

    void saveNoteFromUi(const std::string& content)
    {
        std::string tabId;
        std::filesystem::path file;
        {
            const std::lock_guard lock(m_mutex);
            tabId = m_ui.editingNoteTabId;
            m_ui.editingNoteText = content;
            for (const deskbox::Box& b : m_layout.boxes) {
                for (const deskbox::Tab& t : b.tabs) {
                    if (t.id == tabId) {
                        file = t.notePath.empty()
                            ? (dataPath() / L"notes" / (winshun::wide(t.id) + L".md"))
                            : winshun::fsPath(deskbox::resolveKnownPath(t.notePath));
                    }
                }
            }
        }
        if (file.empty())
            return;
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
            out.close();
            if (m_host)
                m_host->setNoteContent(tabId, winshun::wide(content));
            updateUi(Json::Object {{"id", "note"}, {"notice", Json::Object {{"text", zh("已保存", "Saved")}, {"tone", "ok"}, {"durationMs", 1500}}}});
        }
    }

    void openRenameWindow(const std::string& kind, const std::string& targetPath,
        const std::string& boxId, const std::string& tabId, const std::string& initial)
    {
        if (!hasHostUi()) {
            notifyUser(zh("当前 Win顺 版本不支持插件原生重命名窗口", "This WinShun version does not support host rename dialogs"));
            return;
        }
        deskbox::ManagerState uiCopy;
        {
            const std::lock_guard lock(m_mutex);
            m_ui.renameKind = kind;
            m_ui.renameTargetPath = targetPath;
            m_ui.renameBoxId = boxId;
            m_ui.renameTabId = tabId;
            m_ui.renameInitial = initial;
            uiCopy = m_ui;
        }
        requestWindow(deskbox::buildRenameWindow(uiCopy, deskbox::langOf(locale())));
    }

    std::wstring renameFile(const std::wstring& original, const std::wstring& newName, deskbox::Lang lang)
    {
        const auto start = ::GetTickCount64();
        std::wstring error;
        if (!deskbox::renameFileOrFolder(original, newName, &error)) {
            if (error == L"target already exists")
                return winshun::wide(deskbox::tr(lang, "已有同名文件，请换个名称", "已有同名檔案，請換個名稱", "Name already in use. Try another."));
            if (error == L"invalid filename characters")
                return winshun::wide(deskbox::tr(lang, "文件名包含无效字符", "檔名含有無效字元", "Invalid character in name."));
            log("warning", "rename: " + winshun::utf8(error));
            return winshun::wide(deskbox::tr(lang, "请检查权限或文件占用", "請檢查權限或檔案占用", "Check access or close the file.")) + L" " + error;
        }
        bool repositioned = false;
        {
            const std::lock_guard lock(m_mutex);
            const auto renamed = (std::filesystem::path(original).parent_path() / newName).wstring();
            if (auto icon = m_layout.desktopIcons.extract(original)) {
                m_layout.desktopIcons.insert_or_assign(renamed, icon.mapped());
                repositioned = true;
            }
            for (auto& box : m_layout.boxes) {
                for (auto& tab : box.tabs) {
                    for (auto& [folder, order] : tab.manualOrders) {
                        if (auto it = std::ranges::find(order, original); it != order.end()) {
                            *it = renamed;
                            repositioned = true;
                        }
                    }
                }
            }
        }
        if (repositioned) {
            saveState();
            syncHostLayout();
        } else if (m_host) {
            m_host->refreshAllFolders();
        }
        const auto elapsed = ::GetTickCount64() - start;
        if (elapsed >= 150)
            log("warning", "rename elapsed_ms=" + std::to_string(elapsed));
        return {};
    }

    void applyRenameFromUi(const std::string& rawValue)
    {
        const std::string newName = winshun::trim(rawValue);
        if (newName.empty()) {
            updateUi(Json::Object {{"id", "rename"}, {"notice", Json::Object {{"text", zh("名称不能为空", "Name cannot be empty")}, {"tone", "warn"}, {"durationMs", 2500}}}});
            return;
        }
        std::string kind, targetPath, boxId, tabId;
        {
            const std::lock_guard lock(m_mutex);
            kind = m_ui.renameKind;
            targetPath = m_ui.renameTargetPath;
            boxId = m_ui.renameBoxId;
            tabId = m_ui.renameTabId;
        }
        if (kind == "tab") {
            bool changed = false;
            {
                const std::lock_guard lock(m_mutex);
                for (deskbox::Box& b : m_layout.boxes) {
                    if (b.id != boxId) continue;
                    for (deskbox::Tab& t : b.tabs) {
                        if (t.id == tabId) {
                            t.title = newName;
                            changed = true;
                            break;
                        }
                    }
                }
            }
            if (changed) {
                saveState();
                syncHostLayout();
            }
            closeUi("rename");
            return;
        }

        const auto err = renameFile(winshun::wide(targetPath), winshun::wide(newName), deskbox::langOf(locale()));
        if (err.empty()) {
            closeUi("rename");
        } else {
            updateUi(Json::Object {{"id", "rename"}, {"notice", Json::Object {
                {"text", winshun::utf8(err)},
                {"tone", "error"},
                {"durationMs", 3500},
            }}});
        }
    }

    void triggerSmartRefresh()
    {
        {
            const std::lock_guard lock(m_smartMutex);
            m_smartRefreshRequested = true;
        }
        m_smartCv.notify_all();
    }

    void smartRefreshLoop()
    {
        try {
            for (;;) {
                int intervalSec = 30;
                {
                    std::unique_lock lock(m_smartMutex);
                    {
                        const std::lock_guard lm(m_mutex);
                        intervalSec = m_smartRefreshSec;
                    }
                    m_smartCv.wait_for(lock, std::chrono::seconds(intervalSec), [this] {
                        return m_stopping.load() || m_smartRefreshRequested.load();
                    });
                    if (m_stopping.load())
                        break;
                    m_smartRefreshRequested = false;
                }
                refreshAllSmartTabs();
            }
        } catch (...) {
        }
    }

    void refreshAllSmartTabs()
    {
        const bool peek = m_host && m_host->isPeekActive();
        std::vector<deskbox::Tab> smartTabs;
        {
            const std::lock_guard lock(m_mutex);
            if (m_layout.hidden && !peek)
                return;
            for (const deskbox::Box& b : m_layout.boxes) {
                if (b.collapsed)
                    continue;
                // Only poll the currently active Smart tab so inactive/hidden tabs don't
                // wake the process or trigger unnecessary index IPC every 30 seconds.
                if (const deskbox::Tab* t = b.currentTab(); t && t->kind == deskbox::BoxKind::Smart)
                    smartTabs.push_back(*t);
            }
        }
        if (smartTabs.empty())
            return;
        for (const deskbox::Tab& t : smartTabs) {
            if (m_stopping.load())
                return;
            auto request = deskbox::smartRequest(t);
            const Json answer = tool(request.name, std::move(request.arguments), &m_stopping);
            if (m_stopping.load())
                return;
            if (answer.has("error")) {
                if (m_host)
                    m_host->setSmartItems(t.id, {}, winshun::wide(zh("索引暂不可用", "WinShun index unavailable")));
                continue;
            }
            auto entries = deskbox::smartEntries(t, answer, std::time(nullptr));
            if (m_host)
                m_host->setSmartItems(t.id, std::move(entries));
        }
    }

    bool m_layoutBlocked = false;
    std::mutex m_layoutWrite;
    std::mutex m_mutex;
    deskbox::LayoutState m_layout;
    deskbox::HostSettings m_hostSettings;
    deskbox::ManagerState m_ui;
    std::string m_peekKey = "Win+Alt+Space";
    std::string m_privacyKey = "Win+Alt+P";
    std::string m_toggleKey;
    int m_smartRefreshSec = 30;

    std::unique_ptr<deskbox::BoxHost> m_host;
    std::atomic<bool> m_stopping {false};
    std::atomic<bool> m_smartRefreshRequested {false};
    std::mutex m_smartMutex;
    std::condition_variable m_smartCv;
    std::thread m_smartThread;
    std::deque<HostRequest> m_requests;
    std::condition_variable m_requestCv;
    std::thread m_requestThread;
    std::atomic<bool> m_transferring {false};
    std::jthread m_storageThread;
};

} // namespace

int wmain(int argc, wchar_t** argv)
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    for (int i = 1; i < argc; ++i) {
        if (std::wstring_view(argv[i]) == L"--preview" && i + 1 < argc)
            return runOffscreenPreview(std::filesystem::path(argv[i + 1]));
        if (std::wstring_view(argv[i]) == L"--cmd" && i + 1 < argc)
            return deskbox::sendRunningHostCommand(winshun::utf8(argv[i + 1])) ? 0 : 1;
    }
    return (new DeskBoxPlugin)->serve();
}
