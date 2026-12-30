#include "ManagerUi.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace deskbox {
namespace {

using winshun::Json;

Json makeBtn(const std::string& id, const std::string& text, const std::string& icon = {}, const std::string& variant = {})
{
    Json::Object o {{"type", "button"}, {"id", id}, {"text", text}};
    if (!icon.empty()) o["icon"] = icon;
    if (!variant.empty()) o["variant"] = variant;
    return Json(std::move(o));
}

std::string joinExts(const std::vector<std::string>& exts)
{
    std::string out;
    for (std::size_t i = 0; i < exts.size(); ++i) {
        if (i) out += ", ";
        out += exts[i];
    }
    return out;
}

std::string formatStamp(std::int64_t sec)
{
    if (sec <= 0)
        return {};
    const std::time_t t = static_cast<std::time_t>(sec);
    std::tm tm {};
    ::localtime_s(&tm, &t);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d-%02d %02d:%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return buf;
}

std::string prettyFolder(const std::string& raw, bool zh)
{
    std::string up = winshun::trim(raw);
    for (char& c : up) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    if (up.starts_with("%DESKTOP%\\WINSHUN BOXES\\"))
        return (zh ? "桌面" : "Desktop") + raw.substr(9);
    if (up == "%DESKTOP%" || up.empty()) return zh ? "桌面" : "Desktop";
    if (up == "%DOWNLOADS%") return zh ? "下载" : "Downloads";
    if (up == "%DOCUMENTS%") return zh ? "文档" : "Documents";
    if (up == "%PICTURES%") return zh ? "图片" : "Pictures";
    if (up == "%USERPROFILE%") return zh ? "用户目录" : "User Folder";
    return raw;
}

std::string boxSummary(const Box& b, Lang lang, const std::string& storageParent)
{
    const bool zh = lang != Lang::En;
    const auto folder = [&](const Tab& tab) {
        if (!storageParent.empty() && !storageCategory(tab).empty())
            return resolveTabPath(tab, storageParent);
        return prettyFolder(tab.folderPath, zh);
    };
    std::string parts;
    if (b.tabs.size() > 1) {
        for (std::size_t i = 0; i < b.tabs.size(); ++i) {
            if (i) parts += " · ";
            const Tab& t = b.tabs[i];
            if (!t.title.empty()) {
                parts += t.title;
            } else if (t.kind == BoxKind::Folder) {
                parts += folder(t);
            } else if (t.kind == BoxKind::Smart) {
                parts += zh ? "智能盒子" : "Smart Box";
            } else {
                parts += zh ? "随手记" : "Quick Note";
            }
        }
    } else if (const Tab* t = b.currentTab()) {
        if (t->kind == BoxKind::Folder)
            parts = tr(lang, "文件夹 · ", "資料夾 · ", "Folder · ") + folder(*t);
        else if (t->kind == BoxKind::Smart)
            parts = (zh ? "智能 · " : "Smart · ") + (t->smartQuery.empty() ? (zh ? "最近文件" : "Recent files") : t->smartQuery);
        else
            parts = zh ? "随手记 · 本地 Markdown" : "Quick Note · Local Markdown";
    }
    if (b.edgeDock)
        parts += zh ? " · 贴边胶囊" : " · Edge capsule";
    if (b.privacy)
        parts += zh ? " · 隐私" : " · Private";
    if (b.collapsed)
        parts += zh ? " · 已卷起" : " · Rolled up";
    return parts;
}

Json::Array buildBoxesTab(const LayoutState& layout, const ManagerState& ui, Lang lang, Json::Object& values)
{
    const bool zh = lang != Lang::En;
    Json::Array children;

    if (layout.nativeDesktop && ui.panel == "storage") {
        const auto current = layout.storageParent.empty() ? tr(lang, "桌面", "桌面", "Desktop") : layout.storageParent;
        values["storage_parent"] = ui.storageDraft.value_or(layout.storageParent.empty()
            ? resolveKnownPath("%DESKTOP%") : layout.storageParent);
        Json::Array actions;
        if (!layout.storageParent.empty())
            actions.push_back(makeBtn("default_storage", tr(lang, "改用桌面", "改用桌面", "Use desktop")));
        actions.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
        actions.push_back(makeBtn("cancel_panel", tr(lang, "取消", "取消", "Cancel")));
        actions.push_back(makeBtn("save_storage", tr(lang, "应用", "套用", "Apply"), "ph:check", "primary"));
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", tr(lang, "当前收纳位置", "目前收納位置", "Current storage location")},
            {"children", Json::Array {
                Json::Object {{"type", "text"}, {"text", current + (current.ends_with('\\') ? "" : "\\") + "WinShun Boxes"}},
                Json::Object {{"type", "folder"}, {"id", "storage_parent"},
                    {"label", tr(lang, "选择存放 WinShun Boxes 的文件夹", "選取存放 WinShun Boxes 的資料夾", "Choose a folder for WinShun Boxes")}},
                ui.noticeText.empty() ? Json::Object {{"type", "text"}, {"tone", "muted"},
                    {"text", tr(lang, "分类盒将显示新位置的内容。旧文件留在原处，映射盒不变。",
                        "分類盒會顯示新位置的內容。舊檔案留在原處，映射盒不變。",
                        "Category boxes will show the new location. Existing files and mapped folders stay in place.")}}
                    : Json::Object {{"type", "banner"}, {"tone", ui.noticeTone}, {"text", ui.noticeText}},
                Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json(std::move(actions))}},
            }},
        });
        children.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
        return children;
    }

    Json::Array tools;
    tools.push_back(makeBtn("auto_categorize", layout.nativeDesktop ? tr(lang, "预览收纳", "預覽收納", "Preview moves")
        : tr(lang, "按类型收纳…", "依類型收納…", "Organize by category…"), "ph:broom", "primary"));
    if (layout.nativeDesktop)
        tools.push_back(makeBtn("open_storage", tr(lang, "收纳位置", "收納位置", "Storage"), "ph:folder-open"));
    tools.push_back(makeBtn("open_add_folder", tr(lang, "文件夹盒子", "資料夾盒子", "Folder box"), "ph:folder-plus"));
    tools.push_back(makeBtn("open_add_smart", tr(lang, "智能盒子", "智慧盒子", "Smart box"), "ph:sparkle"));
    tools.push_back(makeBtn("open_add_note", tr(lang, "随手记", "隨手記", "Quick note"), "ph:note-pencil"));
    children.push_back(Json::Object {
        {"type", "row"}, {"spacing", 8}, {"wrap", true}, {"children", Json(std::move(tools))},
    });

    if (ui.panel == "add_folder") {
        values["folder_title"] = ui.folderDraft ? ui.folderDraft->title : "";
        values["folder_path"] = ui.folderDraft ? ui.folderDraft->path : (layout.nativeDesktop ? "" : "%DESKTOP%");
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", zh ? "新建真实文件夹映射盒子" : "New Folder Portal Box"},
            {"subtitle", zh ? "不移动原文件，直接映射桌面上的任意真实目录" : "Maps any real folder without moving files"},
            {"children", Json::Array {
                Json(Json::Object {{"type", "input"}, {"id", "folder_title"}, {"label", zh ? "盒子标题（留空则用文件夹名）" : "Title (optional)"}}),
                Json(Json::Object {{"type", "folder"}, {"id", "folder_path"}, {"label", zh ? "目标文件夹" : "Target folder"}}),
                Json(Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                    Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
                    makeBtn("cancel_panel", zh ? "取消" : "Cancel"),
                    makeBtn("save_folder_box", zh ? "创建盒子" : "Create Box", "ph:check", "primary"),
                }}}),
            }},
        });
    } else if (ui.panel == "add_smart") {
        values["smart_title"] = zh ? "最近 7 天文档" : "Recent Documents";
        values["smart_query"] = "ext:pdf;docx;xlsx;pptx;md";
        values["smart_scope"] = "files";
        values["smart_days"] = 7;
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", zh ? "新建 Win顺 索引智能盒子" : "New WinShun Smart Box"},
            {"subtitle", zh ? "直连 Win顺 毫秒级索引，动态列出符合条件的文件，零额外扫描" : "Live results from WinShun's index, zero extra disk scan"},
            {"children", Json::Array {
                Json(Json::Object {{"type", "input"}, {"id", "smart_title"}, {"label", zh ? "盒子标题" : "Title"}}),
                Json(Json::Object {{"type", "input"}, {"id", "smart_query"}, {"label", zh ? "搜索条件（支持 Win顺 语法，留空看最近文件）" : "WinShun query (empty = recent files)"},
                    {"placeholder", "ext:pdf;docx  /  dm:7d  /  size:>50mb"}}),
                Json(Json::Object {{"type", "choice"}, {"id", "smart_scope"}, {"label", zh ? "范围" : "Scope"},
                    {"options", Json::Array {
                        Json(Json::Object {{"value", "recent"}, {"title", zh ? "最近修改文件" : "Recently modified"}}),
                        Json(Json::Object {{"value", "files"}, {"title", zh ? "按 Win顺 语法搜索文件" : "Search files"}}),
                        Json(Json::Object {{"value", "folders"}, {"title", zh ? "仅文件夹" : "Folders only"}}),
                    }}}),
                Json(Json::Object {{"type", "slider"}, {"id", "smart_days"}, {"label", zh ? "时间范围（天，0 表示不限）" : "Recent days (0 = all)"},
                    {"min", 0}, {"max", 90}, {"step", 1}}),
                Json(Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                    Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
                    makeBtn("cancel_panel", zh ? "取消" : "Cancel"),
                    makeBtn("save_smart_box", zh ? "创建智能盒子" : "Create Smart Box", "ph:check", "primary"),
                }}}),
            }},
        });
    } else if (ui.panel == "add_note") {
        values["note_title"] = zh ? "随手记" : "Quick Note";
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", zh ? "新建随手记盒子" : "New Quick Note Box"},
            {"subtitle", zh ? "纯本地 Markdown 文本文件，卸载插件也不会丢" : "Backed by a plain local Markdown file"},
            {"children", Json::Array {
                Json(Json::Object {{"type", "input"}, {"id", "note_title"}, {"label", zh ? "标题" : "Title"}}),
                Json(Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                    Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
                    makeBtn("cancel_panel", zh ? "取消" : "Cancel"),
                    makeBtn("save_note_box", zh ? "创建" : "Create", "ph:check", "primary"),
                }}}),
            }},
        });
    }

    if (layout.boxes.empty()) {
        children.push_back(Json::Object {
            {"type", "empty"},
            {"icon", "ph:squares-four"},
            {"title", zh ? "还没有桌面盒子" : "No desktop boxes yet"},
            {"text", zh ? "点击上方按钮创建文件夹映射盒子、智能盒子或随手记" : "Create a Folder Box, Smart Box, or Quick Note above"},
        });
        children.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
    } else {
        Json::Array items;
        for (const Box& b : layout.boxes) {
            const Tab* t = b.currentTab();
            const std::string title = t ? t->title : b.id;
            std::string badge = b.tabs.size() > 1
                ? (std::to_string(b.tabs.size()) + (zh ? " 标签" : " tabs"))
                : (t && t->kind == BoxKind::Smart ? (zh ? "智能" : "Smart") : t && t->kind == BoxKind::Note ? (zh ? "便签" : "Note") : tr(lang, "文件夹", "資料夾", "Folder"));
            items.push_back(Json::Object {
                {"id", b.id},
                {"title", title},
                {"subtitle", boxSummary(b, lang, layout.storageParent)},
                {"badge", badge},
                {"actions", Json::Array {
                    Json(Json::Object {{"id", "peek_box"}, {"icon", "ph:eye"}, {"tooltip", zh ? "速览置顶此盒子" : "Peek this box"}}),
                    Json(Json::Object {{"id", "toggle_box_privacy"}, {"icon", b.privacy ? "ph:lock-simple" : "ph:lock-simple-open"}, {"tooltip", zh ? "切换隐私遮蔽" : "Toggle privacy shield"}}),
                    Json(Json::Object {{"id", "delete_box"}, {"icon", "ph:trash"}, {"tooltip", zh ? "移除盒子（不删原文件）" : "Remove box (files stay intact)"}}),
                }},
            });
        }
        children.push_back(Json::Object {
            {"type", "list"},
            {"id", "boxes_list"},
            {"fill", true},
            {"items", Json(std::move(items))},
        });
    }

    return children;
}

Json::Array buildOrganizeTab(const LayoutState& layout, const ManagerState& ui, const std::vector<UndoBatch>& undoHistory, Lang lang, Json::Object& values)
{
    const bool zh = lang != Lang::En;
    Json::Array children;

    Json::Array actionRow;
    actionRow.push_back(makeBtn("preview_organize", zh ? "预览整理方案" : "Preview Organize", "ph:magnifying-glass", "primary"));
    actionRow.push_back(makeBtn("open_add_rule", zh ? "新增规则" : "Add Rule", "ph:plus"));
    Json undoBtn = makeBtn("undo_organize",
        undoHistory.empty()
            ? (zh ? "撤销上次整理" : "Undo Last")
            : (zh ? "撤销上次整理（" + std::to_string(undoHistory.back().moves.size()) + " 项）"
                  : "Undo Last (" + std::to_string(undoHistory.back().moves.size()) + ")"),
        "ph:arrow-u-up-left");
    undoBtn.set("disabled", undoHistory.empty());
    actionRow.push_back(std::move(undoBtn));
    children.push_back(Json::Object {{"type", "row"}, {"spacing", 8}, {"wrap", true}, {"children", Json(std::move(actionRow))}});

    if (ui.panel == "add_rule") {
        values["rule_name"] = ui.ruleDraft ? ui.ruleDraft->name : "";
        values["rule_source"] = ui.ruleDraft ? ui.ruleDraft->source : "%DESKTOP%";
        values["rule_target"] = ui.ruleDraft ? ui.ruleDraft->target : "";
        values["rule_exts"] = ui.ruleDraft ? ui.ruleDraft->exts : "";
        values["rule_pattern"] = ui.ruleDraft ? ui.ruleDraft->pattern : "";
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", zh ? "新增自动归类规则" : "Add Organize Rule"},
            {"children", Json::Array {
                Json(Json::Object {{"type", "input"}, {"id", "rule_name"}, {"label", zh ? "规则名称" : "Rule name"}, {"placeholder", zh ? "例如：微信发票" : "e.g. Invoices"}}),
                Json(Json::Object {{"type", "folder"}, {"id", "rule_source"}, {"label", zh ? "源文件夹" : "Source folder"}}),
                Json(Json::Object {{"type", "input"}, {"id", "rule_target"}, {"label", zh ? "目标文件夹（相对子目录名或绝对路径）" : "Target folder (subfolder or absolute path)"},
                    {"placeholder", zh ? "例如：发票归档" : "e.g. Invoices"}}),
                Json(Json::Object {{"type", "input"}, {"id", "rule_exts"}, {"label", zh ? "扩展名（逗号分隔，可留空）" : "Extensions (comma-separated, optional)"},
                    {"placeholder", "pdf, docx, xlsx"}}),
                Json(Json::Object {{"type", "input"}, {"id", "rule_pattern"}, {"label", zh ? "文件名通配符（可留空）" : "Filename wildcard (optional)"},
                    {"placeholder", zh ? "例如：*发票*" : "e.g. *invoice*"}}),
                Json(Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                    Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
                    makeBtn("cancel_panel", zh ? "取消" : "Cancel"),
                    makeBtn("save_rule", zh ? "保存规则" : "Save Rule", "ph:check", "primary"),
                }}}),
            }},
        });
    } else if (ui.panel == "preview_organize") {
        if (ui.lastPlan.storageUnavailable) {
            children.push_back(Json::Object {
                {"type", "banner"}, {"tone", "warn"},
                {"text", tr(lang, "收纳位置不可用。请检查磁盘和文件夹权限，或到「桌面盒子」更改收纳位置。",
                    "收納位置無法使用。請檢查磁碟和資料夾權限，或到「桌面盒子」變更收納位置。",
                    "Storage unavailable. Check the drive and folder permissions, or change Storage under Boxes.")},
            });
        } else if (ui.lastPlan.moves.empty()) {
            children.push_back(Json::Object {
                {"type", "banner"},
                {"tone", "ok"},
                {"title", zh ? "没有待移动的文件" : "No files to move"},
                {"text", ui.lastPlan.nativeDesktop
                    ? (zh ? "仅收纳当前用户桌面上的普通文件，跳过文件夹、云占位符和原先单独摆放的图标。" : "Only local desktop files qualify. Folders, placeholders and previously loose icons stay put.")
                    : (zh ? "当前启用的规则未匹配到可整理的顶层文件。" : "No top-level files matched the enabled rules.")},
            });
        } else {
            Json::Array previewItems;
            const std::size_t shown = ui.lastPlan.moves.size();
            for (std::size_t i = 0; i < shown; ++i) {
                const PlannedMove& m = ui.lastPlan.moves[i];
                previewItems.push_back(Json::Object {
                    {"id", "pm-" + std::to_string(i)},
                    {"title", winshun::utf8(m.from.filename().wstring())},
                    {"subtitle", "→ " + winshun::utf8(m.to.parent_path().wstring()) + (m.renamedForCollision ? (zh ? "（重名自动编号）" : " (auto-numbered)") : "")},
                    {"badge", m.ruleName},
                });
            }
            children.push_back(Json::Object {
                {"type", "card"},
                {"title", zh ? ("将整理 " + std::to_string(ui.lastPlan.moves.size()) + " 个文件（支持一键撤销）")
                             : ("Ready to organize " + std::to_string(ui.lastPlan.moves.size()) + " files (undoable)")},
                {"children", Json::Array {
                    Json(Json::Object {{"type", "list"}, {"id", "preview_list"}, {"items", Json(std::move(previewItems))}}),
                    Json(Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                        Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
                        makeBtn("cancel_panel", zh ? "取消" : "Cancel"),
                        makeBtn("execute_organize", zh ? "确认移动文件" : "Move Files Now", "ph:broom", "primary"),
                    }}}),
                }},
            });
        }
    }

    Json::Array ruleItems;
    for (const OrganizeRule& r : layout.rules) {
        std::string sub = prettyFolder(r.sourceFolder, zh) + " → " + r.targetFolder;
        if (!r.extensions.empty())
            sub += " · " + joinExts(r.extensions);
        if (!r.namePattern.empty())
            sub += " · " + r.namePattern;
        ruleItems.push_back(Json::Object {
            {"id", r.id},
            {"title", r.name},
            {"subtitle", sub},
            {"badge", r.enabled ? (zh ? "已启用" : "On") : (zh ? "已停用" : "Off")},
            {"actions", Json::Array {
                Json(Json::Object {{"id", "toggle_rule"}, {"icon", r.enabled ? "ph:toggle-right" : "ph:toggle-left"}, {"tooltip", zh ? "启用 / 停用" : "Enable / Disable"}}),
                Json(Json::Object {{"id", "delete_rule"}, {"icon", "ph:trash"}, {"tooltip", zh ? "删除规则" : "Delete rule"}}),
            }},
        });
    }
    children.push_back(Json::Object {
        {"type", "list"},
        {"id", "rules_list"},
        {"fill", true},
        {"items", Json(std::move(ruleItems))},
    });

    if (!undoHistory.empty()) {
        const UndoBatch& latest = undoHistory.back();
        children.push_back(Json::Object {
            {"type", "text"},
            {"tone", "muted"},
            {"text", zh ? ("最近一次整理：" + formatStamp(latest.timestampSec) + "，移动了 " + std::to_string(latest.moves.size()) + " 个文件（共保留 " + std::to_string(undoHistory.size()) + " 批可撤销记录）")
                        : ("Last organize: " + formatStamp(latest.timestampSec) + ", " + std::to_string(latest.moves.size()) + " files (" + std::to_string(undoHistory.size()) + " undo batches kept)")},
        });
    }

    return children;
}

std::string backupTitle(const BackupInfo& backup)
{
    // listLayoutBackups validates layout-YYYYMMDD-HHMMSS[-n].
    const auto& id = backup.name;
    if (id.size() < 22)
        return id;
    return id.substr(7, 4) + "-" + id.substr(11, 2) + "-" + id.substr(13, 2) + "  "
        + id.substr(16, 2) + ":" + id.substr(18, 2) + ":" + id.substr(20, 2)
        + (id.size() > 23 ? "  #" + id.substr(23) : "");
}

Json::Array buildBackupsTab(const LayoutState& layout, const ManagerState& ui, const std::vector<BackupInfo>& backups, Lang lang, Json::Object& values)
{
    const bool zh = lang != Lang::En;

    values["global_privacy"] = layout.privacyMode;
    values["external_folders"] = layout.externalFolders;
    values["box_opacity"] = std::clamp(ui.boxOpacityPct, 0, 100);
    values["box_blur"] = std::clamp(ui.boxBlurPct, 0, 100);
    values["edge_expand_delay"] = std::clamp(ui.edgeExpandDelayMs, 0, 2000);
    values["edge_collapse_delay"] = std::clamp(ui.edgeCollapseDelayMs, 0, 3000);

    Json::Array children;
    if (ui.panel == "delete_backup" && ui.pendingDeletion) {
        const auto& backup = *ui.pendingDeletion;
        children.push_back(Json::Object {
            {"type", "card"},
            {"title", tr(lang, "将这份备份移到回收站？", "將這份備份移到資源回收筒？", "Move this backup to the Recycle Bin?")},
            {"children", Json::Array {
                Json::Object {{"type", "text"}, {"text", backupTitle(backup)}},
                Json::Object {{"type", "text"}, {"tone", "muted"},
                    {"text", tr(lang, "当前布局、盒内文件和其他备份都会保留。", "目前的配置、盒內檔案和其他備份都會保留。",
                        "Your current layout, files and other backups will stay in place.")}},
                Json::Object {{"type", "row"}, {"spacing", 8}, {"children", Json::Array {
                    Json::Object {{"type", "spacer"}, {"fill", true}},
                    makeBtn("cancel_panel", tr(lang, "取消", "取消", "Cancel")),
                    makeBtn("recycle_backup", tr(lang, "移到回收站", "移到資源回收筒", "Move to Recycle Bin"), "ph:trash", "danger"),
                }}},
            }},
        });
        children.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
        return children;
    }
    children.push_back(Json::Object {
        {"type", "card"},
        {"children", Json::Array {
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "背景不透明度", "背景不透明度", "Background opacity")},
                {"control", Json::Object {
                    {"type", "slider"}, {"id", "box_opacity"},
                    {"min", 0}, {"max", 100}, {"step", 1}, {"unit", "%"}, {"live", true},
                }}}),
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "壁纸模糊强度", "桌布模糊強度", "Wallpaper blur")},
                {"control", Json::Object {
                    {"type", "slider"}, {"id", "box_blur"},
                    {"min", 0}, {"max", 100}, {"step", 5}, {"unit", "%"}, {"live", true},
                }}}),
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "贴边胶囊悬停展开", "貼邊膠囊懸停展開", "Edge capsule hover-open")},
                {"description", tr(lang, "0 为碰上立刻展开；点击或拖文件始终立刻展开",
                    "0 為碰上立刻展開；點擊或拖曳檔案始終立刻展開",
                    "0 opens right away; click or drop opens at once")},
                {"control", Json::Object {
                    {"type", "slider"}, {"id", "edge_expand_delay"},
                    {"min", 0}, {"max", 2000}, {"step", 50}, {"unit", "ms"},
                }}}),
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "离开贴边盒子收起", "離開貼邊盒子收起", "Edge capsule leave-close")},
                {"description", tr(lang, "移出贴边盒子后多久收回边缘；0 为立刻收起",
                    "移出貼邊盒子後多久收回邊緣；0 為立刻收起",
                    "Delay after leaving an edge box (0 = immediate)")},
                {"control", Json::Object {
                    {"type", "slider"}, {"id", "edge_collapse_delay"},
                    {"min", 0}, {"max", 3000}, {"step", 50}, {"unit", "ms"},
                }}}),
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "用文件管理器打开子文件夹", "用檔案管理員開啟子資料夾", "Open subfolders in file manager")},
                {"description", tr(lang, "双击或按 Enter 时，盒子留在原处", "雙擊或按 Enter 時，盒子留在原處",
                    "Applies to double-click and Enter")},
                {"control", Json::Object {{"type", "toggle"}, {"id", "external_folders"}}}}),
            Json(Json::Object {{"type", "settingRow"},
                {"title", tr(lang, "隐私遮蔽", "隱私遮蔽", "Privacy shield")},
                {"description", tr(lang, "隐藏所有盒子里的文件名和缩略图", "隱藏所有盒子中的檔名和縮圖", "Hide filenames and thumbnails in all boxes")},
                {"control", Json::Object {{"type", "toggle"}, {"id", "global_privacy"}}}}),
        }},
    });

    if (!layout.nativeDesktop) {
        children.insert(children.begin(), Json::Object {
            {"type", "banner"}, {"tone", "info"},
            {"title", layout.hideDesktopIcons
                ? (zh ? "旧布局隐藏了回收站和此电脑" : "Classic mode hides Recycle Bin and This PC")
                : (zh ? "按类型收纳前，先切换到原生桌面" : "Use the Windows desktop to organize by category")},
            {"text", zh ? "切换会备份布局，按 Windows 设置显示图标。分类盒改为显示收纳目录，文件留在原处。"
                        : "Switching backs up your layout and uses Windows icon settings. Category boxes show storage folders. Files stay in place."},
            {"action", makeBtn("use_native_desktop", zh ? "切换到原生桌面" : "Switch desktop", "ph:desktop")},
        });
    }
    children.push_back(Json::Object {
        {"type", "row"},
        {"spacing", 8},
        {"children", Json::Array {
            makeBtn("create_backup", tr(lang, "备份当前布局", "備份目前配置", "Back up layout"), "ph:floppy-disk", "primary"),
            makeBtn("reset_layout", tr(lang, "恢复默认布局", "還原預設配置", "Reset layout"), "ph:arrow-counter-clockwise"),
            Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
        }},
    });

    if (backups.empty()) {
        children.push_back(Json::Object {
            {"type", "empty"},
            {"icon", "ph:clock-counter-clockwise"},
            {"title", zh ? "还没有布局备份" : "No layout backups yet"},
            {"text", zh ? "调整好盒子位置后，点上方按钮存一份快照，重排或换屏后一键恢复" : "Save a snapshot once your boxes are arranged so you can restore anytime"},
        });
        children.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
    } else {
        Json::Array items;
        for (const BackupInfo& bi : backups) {
            items.push_back(Json::Object {
                {"id", bi.name},
                {"title", backupTitle(bi)},
                {"subtitle", std::to_string(bi.boxCount) + tr(lang, " 个盒子", " 個盒子", bi.boxCount == 1 ? " box" : " boxes")},
                {"actions", Json::Array {
                    Json(Json::Object {{"id", "restore_backup"}, {"icon", "ph:arrow-counter-clockwise"}, {"tooltip", tr(lang, "恢复此备份", "還原此備份", "Restore this backup")}}),
                    Json(Json::Object {{"id", "delete_backup"}, {"icon", "ph:trash"},
                        {"tooltip", tr(lang, "删除此备份…", "刪除此備份…", "Delete this backup…")}}),
                }},
            });
        }
        children.push_back(Json::Object {{"type", "list"}, {"id", "backups_list"}, {"fill", true}, {"items", Json(std::move(items))}});
    }

    return children;
}

std::string joinApps(const std::vector<std::string>& apps, bool zh)
{
    std::string out;
    for (std::size_t i = 0; i < apps.size(); ++i) {
        if (i) out += zh ? "、" : ", ";
        out += apps[i];
    }
    return out;
}

Json buildConflictBanner(const ConflictReport& conflicts, Lang lang, bool inWelcome)
{
    const bool zh = lang != Lang::En;
    if (!conflicts.thirdPartyApps.empty()) {
        const std::string names = joinApps(conflicts.thirdPartyApps, zh);
        Json::Object o {
            {"type", "banner"},
            {"tone", "warn"},
            {"text", tr(lang, "为避免盒子重叠或双击冲突，请先退出", "為避免盒子重疊或雙擊衝突，請先退出",
                "To avoid overlaps and double-click conflicts, close ") + names + (zh ? "。" : ".")},
            {"action", makeBtn(inWelcome ? "welcome_takeover" : "recheck_conflicts",
                           tr(lang, "重新检测", "重新偵測", "Re-check"), "ph:arrows-clockwise")},
        };
        return Json(std::move(o));
    }
    if (conflicts.winShunFolderMenuDblClick) {
        Json::Object o {
            {"type", "banner"},
            {"tone", "warn"},
            {"title", zh ? "检测到双击桌面手势冲突" : "Desktop Double-Click Gesture Overlap"},
            {"text", zh ? "你同时开启了 Win顺「双击桌面弹出文件夹菜单」与本插件「双击桌面空白处隐藏全部」。建议把 Win顺 文件夹菜单改为中键，或点击右侧按钮关闭本插件的双击清屏。"
                        : "Both WinShun's Desktop Folder Menu and Desktop Boxes' double-click hide are set to double-click. Switch WinShun's Folder Menu to middle-click, or turn off double-click hide here."},
            {"action", makeBtn(inWelcome ? "welcome_disable_dblclick" : "disable_dblclick_hide",
                           zh ? "关闭本插件双击清屏" : "Disable Double-Click Hide")},
        };
        return Json(std::move(o));
    }
    return Json();
}

} // namespace

Json buildManagerWindow(const LayoutState& layout, const ManagerState& ui,
    const std::vector<UndoBatch>& undoHistory, const std::vector<BackupInfo>& backups,
    Lang lang, const ConflictReport& conflicts)
{
    const bool zh = lang != Lang::En;
    Json::Array body;
    // Updates merge into the live form. Its selected tab takes precedence
    // over the tab node's initial "current" value.
    Json::Object values {{"main_tabs", ui.activeTab}};

    if (conflicts.any() && ui.panel != "delete_backup" && ui.panel != "storage" && ui.noticeText.empty()) {
        body.push_back(buildConflictBanner(conflicts, lang, false));
    }
    if (!ui.noticeText.empty() && ui.panel != "storage") {
        body.push_back(Json::Object {
            {"type", "banner"},
            {"tone", ui.noticeTone.empty() ? "ok" : ui.noticeTone},
            {"text", ui.noticeText},
        });
    }

    body.push_back(Json::Object {
        {"type", "tabs"},
        {"id", "main_tabs"},
        {"fill", true},
        {"current", ui.activeTab},
        {"tabs", Json::Array {
            Json(Json::Object {{"id", "boxes"}, {"title", zh ? "桌面盒子" : "Boxes"}, {"body", Json(buildBoxesTab(layout, ui, lang, values))}}),
            Json(Json::Object {{"id", "organize"}, {"title", tr(lang, "自动整理", "自動整理", "Auto-Organize")}, {"body", Json(buildOrganizeTab(layout, ui, undoHistory, lang, values))}}),
            Json(Json::Object {{"id", "backups"}, {"title", tr(lang, "显示与备份", "顯示與備份", "Display & Backups")}, {"body", Json(buildBackupsTab(layout, ui, backups, lang, values))}}),
        }},
    });

    const std::string footer = std::to_string(layout.boxes.size()) + tr(lang,
        " 个盒子 · 真实文件夹优先，不锁文件、不注入资源管理器",
        " 個盒子 · 使用真實資料夾，不鎖定檔案、不注入檔案總管",
        layout.boxes.size() == 1 ? " box · Real folders first, zero Explorer injection"
                                 : " boxes · Real folders first, zero Explorer injection");

    return Json(Json::Object {
        {"id", "main"},
        {"title", zh ? "桌面盒子" : "Desktop Boxes"},
        {"icon", "ph:squares-four"},
        {"width", 660},
        {"height", 580},
        {"minWidth", 500},
        {"minHeight", 460},
        {"scrollable", true},
        {"body", Json(std::move(body))},
        {"values", Json(std::move(values))},
        {"footer", Json::Object {{"text", footer}}},
    });
}

Json buildNoteEditorWindow(const ManagerState& ui, Lang lang)
{
    const bool zh = lang != Lang::En;
    return Json(Json::Object {
        {"id", "note"},
        {"title", ui.editingNoteTitle.empty() ? (zh ? "随手记" : "Quick Note") : ui.editingNoteTitle},
        {"icon", "ph:note-pencil"},
        {"width", 520},
        {"height", 420},
        {"minWidth", 360},
        {"minHeight", 300},
        {"scrollable", false},
        {"body", Json::Array {
            Json(Json::Object {
                {"type", "textarea"},
                {"id", "note_content"},
                {"label", zh ? "内容（纯本地 Markdown 文件）" : "Content (plain local Markdown file)"},
                {"placeholder", zh ? "写下待办、临时片段或备忘…" : "Write tasks, snippets, or reminders…"},
                {"rows", 14},
                {"fill", true},
            }),
        }},
        {"values", Json::Object {{"note_content", ui.editingNoteText}}},
        {"focus", "note_content"},
        {"shortcuts", Json::Array {Json(Json::Object {{"id", "save_note"}, {"sequence", "Ctrl+S"}})}},
        {"footer", Json::Object {
            {"text", zh ? "Ctrl+S 保存" : "Ctrl+S to save"},
            {"actions", Json::Array {
                Json(Json::Object {{"type", "button"}, {"text", zh ? "关闭" : "Close"}, {"close", true}}),
                makeBtn("save_note", zh ? "保存" : "Save", "ph:check", "primary"),
            }},
        }},
    });
}

Json buildRenameWindow(const ManagerState& ui, Lang lang)
{
    const bool zh = lang != Lang::En;
    const bool isTab = ui.renameKind == "tab";
    return Json(Json::Object {
        {"id", "rename"},
        {"title", isTab ? (zh ? "重命名标签页" : "Rename Tab") : (zh ? "重命名文件 / 文件夹" : "Rename File / Folder")},
        {"icon", "ph:pencil-simple"},
        {"width", 420},
        {"height", 190},
        {"minWidth", 340},
        {"minHeight", 175},
        {"scrollable", false},
        {"body", Json::Array {
            Json(Json::Object {
                {"type", "input"},
                {"id", "rename_value"},
                {"label", isTab ? (zh ? "标签页名称" : "Tab title") : (zh ? "新名称（不能包含 \\ / : * ? \" < > |）" : "New name (cannot contain \\ / : * ? \" < > |)")},
                {"placeholder", ui.renameInitial},
            }),
            Json(Json::Object {{"type", "spacer"}, {"fill", true}}),
        }},
        {"values", Json::Object {{"rename_value", ui.renameInitial}}},
        {"focus", "rename_value"},
        {"footer", Json::Object {
            {"text", zh ? "按 Enter 确认，Esc 取消" : "Enter to confirm, Esc to cancel"},
            {"actions", Json::Array {
                Json(Json::Object {{"type", "button"}, {"text", zh ? "取消" : "Cancel"}, {"close", true}}),
                makeBtn("confirm_rename", zh ? "确定" : "Rename", "ph:check", "primary"),
            }},
        }},
    });
}

Json buildWelcomeWindow(const ConflictReport& conflicts, bool doubleClickHide, Lang lang, bool native)
{
    const bool zh = lang != Lang::En;
    Json::Array body;

    if (conflicts.any()) {
        body.push_back(buildConflictBanner(conflicts, lang, true));
    } else {
        body.push_back(Json::Object {
            {"type", "banner"},
            {"tone", "ok"},
            {"title", !native ? (zh ? "正在使用原有布局" : "Using the classic layout")
                         : zh ? "盒外图标由 Windows 管理" : "Windows manages icons outside your boxes"},
            {"text", !native ? (zh ? "在「显示与备份」中切换到原生桌面，可保留布局且不移动文件。" : "Switch to the Windows desktop under Display & Backups without moving files.")
                        : zh ? "拖入分类盒会移动文件，按住 Ctrl 拖入可复制。管理窗口可预览收纳、选择收纳位置。"
                        : "Drop files into category boxes to move them. Hold Ctrl to copy. Preview moves or choose Storage in the manager."},
        });
    }

    body.push_back(Json::Object {
        {"type", "card"},
        {"title", zh ? "5 条最顺手的技巧" : "5 Quick Tips"},
        {"children", Json::Array {
            Json(Json::Object {
                {"type", "kv"},
                {"items", Json::Array {
                    Json(Json::Object {
                        {"label", native ? (zh ? "查看盒子下的图标" : "Reveal icons") : (zh ? "双击桌面空白处" : "Double-click desktop")},
                        {"value", native ? (zh ? "从托盘菜单隐藏全部盒子，再次选择即可恢复。也可以设置隐藏快捷键。"
                                               : "Toggle boxes from the tray.")
                                : doubleClickHide
                                ? (zh ? "隐藏全部盒子，再双击恢复"
                                      : "Hide all boxes. Double-click again to restore.")
                                : (zh ? "当前已关闭，可在盒子右键「桌面设置」里随时开启"
                                      : "Currently off — enable anytime in Box Menu › Desktop Settings")},
                    }),
                    Json(Json::Object {
                        {"label", zh ? "标签与排列" : "Tabs & layout"},
                        {"value", zh ? "拖到另一盒子的标题栏合并，拖出标签拆分。左右拖标签排序，悬停看全名。拖盒子时按住 Shift 贴齐，Alt 自由摆放"
                                     : "Drag onto a header to merge or out to split. Drag tabs to reorder, hover for names. Hold Shift for no gap or Alt to move freely."},
                    }),
                    Json(Json::Object {
                        {"label", zh ? "贴边胶囊与隐私" : "Capsule & privacy"},
                        {"value", zh ? "右键盒子「外观与行为」可开贴边自动收起胶囊与卡片点缀色；Win+Alt+P 一键投屏隐私遮蔽"
                                     : "Win+Alt+P masks box contents."},
                    }),
                    Json(Json::Object {
                        {"label", zh ? "速览与拼音筛选" : "Peek & Pinyin filter"},
                        {"value", zh ? "全屏工作时按 Win+Alt+Space 把盒子浮到最前，点进盒子直接打拼音/字母即时筛选"
                                     : "Win+Alt+Space shows boxes."},
                    }),
                    Json(Json::Object {
                        {"label", zh ? "盒内文件操作" : "Rename"},
                        {"value", zh ? "支持 Ctrl+C / Ctrl+V 复制粘贴文件、F2 重命名、Del 移入回收站，右键直达新建、终端与回收站"
                                     : "F2 renames a file in place."},
                    }),
                }},
            }),
        }},
    });

    return Json(Json::Object {
        {"id", "welcome"},
        {"title", zh ? "欢迎使用桌面盒子" : "Desktop Boxes"},
        {"icon", "ph:squares-four"},
        {"width", 580},
        {"height", conflicts.any() ? 515 : 475},
        {"minWidth", 480},
        {"minHeight", 420},
        {"scrollable", true},
        {"body", Json(std::move(body))},
        {"footer", Json::Object {
            {"text", zh ? "可在「桌面设置」重看" : "See Desktop Settings"},
            {"actions", Json::Array {
                makeBtn("welcome_open_manager", zh ? "管理盒子与规则…" : "Manage Boxes…"),
                Json(Json::Object {{"type", "button"}, {"text", zh ? "开始使用" : "Get Started"}, {"variant", "primary"}, {"close", true}}),
            }},
        }},
    });
}

} // namespace deskbox
