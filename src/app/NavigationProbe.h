#pragma once

class QQmlEngine;
class QDir;
class QQuickWindow;
class QString;

namespace ws { class SettingsEditor; class Updater; }

namespace ws::preview {
bool checkPureSearch(QQmlEngine* engine, const QDir& output);
// The note over rows that are guesses (--approximate-note): the search window's
// and the dialog bar's; writes approximate-note.json and its pictures.
bool checkApproximateNote(QQmlEngine* engine, const QDir& output);
// Two-line results as drawn, in the box typed into a folder and in the
// launcher: a name's gap to its folder smaller than the gap to the next
// result, measured on the rendered ink (GitHub #245).
bool checkResultRowSpacing(QQmlEngine* engine, const QDir& output);
bool checkPluginReviewSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
bool checkPluginGallerySettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// The 插件库 tab with only the offline setup's list (--plugin-offline-gallery
// --offline-library <folder>), and each plugin of it installed from its package.
bool checkPluginOfflineGallery(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& library);
// Production QML/controller checks on isolated data and non-activating,
// offscreen windows. No global key injection or clipboard writes.
bool checkNavigationWorkflows(QQmlEngine* engine, const QDir& output, bool flipped);
// 打开即直达 (--letter-jump-open, GitHub #494/#508): the clipboard, the launcher
// and the dialog bar opening with the letters, on the same terms; writes
// letter-jump-open.json.
bool checkLetterJumpOnOpen(QQmlEngine* engine, const QDir& output);
// Its three rows in the settings window (--letter-jump-open-settings).
bool checkLetterJumpOnOpenSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// The panel's 名称 filter on a believable folder of office files, for the
// release poster (--name-filter-poster); writes name-filter-poster.png.
bool checkNameFilterPoster(QQmlEngine* engine, const QDir& output);
// The search window on the same files, the first row the keyboard's and
// the third under the pointer, in the --style and scheme given: how the two
// read on real rows (--row-states, GitHub #474); writes row-states.png.
bool checkRowStatesPoster(QQmlEngine* engine, const QDir& output);
// The keys for a row go to the one under the pointer when the mouse moved
// there after the keyboard last did (--pointer-row-keys): the search window,
// its panel, the clipboard and the dialog bar; writes pointer-row-keys.json.
bool checkPointerRowKeys(QQmlEngine* engine, const QDir& output);
bool checkNavigationSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
bool checkOptimizationSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
bool checkClipboardAlignment(QQmlEngine* engine, const QDir& output, bool flipped);
bool checkSearchExperience(QQmlEngine* engine, const QDir& output);
// 自动刷新结果 (--live-refresh): the production search window over a started
// index; files added or removed while it is open show in the list by
// themselves only with the setting on, the chosen row stays chosen, and a
// shut window is left alone; writes live-refresh.json and live-refresh.png.
bool checkLiveRefresh(QQmlEngine* engine, const QDir& output);
// What it costs (--live-refresh-stress): a million files in the index and a
// writer taking the lock a hundred times a second, with the setting off and
// on: searches made, CPU spent, the longest the window waited.
bool checkLiveRefreshStress(QQmlEngine* engine, const QDir& output);
bool checkSearchExperienceSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// A plugin's 使用说明 as it is read (--plugin-readme-reading [--readme <file>]):
// laid out by ReadingStyle, text under the scroll bar's drag wherever it goes,
// and every frame of a wheel's glide on the same device-pixel phase.
bool checkPluginReadmeReading(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& readme);
bool checkLogoPositionSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
bool checkDialogRuleSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& fixture);
// The 捐赠 button moved to the 拾穗计划 page and back (GitHub #402).
bool checkDonatePlace(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// The 新 for a work the 拾穗计划 page has not shown: the badge in the settings'
// list, taken off and moved to the work's card, with a pulse, when the page is
// opened (--gleaning-new).
bool checkGleaningNew(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// A work new on the 拾穗计划 page told of once, as the settings window opens
// (NewWorkDialog, --gleaning-announce).
bool checkGleaningAnnounce(QQuickWindow* window, SettingsEditor* editor, const QDir& output);
// The update dialog after a failed install (--update-failed): blocked here
// (security software) and a package that did not check out, each with its
// words, 打开下载页 and 重试, the buttons in one row inside the card.
bool checkUpdateFailed(QQuickWindow* window, Updater* updater, const QDir& output);
}
