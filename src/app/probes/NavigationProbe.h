#pragma once

class QQmlEngine;
class QDir;
class QQuickWindow;
class QString;

namespace ws { class SettingsEditor; class Updater; }

namespace ws::preview {
// The note over rows that are guesses (--approximate-note): the search window's
// and the dialog bar's; writes approximate-note.json and its pictures.
bool checkApproximateNote(QQmlEngine* engine, const QDir& output);
// The 插件库 tab with only the offline setup's list (--plugin-offline-gallery
// --offline-library <folder>), and each plugin of it installed from its package.
bool checkPluginOfflineGallery(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& library);
// Opening a plugin's card from a scrolled 插件库 or 已安装 grid and going back
// (via 返回插件库 / 全部插件 or navigateBack) returns to the previous scroll
// position (--plugin-detail-scroll, GitHub #830).
bool checkPluginDetailScroll(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// Production QML/controller checks on isolated data and non-activating,
// offscreen windows. No global key injection or clipboard writes.
bool checkNavigationWorkflows(QQmlEngine* engine, const QDir& output);
// The search window on the same files, the first row the keyboard's and
// the third under the pointer, in the --style and scheme given: how the two
// read on real rows (--row-states, GitHub #474); writes row-states.png.
bool checkRowStatesPoster(QQmlEngine* engine, const QDir& output);
bool checkRowsHold(QQmlEngine* engine, const QDir& output);
bool checkNavigationSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
bool checkSearchExperience(QQmlEngine* engine, const QDir& output);
bool checkDialogRuleSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& fixture);
// The 捐赠 button moved to the 拾穗计划 page and back (GitHub #402).
bool checkDonatePlace(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// A work new on the 拾穗计划 page told of once, as the settings window opens
// (NewWorkDialog, --gleaning-announce).
bool checkGleaningAnnounce(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// The update dialog after a failed install (--update-failed): blocked here
// (security software) and a package that did not check out, each with its
// words, 打开下载页 and 重试, the buttons in one row inside the card.
bool checkUpdateFailed(QQuickWindow* window, Updater* updater, const QDir& output);
// The update dialog across its active install stages (--update-stages):
// downloading, verifying, plugins, installing — busy dots, progress bar,
// stage-specific button text without download glyph, and bounds inside card.
bool checkUpdateStages(QQuickWindow* window, Updater* updater, const QDir& output);
// The search panel's list and gallery show 打开过 and 空文件/空文件夹 tags inside
// the name column and gallery tiles, and OpenWithProgram marks rows opened
// (--panel-opened-tag); writes panel-opened-*.png and panel-opened-tag.json.
bool checkPanelOpenedTag(QQmlEngine* engine, const QDir& output);
// GitHub #841: changing the sort in the search panel (list, gallery, keyword
// mode, or after a startPath handover) or compact box selects row 0 and scrolls
// to the top instead of following a previous row into the middle of the list.
bool checkPanelSortSelection(QQmlEngine* engine, const QDir& output);
}
