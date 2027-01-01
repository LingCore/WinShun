#include "PluginGallery.h"

#include "Version.h"
#include "Catalog.h"
#include "FileIconProvider.h"
#include "Host.h"
#include "PluginReadme.h"
#include "PluginSettings.h"
#include "PluginUpdates.h"
#include "Programs.h"
#include "Settings.h"
#include "SettingsMatch.h"
#include "platform/Http.h"
#include "platform/Shell.h"

#include <QCollator>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QPointer>
#include <QSaveFile>
#include <QStyleHints>
#include <QThreadPool>

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <climits>

using namespace Qt::StringLiterals;

namespace ws {

namespace gallery = plugin::gallery;

namespace {

constexpr qint64 kStaleMs = 10 * 60 * 1000; // the tab opened again after this long: the list fetched again
constexpr int kListTimeoutMs = 15000; // each step's (see http::get)
constexpr int kPackageTimeoutMs = 30000;

// WinHTTP, as the update check has it: the system's proxy settings.
gallery::Fetcher webFetcher(int timeoutMs)
{
    return [timeoutMs](const QString& url, qint64 maxBytes, const gallery::Progress& progress) {
        http::Response r = http::get(url, {}, timeoutMs, maxBytes, http::Session::Own, progress);
        return gallery::Fetched {r.status, std::move(r.body), r.error};
    };
}

bool darkMode()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

// A plugin's page as the list gives it, if it is one to offer 主页 for: an
// address of the web, else none. What 主页 opens is handed to the shell as
// it is (shell::openUrl), which starts a program as readily as a page.
QString offeredHomepage(const QString& homepage)
{
    return readme::webLink(homepage) ? homepage : QString();
}

// What a plugin may do that matters most: go online, take connections from
// the network, write files, start programs, run as administrator.
bool risky(plugin::Permission p)
{
    return p == plugin::Permission::Network || p == plugin::Permission::NetworkListen || p == plugin::Permission::FilesWrite
        || p == plugin::Permission::Processes || p == plugin::Permission::Elevated;
}

} // namespace

// ---- the rows -------------------------------------------------------------------

int PluginGalleryModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant PluginGalleryModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rows.size()))
        return {};
    const Row& r = m_rows[static_cast<std::size_t>(index.row())];
    switch (role) {
    case IdRole: return r.id;
    case NameRole: return r.name;
    case DescriptionRole: return r.description;
    case ReviewLabelRole: return r.reviewLabel;
    case UnreviewedRole: return r.unreviewed;
    case AuthorRole: return r.author;
    case HomepageRole: return r.homepage;
    case VersionRole: return r.version;
    case IconRole: return r.icon;
    case KeywordsRole: return r.keywords;
    case PermissionsRole: return r.permissions;
    case NeedsRole: return r.needs;
    case NeedsMissingRole: return r.needsMissing;
    case StageRole: return r.stage;
    case InstalledVersionRole: return r.installedVersion;
    case MinWinShunRole: return r.minWinShun;
    case BusyRole: return r.busy;
    case ProgressRole: return r.progress;
    case ProblemRole: return r.problem;
    case ShownRole: return r.shown;
    case StagedRole: return r.staged;
    case MorePermissionsRole: return r.morePermissions;
    case HasReadmeRole: return r.hasReadme;
    case ReadmeBusyRole: return r.readmeBusy;
    case HasNotesRole: return r.hasNotes;
    case InstalledRole: return r.installed;
    case PluginEnabledRole: return r.pluginEnabled;
    case SettingsWindowRole: return r.settingsWindow;
    case HiddenRole: return r.hidden;
    case InstallsRole: return r.installs;
    case InstallCountRole: return r.installCount;
    case OfficialRole: return plugin::officialPluginId(r.id);
    case ClosedSourceRole: return r.closedSource;
    case PricingModelRole: return r.pricingModel;
    case PaidRole: return r.paid;
    case PricingTagRole: return r.pricingTag;
    case PricingTipRole: return r.pricingTip;
    case PricingSummaryRole: return r.pricingSummary;
    case PurchaseUrlRole: return r.purchaseUrl;
    case SponsorUrlRole: return r.sponsorUrl;
    case PricingUpgradeRole: return r.pricingUpgrade;
    }
    return {};
}

QHash<int, QByteArray> PluginGalleryModel::roleNames() const
{
    // Not "state" (an Item's own) nor "enabled": the delegates' required properties take these names.
    return {{IdRole, "pluginId"}, {NameRole, "name"}, {DescriptionRole, "description"}, {AuthorRole, "author"}, {HomepageRole, "homepage"}, {VersionRole, "version"},
        {IconRole, "icon"}, {KeywordsRole, "keywords"}, {PermissionsRole, "permissions"}, {NeedsRole, "needs"}, {NeedsMissingRole, "needsMissing"},
        {StageRole, "stage"}, {InstalledVersionRole, "installedVersion"}, {MinWinShunRole, "minWinShun"}, {BusyRole, "busy"},
        {ProgressRole, "progress"}, {ProblemRole, "problem"}, {ShownRole, "shown"}, {StagedRole, "staged"},
        {MorePermissionsRole, "morePermissions"}, {HasReadmeRole, "hasReadme"}, {ReadmeBusyRole, "readmeBusy"}, {HasNotesRole, "hasNotes"},
        {InstalledRole, "installed"}, {PluginEnabledRole, "pluginEnabled"}, {SettingsWindowRole, "settingsWindow"},
        {ReviewLabelRole, "reviewLabel"}, {UnreviewedRole, "unreviewed"}, {HiddenRole, "hidden"}, {InstallsRole, "installs"}, {InstallCountRole, "installCount"},
        {OfficialRole, "official"}, {ClosedSourceRole, "closedSource"}, {PricingModelRole, "pricingModel"}, {PaidRole, "paid"},
        {PricingTagRole, "pricingTag"}, {PricingTipRole, "pricingTip"}, {PricingSummaryRole, "pricingSummary"},
        {PurchaseUrlRole, "purchaseUrl"}, {SponsorUrlRole, "sponsorUrl"}, {PricingUpgradeRole, "pricingUpgrade"}};
}

void PluginGalleryModel::setRows(std::vector<Row> rows)
{
    if (rows.size() != m_rows.size()) {
        beginResetModel();
        m_rows = std::move(rows);
        endResetModel();
        return;
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        Row& old = m_rows[i];
        Row& now = rows[i];
        if (old == now)
            continue;
        QList<int> roles;
        const auto differs = [&](bool changed, Role role) {
            if (changed)
                roles.push_back(role);
        };
        differs(old.id != now.id, IdRole);
        differs(old.name != now.name, NameRole);
        differs(old.description != now.description, DescriptionRole);
        differs(old.reviewLabel != now.reviewLabel, ReviewLabelRole);
        differs(old.unreviewed != now.unreviewed, UnreviewedRole);
        differs(old.author != now.author, AuthorRole);
        differs(old.homepage != now.homepage, HomepageRole);
        differs(old.version != now.version, VersionRole);
        differs(old.icon != now.icon, IconRole);
        differs(old.keywords != now.keywords, KeywordsRole);
        differs(old.permissions != now.permissions, PermissionsRole);
        differs(old.needs != now.needs, NeedsRole);
        differs(old.needsMissing != now.needsMissing, NeedsMissingRole);
        differs(old.stage != now.stage, StageRole);
        differs(old.installedVersion != now.installedVersion, InstalledVersionRole);
        differs(old.minWinShun != now.minWinShun, MinWinShunRole);
        differs(old.busy != now.busy, BusyRole);
        differs(old.progress != now.progress, ProgressRole);
        differs(old.problem != now.problem, ProblemRole);
        differs(old.shown != now.shown, ShownRole);
        differs(old.staged != now.staged, StagedRole);
        differs(old.morePermissions != now.morePermissions, MorePermissionsRole);
        differs(old.hasReadme != now.hasReadme, HasReadmeRole);
        differs(old.readmeBusy != now.readmeBusy, ReadmeBusyRole);
        differs(old.hasNotes != now.hasNotes, HasNotesRole);
        differs(old.installed != now.installed, InstalledRole);
        differs(old.pluginEnabled != now.pluginEnabled, PluginEnabledRole);
        differs(old.settingsWindow != now.settingsWindow, SettingsWindowRole);
        differs(old.hidden != now.hidden, HiddenRole);
        differs(old.installs != now.installs, InstallsRole);
        differs(old.installCount != now.installCount, InstallCountRole);
        differs(plugin::officialPluginId(old.id) != plugin::officialPluginId(now.id), OfficialRole);
        differs(old.closedSource != now.closedSource, ClosedSourceRole);
        differs(old.pricingModel != now.pricingModel, PricingModelRole);
        differs(old.paid != now.paid, PaidRole);
        differs(old.pricingTag != now.pricingTag, PricingTagRole);
        differs(old.pricingTip != now.pricingTip, PricingTipRole);
        differs(old.pricingSummary != now.pricingSummary, PricingSummaryRole);
        differs(old.purchaseUrl != now.purchaseUrl, PurchaseUrlRole);
        differs(old.sponsorUrl != now.sponsorUrl, SponsorUrlRole);
        differs(old.pricingUpgrade != now.pricingUpgrade, PricingUpgradeRole);
        old = std::move(now);
        const QModelIndex at = index(static_cast<int>(i));
        if (!roles.isEmpty())
            emit dataChanged(at, at, roles);
    }
}

void PluginGalleryModel::setProgress(const QString& id, double progress)
{
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        if (m_rows[i].id != id || m_rows[i].progress == progress)
            continue;
        m_rows[i].progress = progress;
        const QModelIndex at = index(static_cast<int>(i));
        emit dataChanged(at, at, {ProgressRole});
    }
}

// ---- the tab's view-model ---------------------------------------------------------

struct PluginGallery::Download {
    PluginSettings::LibraryNotice notice;
    bool enableAfterInstall = false;
    bool bulk = false; // 全部更新's: put over the installed one without a question
    int status = 0;
    unsigned long error = 0;
    gallery::Problem check = gallery::Problem::None;
    QString path; // the package, checked, in a temporary file
    QString saveError;
};

PluginGallery::PluginGallery(PluginSettings* settings)
    : QObject(settings)
    , m_settings(settings)
{
}

PluginGallery::~PluginGallery()
{
    if (m_cancel)
        m_cancel->store(true); // its result, should it still come, is let go of (its file removed)
}

QString PluginGallery::source() const
{
    const QString given = qEnvironmentVariable("WINSHUN_PLUGIN_INDEX");
    return given.isEmpty() ? QString(gallery::kIndexUrl) : given;
}

bool PluginGallery::keeping() const
{
    return !m_preview && source() == gallery::kIndexUrl;
}

void PluginGallery::ensureKeptMeta() const
{
    if (m_keptMeta)
        return;
    m_keptMeta.emplace();
    QFile file(cachePath());
    if (keeping() && file.open(QIODevice::ReadOnly)) {
        if (const std::optional<gallery::Index> kept = gallery::parse(file.read(gallery::kMaxIndexBytes), source(), nullptr)) {
            for (const gallery::Item& item : kept->items)
                m_keptMeta->insert(item.id, {item.repo, item.pricing.url, item.pricing.sponsor});
        }
    }
}

QString PluginGallery::repoOf(const QString& id) const
{
    if (m_hasIndex) {
        const gallery::Item* item = m_index.find(id);
        return item ? item->repo : QString();
    }
    ensureKeptMeta();
    return m_keptMeta->value(id).repo;
}

QString PluginGallery::purchaseUrlOf(const QString& id) const
{
    if (m_hasIndex) {
        const gallery::Item* item = m_index.find(id);
        return item ? item->pricing.url : QString();
    }
    ensureKeptMeta();
    return m_keptMeta->value(id).purchaseUrl;
}

QString PluginGallery::sponsorUrlOf(const QString& id) const
{
    if (m_hasIndex) {
        const gallery::Item* item = m_index.find(id);
        return item ? item->pricing.sponsor : QString();
    }
    ensureKeptMeta();
    return m_keptMeta->value(id).sponsorUrl;
}

QString PluginGallery::billingLabel(gallery::Billing billing)
{
    switch (billing) {
    case gallery::Billing::OneTime: return tr("永久买断");
    case gallery::Billing::Yearly: return tr("按年付费");
    case gallery::Billing::Both: return tr("买断或按年");
    case gallery::Billing::Unspecified: break;
    }
    return {};
}

QString PluginGallery::formatPricingTag(const gallery::Pricing& pricing, const QString& locale)
{
    if (!pricing.isPaid())
        return {};
    const QString price = pricing.price.pick(locale).trimmed();
    if (pricing.model == gallery::PricingModel::Freemium)
        return price.isEmpty() ? tr("含付费") : tr("含付费 · %1").arg(price);
    if (price.isEmpty()) {
        if (pricing.billing == gallery::Billing::OneTime)
            return tr("付费买断");
        if (pricing.billing == gallery::Billing::Yearly)
            return tr("按年付费");
        return tr("付费授权");
    }
    const bool simplePrice = price.size() <= 10 && !price.contains(u' ') && !price.contains(u'/');
    if (simplePrice && pricing.billing == gallery::Billing::OneTime)
        return tr("%1 买断").arg(price);
    if (simplePrice && pricing.billing == gallery::Billing::Yearly)
        return tr("%1/年").arg(price);
    return tr("付费 · %1").arg(price);
}

QString PluginGallery::formatPricingHeadline(const gallery::Pricing& pricing, const QString& locale)
{
    if (!pricing.isPaid())
        return {};
    QStringList parts;
    parts.push_back(pricing.model == gallery::PricingModel::Freemium ? tr("含付费功能") : tr("需购买授权"));
    if (const QString billing = billingLabel(pricing.billing); !billing.isEmpty())
        parts.push_back(billing);
    if (const QString price = pricing.price.pick(locale).trimmed(); !price.isEmpty())
        parts.push_back(price);
    return parts.join(u" · "_s);
}

QString PluginGallery::cachePath() const
{
    return Settings::dataDir() + u"\\plugin-index.json"_s;
}

std::optional<gallery::Index> PluginGallery::loadLocalIndex(const QString& cachePath, const QString& appDir)
{
    if (!cachePath.isEmpty()) {
        QFile file(cachePath);
        if (file.open(QIODevice::ReadOnly)) {
            if (std::optional<gallery::Index> kept = gallery::parse(file.read(gallery::kMaxIndexBytes), QString::fromUtf16(gallery::kIndexUrl), nullptr))
                return kept;
        }
    }
    if (!appDir.isEmpty()) {
        const QString offlinePath = gallery::offlineIndexPath(appDir);
        if (std::optional<gallery::Index> offline = gallery::readOffline(offlinePath, nullptr))
            return offline;
    }
    return std::nullopt;
}

QVariantList PluginGallery::findPlugins(const QString& query, int max, bool dark)
{
    QVariantList found;
    const settingsmatch::Query parsed = settingsmatch::parse(query);
    if (parsed.isEmpty() || max <= 0)
        return found;
    if (!m_preview && !m_hasIndex && !m_cacheRead) {
        readCache();
        if (!m_hasIndex)
            useOfflineList();
    }
    struct Hit {
        int score = -1;
        qint64 installs = -1;
        const PluginGalleryModel::Row* row = nullptr;
    };
    std::vector<Hit> hits;
    for (const PluginGalleryModel::Row& r : m_list.rows()) {
        if (r.installed || r.stage == u"bundled" || r.pricingModel == u"paid")
            continue;
        settingsmatch::Fields fields;
        fields.title = r.name;
        fields.description = r.description;
        QStringList kw = r.keywords;
        const QString tail = r.id.section(u'.', -1);
        if (!tail.isEmpty())
            kw.append(tail);
        for (const QString& cat : r.categories) {
            kw.append(cat);
            kw.append(categoryLabel(cat));
        }
        if (m_hasIndex) {
            if (const gallery::Item* item = m_index.find(r.id)) {
                if (!item->name.zh.isEmpty() && item->name.zh != r.name)
                    kw.append(item->name.zh);
                if (!item->name.en.isEmpty() && item->name.en != r.name)
                    kw.append(item->name.en);
                if (!item->description.zh.isEmpty() && item->description.zh != r.description)
                    fields.tip = item->description.zh;
                else if (!item->description.en.isEmpty() && item->description.en != r.description)
                    fields.tip = item->description.en;
            }
        }
        kw.removeAll(QString());
        kw.removeDuplicates();
        fields.keywords = std::move(kw);
        const settingsmatch::Match m = settingsmatch::match(parsed, fields);
        if (m.score >= 0)
            hits.push_back({m.score, r.rank.installs, &r});
    }
    std::ranges::stable_sort(hits, [](const Hit& a, const Hit& b) {
        if (a.score != b.score)
            return a.score > b.score;
        return a.installs > b.installs;
    });
    const int limit = std::min<int>(max, static_cast<int>(hits.size()));
    found.reserve(limit);
    for (int i = 0; i < limit; ++i) {
        const PluginGalleryModel::Row& r = *hits[i].row;
        QString icon = r.icon;
        if (icon.endsWith(u"/light"))
            icon = dark ? icon.chopped(6) + u"/dark"_s : icon;
        else if (icon.endsWith(u"/dark"))
            icon = dark ? icon : icon.chopped(5) + u"/light"_s;
        found.append(QVariantMap {
            {u"id"_s, r.id},
            {u"name"_s, r.name},
            {u"description"_s, r.description},
            {u"icon"_s, icon},
            {u"official"_s, plugin::officialPluginId(r.id)},
            {u"installs"_s, r.installCount},
            {u"paid"_s, r.paid},
            {u"pricingTag"_s, r.pricingTag},
        });
    }
    return found;
}

int PluginGallery::shownCount() const
{
    return static_cast<int>(std::ranges::count_if(m_list.rows(), [](const PluginGalleryModel::Row& r) { return r.shown; }));
}

void PluginGallery::setFilter(const QString& filter)
{
    if (m_filter == filter)
        return;
    m_filter = filter;
    emit filterChanged();
    rebuild();
}

void PluginGallery::setCategory(const QString& category)
{
    if (m_category == category)
        return;
    m_category = category;
    emit categoryChanged();
    rebuild();
}

void PluginGallery::setOfficialOnly(bool on)
{
    if (m_officialOnly == on)
        return;
    m_officialOnly = on;
    emit officialOnlyChanged();
    rebuild();
}

void PluginGallery::setFreeOnly(bool on)
{
    if (m_freeOnly == on)
        return;
    m_freeOnly = on;
    emit freeOnlyChanged();
    rebuild();
}

QString PluginGallery::order() const
{
    return m_settings->galleryOrder();
}

void PluginGallery::setOrder(const QString& order)
{
    if (!gallery::orderNamed(order) || order == this->order())
        return;
    m_settings->setGalleryOrder(order);
    emit orderChanged();
    rebuild();
}

// The 只看可更新 and 不感兴趣 views are short lists of their own: all kinds in them.
void PluginGallery::setUpdatesOnly(bool on)
{
    if (m_updatesOnly == on)
        return;
    m_updatesOnly = on;
    emit updatesOnlyChanged();
    if (on && !m_category.isEmpty()) {
        m_category.clear();
        emit categoryChanged();
    }
    if (on && m_officialOnly) {
        m_officialOnly = false;
        emit officialOnlyChanged();
    }
    if (on && m_freeOnly) {
        m_freeOnly = false;
        emit freeOnlyChanged();
    }
    rebuild();
}

int PluginGallery::hiddenCount() const
{
    return static_cast<int>(std::ranges::count_if(m_list.rows(), [](const PluginGalleryModel::Row& r) { return r.hidden; }));
}

void PluginGallery::setHiddenOnly(bool on)
{
    if (m_hiddenOnly == on)
        return;
    m_hiddenOnly = on;
    emit hiddenOnlyChanged();
    if (on && !m_category.isEmpty()) {
        m_category.clear();
        emit categoryChanged();
    }
    if (on && m_officialOnly) {
        m_officialOnly = false;
        emit officialOnlyChanged();
    }
    if (on && m_freeOnly) {
        m_freeOnly = false;
        emit freeOnlyChanged();
    }
    rebuild();
}

void PluginGallery::setHidden(const QString& id, bool hidden)
{
    QStringList ids = m_settings->galleryHidden();
    if (id.isEmpty() || ids.contains(id) == hidden)
        return;
    if (hidden)
        ids.append(id);
    else
        ids.removeAll(id);
    m_settings->setGalleryHidden(ids);
    rebuild();
}

void PluginGallery::setUpdates(PluginUpdates* updates)
{
    const bool beforeAuto = automaticUpdates();
    if (m_updates)
        disconnect(m_updates, nullptr, this, nullptr);
    m_updates = updates;
    if (updates) {
        connect(updates, &PluginUpdates::changed, this, [this] { // staged versions, the badge
            rebuild();
        });
        connect(updates, &PluginUpdates::automaticChanged, this, &PluginGallery::stateChanged);
    }
    rebuild(); // (also announces updateCount)
    if (automaticUpdates() != beforeAuto)
        emit stateChanged();
}

int PluginGallery::updateCount() const
{
    if (m_preview)
        return static_cast<int>(std::ranges::count_if(m_list.rows(), [](const PluginGalleryModel::Row& r) { return r.updatable && r.stage == u"update"_s; }));
    return m_updates ? m_updates->count() : 0;
}

bool PluginGallery::automaticUpdates() const
{
    return m_updates && m_updates->automatic();
}

int PluginGallery::updatableCount() const
{
    return static_cast<int>(std::ranges::count_if(m_list.rows(), [](const PluginGalleryModel::Row& r) { return r.allUpdate; }));
}

void PluginGallery::setActive(bool on)
{
    if (m_active == on)
        return;
    m_active = on;
    emit activeChanged();
    if (on && !m_updatingAll && !m_updateStatus.isEmpty()) { // the last 全部更新's summary was read
        m_updateStatus.clear();
        m_updateFailures.clear();
        emit stateChanged();
    }
    if (!on || m_preview)
        return;
    if (!m_cacheRead)
        readCache();
    if (!m_fetchedThisRun.isValid() || m_fetchedThisRun.hasExpired(kStaleMs))
        refresh();
}

QString PluginGallery::status() const
{
    const int n = count();
    if (m_fetching)
        return n > 0 ? tr("%n 个插件；正在获取最新的列表…", "", n) : tr("正在获取插件列表…");
    if (!m_hasIndex)
        return {}; // `problem` says why
    if (m_offlineList)
        return tr("%n 个插件；没连上插件库，这是安装包自带的列表", "", n);
    if (m_fetchedThisRun.isValid() || !m_listTime.isValid())
        return tr("%n 个插件", "", n);
    const QLocale locale(m_settings->m_locale);
    return tr("%n 个插件；列表是 %1 获取的", "", n).arg(locale.toString(m_listTime, QLocale::ShortFormat));
}

void PluginGallery::readCache()
{
    m_cacheRead = true;
    if (!keeping() || m_hasIndex)
        return;
    QFile file(cachePath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QByteArray body = file.read(gallery::kMaxIndexBytes);
    std::optional<gallery::Index> index = gallery::parse(body, source(), nullptr);
    if (!index)
        return;
    m_index = std::move(*index);
    m_hasIndex = true;
    m_listTime = QFileInfo(file).lastModified();
    if (m_updates)
        m_updates->setList(body); // hints, as after a fetch: 只看可更新 and the badge then agree
    rebuild();
    emit stateChanged();
}

void PluginGallery::refresh()
{
    if (m_preview || m_fetching)
        return;
    m_fetching = true;
    m_problem.clear();
    m_problemIsConnection = false;
    emit stateChanged();
    const QString from = source();
    QThreadPool::globalInstance()->start([self = QPointer(this), from] {
        gallery::Fetched fetched = gallery::fetch(from, gallery::kMaxIndexBytes + 1, webFetcher(kListTimeoutMs), {},
            [&](const QByteArray& bytes) { return bytes.size() <= gallery::kMaxIndexBytes && gallery::parse(bytes, from, nullptr).has_value(); });
        QMetaObject::invokeMethod(qApp, [self, from, fetched = std::move(fetched)] {
            if (self)
                self->finishFetch(from, fetched);
        }, Qt::QueuedConnection);
    });
}

void PluginGallery::finishFetch(const QString& from, const gallery::Fetched& fetched)
{
    m_fetching = false;
    QString error;
    std::optional<gallery::Index> index;
    if (fetched.status == 200 && fetched.body.size() <= gallery::kMaxIndexBytes)
        index = gallery::parse(fetched.body, from, &error);
    if (!index) {
        m_problem = fetched.status == 200 ? tr("没看懂插件列表，过一会儿再试。") : networkProblem(fetched);
        m_problemIsConnection = connectionFailed(fetched);
        // Nothing kept of the published list to show: the complete offline
        // setup's own, if this one came with it (a PC without GitHub).
        const bool offline = (!m_hasIndex || m_offlineList) && useOfflineList();
        (offline ? qInfo() : qWarning()).noquote() << "Plugin library: no list from" << from << fetched.status << fetched.error << error;
        if (offline)
            return;
        emit stateChanged();
        return;
    }
    m_offlineList = false;
    m_fetchedThisRun.start();
    m_problem.clear();
    m_problemIsConnection = false;
    m_index = std::move(*index);
    m_hasIndex = true;
    m_listTime = QDateTime::currentDateTime();
    if (keeping()) { // shown at once next time, and when GitHub cannot be reached
        QDir().mkpath(Settings::dataDir());
        QSaveFile file(cachePath());
        if (!file.open(QIODevice::WriteOnly) || file.write(fetched.body) != fetched.body.size() || !file.commit())
            qWarning().noquote() << "Plugin library: the list could not be kept:" << file.errorString();
    }
    if (m_updates)
        m_updates->setList(fetched.body); // for the badge: hints, never installed from
    rebuild();
    emit stateChanged();
    emit indexUpdated();
}

// The offline setup's list (gallery::readOffline): its packages are files
// beside it, checked against its entries as any package is. Not kept as the
// published list's copy, and not what the background updates look at.
bool PluginGallery::useOfflineList()
{
    const QString path = gallery::offlineIndexPath(QCoreApplication::applicationDirPath());
    QString error;
    std::optional<gallery::Index> offline = gallery::readOffline(path, &error);
    if (!offline) {
        if (QFileInfo::exists(path))
            qWarning().noquote() << "Plugin library: the offline list is no use:" << path << error;
        return false;
    }
    qInfo().noquote() << "Plugin library: showing the offline list" << path << "-" << offline->items.size() << "plugins";
    m_index = std::move(*offline);
    m_hasIndex = true;
    m_offlineList = true;
    m_fetchedThisRun.start(); // not asked for again at every install on a PC that has no way out (each try waits for its timeouts)
    m_problem.clear();
    m_problemIsConnection = false;
    rebuild();
    emit stateChanged();
    return true;
}

QString PluginGallery::categoryLabel(QStringView key)
{
    if (key == u"images")
        return tr("截图与图片");
    if (key == u"ai")
        return tr("翻译与 AI");
    if (key == u"search")
        return tr("搜索");
    if (key == u"files")
        return tr("文件");
    if (key == u"windows")
        return tr("窗口与鼠标");
    if (key == u"system")
        return tr("系统");
    if (key == u"developer")
        return tr("开发");
    if (key == u"productivity")
        return tr("效率");
    return tr("其他");
}

void PluginGallery::rebuild()
{
    std::vector<PluginGalleryModel::Row> rows;
    const QString& locale = m_settings->m_locale;
    if (m_preview) {
        rows = m_previewRows;
    } else {
        plugin::Host* host = m_settings->m_host;
        const QString bundledDir = host ? host->options().bundledPluginDir : QString();
        const QString appVersion = QStringLiteral(WINSHUN_VERSION);
        const bool dark = darkMode();
        for (const gallery::Item& item : m_index.items) {
            PluginGalleryModel::Row r;
            r.id = item.id;
            r.name = item.name.pick(locale);
            r.description = item.description.pick(locale);
            r.unreviewed = item.needsReviewConsent();
            r.closedSource = item.closedSource;
            switch (item.review) {
            case gallery::Review::Official: r.reviewLabel = tr("官方插件"); break;
            case gallery::Review::Reviewed: r.reviewLabel = tr("已审核源码"); break;
            case gallery::Review::UnreviewedNative:
                r.reviewLabel = item.closedSource ? tr("未审核的闭源原生插件") : tr("未审核的原生插件");
                break;
            case gallery::Review::Unspecified: r.reviewLabel = r.unreviewed ? tr("原生插件 · 审核状态未标注") : tr("审核状态未标注"); break;
            }
            r.pricingModel = gallery::pricingModelName(item.pricing.model);
            r.paid = item.pricing.isPaid();
            r.purchaseUrl = item.pricing.url;
            r.sponsorUrl = item.pricing.sponsor;
            if (r.paid) {
                r.pricingTag = formatPricingTag(item.pricing, locale);
                const QString headline = formatPricingHeadline(item.pricing, locale);
                const QString trial = item.pricing.trial.pick(locale).trimmed();
                QStringList tipLines {headline};
                if (!trial.isEmpty())
                    tipLines.push_back(trial);
                if (item.closedSource)
                    tipLines.push_back(tr("源码未公开（闭源）"));
                r.pricingTip = tipLines.join(u'\n');
                QStringList summaryLines {tr("收费：%1").arg(headline)};
                if (!trial.isEmpty())
                    summaryLines.push_back(trial);
                summaryLines.push_back(tr("交易与售后由作者及外部平台负责，Win顺 不参与收款"));
                r.pricingSummary = summaryLines.join(u'\n');
            }
            r.author = item.author;
            r.homepage = offeredHomepage(item.homepage); // from the list fetched
            if (r.homepage.isEmpty()) // none given: its repository
                r.homepage = gallery::repositoryAddress(item.repo);
            r.version = item.version;
            r.hasReadme = !item.readme.isEmpty();
            r.readmeBusy = item.id == m_readmeId;
            r.hasNotes = !item.notes.isEmpty();
            r.keywords = item.keywords;
            r.minWinShun = item.minWinShun;
            const gallery::Local local = host ? gallery::localOf(host->catalog(), bundledDir, item.id) : gallery::Local {};
            r.installedVersion = local.userVersion;
            r.updatable = local.userCopy && !local.bundled && !item.bundled;
            switch (gallery::stateOf(item, local, appVersion)) {
            case gallery::State::Install: r.stage = u"install"_s; break;
            case gallery::State::Update: r.stage = u"update"_s; break;
            case gallery::State::Installed: r.stage = u"installed"_s; break;
            case gallery::State::Bundled: r.stage = u"bundled"_s; break;
            case gallery::State::NeedsNewerApp: r.stage = u"app"_s; break;
            }
            r.updatable = r.updatable && (r.stage == u"update"_s || r.stage == u"app"_s);
            const plugin::Entry* installed = host ? host->catalog().find(item.id) : nullptr;
            if (installed && plugin::updates::developerCopy(installed->dir)) // the author's to move (as the badge leaves it out)
                r.updatable = false;
            if (r.updatable && r.stage == u"update"_s) {
                if (m_updates)
                    r.staged = m_updates->stagedVersion(item.id);
                const QStringList have = installed && installed->manifest ? installed->manifest->permissions.names() : QStringList();
                QStringList added;
                for (const QString& name : item.permissions) {
                    if (!have.contains(name, Qt::CaseInsensitive)) {
                        const std::optional<plugin::Permission> p = plugin::permissionFromName(name);
                        added.push_back(p ? PluginSettings::permissionText(*p) : name);
                    }
                }
                r.morePermissions = added.join(u"、"_s);
                const bool wasPaid = m_updates && m_updates->knownPaid(item.id);
                r.pricingUpgrade = item.pricing.isPaid() && !wasPaid && !plugin::officialPluginId(item.id);
                // In 全部更新 unless it asks for more or turns free -> paid (Win顺's own: whatever
                // it asks); an unreviewed native one was confirmed when installed.
                r.allUpdate = r.staged.isEmpty() && (added.isEmpty() || plugin::officialPluginId(item.id)) && !r.pricingUpgrade;
                // The same set as the badge's number: asked of the service, which also knows what was refused.
                r.needsYou = m_updates ? m_updates->waiting(item.id) : r.staged.isEmpty();
            }
            // The icon and state of the copy here, if any (the list has none).
            const PluginListModel::Card* card = m_settings->m_list.card(item.id);
            r.icon = card && !card->icon.isEmpty() ? card->icon : FileIconProvider::pluginIconUrl(item.id, u"glyph:U+EA86"_s, dark);
            r.installed = card != nullptr;
            r.pluginEnabled = card && card->enabled;
            r.settingsWindow = card && card->settingsWindow && !card->webSearch && card->usable && card->enabled;
            // Named as the cards and the permission dialog name them.
            for (const QString& name : item.permissions) {
                const std::optional<plugin::Permission> p = plugin::permissionFromName(name);
                r.permissions.push_back(QVariantMap {{u"text"_s, p ? PluginSettings::permissionText(*p) : name}, {u"risky"_s, p && risky(*p)}});
            }
            if (item.program) {
                switch (*item.program) {
                case plugin::Program::Python: r.needs = tr("需要 Python 3"); break;
                case plugin::Program::Pwsh: r.needs = tr("需要 PowerShell 7"); break;
                case plugin::Program::Node: r.needs = tr("需要 Node.js"); break;
                case plugin::Program::PowerShell: // comes with Windows
                case plugin::Program::Exe: break; // its own program, in the package
                }
                r.needsMissing = !r.needs.isEmpty() && plugin::programs::find(*item.program).isEmpty();
            }
            r.busy = item.id == m_downloadId;
            r.progress = r.busy ? m_progress : 0;
            r.problem = m_problems.value(item.id);
            r.words = QStringList {item.id, item.name.zh, item.name.en, item.description.zh, item.description.en, item.keywords.join(u' '),
                r.reviewLabel, r.pricingTag, r.paid ? u"paid freemium 付费 买断 授权"_s : u"free 免费"_s}
                          .join(u'\n')
                          .toLower();
            r.categories = item.categories;
            r.rank = {item.bundled ? -1 : item.installs, item.added, item.released}; // one that comes with Win顺 is not counted
            rows.push_back(std::move(r));
        }
    }
    const QLocale shownIn(locale);
    for (PluginGalleryModel::Row& r : rows) {
        // At most a few hundred thousand for a long while: as an int for the plural, never past it.
        r.installs = r.rank.installs >= 0 ? tr("%Ln 次安装", "", static_cast<int>(std::min<qint64>(r.rank.installs, INT_MAX))) : QString();
        r.installCount = r.rank.installs >= 0 ? shownIn.toString(r.rank.installs) : QString();
        for (const QString& kind : r.categories) // found by typing its kind's name, too
            r.words += u'\n' + categoryLabel(kind).toLower();
    }
    // 排序: by name, in the language shown, then by what is chosen (those
    // alike staying by name).
    QCollator collator(shownIn);
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::ranges::sort(rows, [&](const PluginGalleryModel::Row& a, const PluginGalleryModel::Row& b) {
        const int c = collator.compare(a.name, b.name);
        return c != 0 ? c < 0 : a.id < b.id;
    });
    const gallery::Order order = gallery::orderNamed(this->order()).value_or(gallery::Order::Installs);
    std::ranges::stable_sort(rows, [order](const PluginGalleryModel::Row& a, const PluginGalleryModel::Row& b) {
        return gallery::before(a.rank, b.rank, order);
    });
    // The kinds to filter by: those the plugins are of, then 其他 for those
    // of none; none at all from a list that names no kinds.
    QVariantList kinds;
    const auto anyOf = [&](auto&& test) { return std::ranges::any_of(rows, test); };
    if (anyOf([](const PluginGalleryModel::Row& r) { return !r.categories.isEmpty(); })) {
        for (const QStringView key : gallery::kCategories) {
            if (anyOf([key](const PluginGalleryModel::Row& r) { return r.categories.contains(key); }))
                kinds.push_back(QVariantMap {{u"key"_s, key.toString()}, {u"label"_s, categoryLabel(key)}});
        }
        if (anyOf([](const PluginGalleryModel::Row& r) { return r.categories.isEmpty(); }))
            kinds.push_back(QVariantMap {{u"key"_s, gallery::kOtherCategory.toString()}, {u"label"_s, categoryLabel(gallery::kOtherCategory)}});
    }
    m_categories = std::move(kinds);
    if (!m_category.isEmpty()
        && std::ranges::none_of(m_categories, [&](const QVariant& kind) { return kind.toMap().value(u"key"_s).toString() == m_category; })) {
        m_category.clear(); // the list has none of that kind now
        emit categoryChanged();
    }
    m_hasOfficial = anyOf([](const PluginGalleryModel::Row& r) { return plugin::officialPluginId(r.id); });
    if (m_officialOnly && !m_hasOfficial) {
        m_officialOnly = false;
        emit officialOnlyChanged();
    }
    m_hasPaid = anyOf([](const PluginGalleryModel::Row& r) { return r.paid; });
    if (m_freeOnly && !m_hasPaid) {
        m_freeOnly = false;
        emit freeOnlyChanged();
    }
    // 不感兴趣 (GitHub #442): away from the list, never one that is installed all the same.
    const QStringList& away = m_settings->galleryHidden();
    const bool filtering = !m_filter.trimmed().isEmpty();
    bool anyHidden = false;
    for (PluginGalleryModel::Row& r : rows) {
        r.hidden = !r.installed && away.contains(r.id);
        anyHidden = anyHidden || r.hidden;
    }
    if (m_hiddenOnly && !anyHidden) { // the last one brought back: the whole list again
        m_hiddenOnly = false;
        emit hiddenOnlyChanged();
    }
    bool anyHiddenMatch = false;
    for (PluginGalleryModel::Row& r : rows) {
        const bool matches = gallery::fitsFilter(r.words, m_filter) && gallery::inCategory(r.categories, m_category)
            && gallery::matchesOfficial(r.id, m_officialOnly)
            && gallery::matchesFree(r.paid, m_freeOnly)
            && (!m_updatesOnly || (m_preview ? r.updatable : r.needsYou));
        r.shown = matches && gallery::listsHidden(r.hidden, m_hiddenOnly, filtering);
        if (matches && r.hidden && !m_hiddenOnly && !filtering)
            anyHiddenMatch = true;
    }
    m_hasHiddenMatches = anyHiddenMatch;
    m_list.setRows(std::move(rows));
    emit listChanged();
    if (const int count = updateCount(); count != m_announcedCount) {
        m_announcedCount = count;
        emit updateCountChanged();
    }
}

void PluginGallery::setRowProgress(const QString& id, double progress)
{
    if (id != m_downloadId || progress <= m_progress)
        return;
    m_progress = progress;
    m_list.setProgress(id, progress); // that row alone, not the whole list again
}

void PluginGallery::install(const QString& id)
{
    beginInstall(id, false);
}

void PluginGallery::installAndEnable(const QString& id)
{
    beginInstall(id, true);
}

void PluginGallery::beginInstall(const QString& id, bool enableAfterInstall, bool bulk)
{
    if (m_preview || !m_downloadId.isEmpty() || !m_settings->m_host)
        return;
    const gallery::Item* found = m_index.find(id);
    if (!found)
        return;
    const auto& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    if (row == rows.end() || (row->stage != u"install" && row->stage != u"update"))
        return;
    // An unreviewed native plugin is confirmed once, when it is installed;
    // a free -> paid update also asks before replacing. Never in bulk then.
    const bool unreviewed = found->needsReviewConsent() && row->stage == u"install";
    const bool pricingUpgrade = row->stage == u"update" && row->pricingUpgrade;
    if (bulk && (unreviewed || pricingUpgrade))
        return;
    PluginSettings::LibraryNotice notice;
    notice.unreviewed = unreviewed;
    notice.closedSource = found->closedSource;
    notice.paid = found->pricing.isPaid();
    notice.pricingUpgrade = pricingUpgrade;
    if (notice.paid) {
        const QString& locale = m_settings->m_locale;
        notice.pricingHeadline = formatPricingHeadline(found->pricing, locale);
        notice.pricingTrial = found->pricing.trial.pick(locale).trimmed();
        notice.purchaseUrl = found->pricing.url;
    }
    m_problems.remove(id);
    if (found->size > gallery::kMaxPackageBytes) {
        m_problems.insert(id, tr("这个插件包太大（%1 MB），没有下载。").arg(found->size >> 20));
        rebuild();
        return;
    }
    m_downloadId = id;
    m_progress = 0;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    const quint64 generation = ++m_generation;
    rebuild();
    emit stateChanged();
    QThreadPool::globalInstance()->start([self = QPointer(this), item = *found, cancel, generation, enableAfterInstall, bulk, notice] {
        // The progress told now and then: a piece of the body each time would flood the page.
        QElapsedTimer sinceTold;
        sinceTold.start();
        const gallery::Progress progress = [&](qint64 received) {
            if (cancel->load())
                return false;
            if (sinceTold.elapsed() >= 50 || received >= item.size) {
                sinceTold.restart();
                const double part = std::min(1.0, static_cast<double>(received) / static_cast<double>(item.size));
                QMetaObject::invokeMethod(qApp, [self, id = item.id, generation, part] {
                    if (self && self->m_generation == generation)
                        self->setRowProgress(id, part);
                }, Qt::QueuedConnection);
            }
            return true;
        };
        gallery::Fetched fetched = gallery::fetchPackage(item, webFetcher(kPackageTimeoutMs), progress);
        Download d;
        d.notice = notice;
        d.enableAfterInstall = enableAfterInstall;
        d.bulk = bulk;
        d.status = fetched.status;
        d.error = fetched.error;
        if (fetched.status == 200 && !cancel->load()) {
            d.check = gallery::check(item, fetched.body);
            if (d.check == gallery::Problem::None)
                d.path = gallery::saveTemporary(item, fetched.body, &d.saveError);
        }
        QMetaObject::invokeMethod(qApp, [self, d, id = item.id, generation, cancel] {
            if (!self || cancel->load() || self->m_generation != generation) {
                if (!d.path.isEmpty())
                    QFile::remove(d.path);
                return;
            }
            self->finishDownload(id, d);
        }, Qt::QueuedConnection);
    });
}

void PluginGallery::installFor(const QString& id, std::function<void(PluginInstalled)> done)
{
    const auto failed = [&](const QString& why) { done({PluginInstalled::Step::Failed, id, {}, why}); };
    if (m_preview || !m_settings->m_host)
        return failed(tr("插件库现在用不了"));
    if (m_installDone || !m_downloadId.isEmpty() || m_updatingAll)
        return failed(tr("正在安装另一个插件，等它装完再试"));
    m_installFor = id;
    m_installDone = std::move(done);
    if (!m_cacheRead)
        readCache();
    if (!m_fetching && m_fetchedThisRun.isValid() && !m_fetchedThisRun.hasExpired(kStaleMs)) {
        startFor(id);
        return;
    }
    refresh(); // nothing when the list is on its way already
    const auto waiting = std::make_shared<QMetaObject::Connection>();
    *waiting = connect(this, &PluginGallery::stateChanged, this, [this, id, waiting] {
        if (m_fetching)
            return;
        disconnect(*waiting);
        startFor(id);
    });
}

void PluginGallery::startFor(const QString& id)
{
    if (id != m_installFor || !m_installDone)
        return;
    const auto failed = [&](const QString& why) { settle({PluginInstalled::Step::Failed, id, {}, why}); };
    // The list just fetched; when it could not be, the one kept from last
    // time will do: the package is checked against its entry either way.
    const gallery::Item* item = m_index.find(id);
    const auto& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    if (!item || row == rows.end())
        return failed(m_problem.isEmpty() ? tr("插件库里没有 %1").arg(id) : m_problem);
    const QString name = item->name.pick(m_settings->m_locale);
    if (row->stage == u"installed")
        return settle({PluginInstalled::Step::Done, id, row->installedVersion, tr("%1 已经是最新版（%2）").arg(name, row->installedVersion)});
    if (row->stage == u"bundled")
        return failed(tr("%1 随 Win顺 自带，不用安装").arg(name));
    if (row->stage == u"app")
        return failed(tr("%1 %2 要 Win顺 %3 或更新的版本，先更新 Win顺").arg(name, item->version, item->minWinShun));
    beginInstall(id, false);
    if (m_downloadId != id) // too big a package: the row says why
        failed(m_problems.value(id, tr("现在装不了 %1").arg(name)));
}

void PluginGallery::settle(PluginInstalled outcome)
{
    m_installFor.clear();
    if (const auto done = std::exchange(m_installDone, nullptr))
        done(std::move(outcome));
}

void PluginGallery::cancel(const QString& id)
{
    if (id.isEmpty() || id != m_downloadId)
        return;
    if (id == m_installFor)
        settle({PluginInstalled::Step::Failed, id, {}, tr("下载被取消了")});
    if (m_cancel)
        m_cancel->store(true);
    m_cancel.reset();
    m_downloadId.clear();
    m_progress = 0;
    ++m_generation;
    if (m_updatingAll) { // the rest is not done either
        m_updateQueue.clear();
        nextUpdate();
        return;
    }
    rebuild();
    emit stateChanged();
}

void PluginGallery::finishDownload(const QString& id, const Download& d)
{
    m_downloadId.clear();
    m_cancel.reset();
    m_progress = 0;
    if (d.path.isEmpty()) {
        QString problem;
        if (d.status != 200)
            problem = networkProblem(gallery::Fetched {d.status, {}, d.error});
        else if (d.check != gallery::Problem::None)
            problem = tr("下载的文件校验不对，没有安装。再试一次；还不行就过一会儿再试。");
        else
            problem = tr("下载的文件存不下：%1").arg(d.saveError);
        qWarning().noquote() << "Plugin library: not installed:" << id << d.status << d.error << static_cast<int>(d.check) << d.saveError;
        m_problems.insert(id, problem);
        if (d.bulk) {
            noteUpdate(id, problem);
            return;
        }
        rebuild();
        emit stateChanged();
        if (id == m_installFor)
            settle({PluginInstalled::Step::Failed, id, {}, problem});
        return;
    }
    if (d.bulk) { // 全部更新: no question; what asks for more than was allowed is left to be updated on its own
        const gallery::Item* listed = m_index.find(id);
        const QString problem = m_settings->installUpdate(d.path, id, listed ? listed->version : QString());
        QFile::remove(d.path);
        if (!problem.isEmpty())
            qWarning().noquote() << "Plugin library: not updated:" << id << problem;
        noteUpdate(id, problem);
        return;
    }
    rebuild();
    emit stateChanged();
    // The page's own install: its questions, what it says when done, and
    // enabling it through the normal permission dialog when explicitly asked.
    // It has read the package by the time it returns (an archive is unpacked
    // into a folder of its own,
    // waiting there for a question's answer), so the file can go. It may
    // run events meanwhile (a plugin's program let go of): nothing of the
    // rows is held across it.
    const gallery::Item* item = m_index.find(id);
    PluginInstalled outcome = m_settings->installFrom(d.path, id, item ? item->name.pick(m_settings->m_locale) : id, d.enableAfterInstall, d.notice);
    QFile::remove(d.path);
    if (id == m_installFor)
        settle(std::move(outcome));
}

void PluginGallery::readList()
{
    if (!m_preview && !m_cacheRead)
        readCache();
}

void PluginGallery::updateAll()
{
    if (m_preview || m_updatingAll || !m_downloadId.isEmpty() || !m_settings->m_host)
        return;
    m_updateQueue.clear();
    for (const PluginGalleryModel::Row& r : m_list.rows()) {
        if (r.allUpdate)
            m_updateQueue.push_back(r.id);
    }
    if (m_updateQueue.isEmpty())
        return;
    m_updatingAll = true;
    m_updateTotal = static_cast<int>(m_updateQueue.size());
    m_updateDone = 0;
    m_updateFailures.clear();
    nextUpdate();
}

void PluginGallery::nextUpdate()
{
    while (!m_updateQueue.isEmpty()) {
        const QString id = m_updateQueue.takeFirst();
        const int position = m_updateTotal - static_cast<int>(m_updateQueue.size());
        m_updateStatus = tr("正在更新 %1/%2…").arg(position).arg(m_updateTotal);
        beginInstall(id, false, true);
        if (!m_downloadId.isEmpty()) // on its way: finishDownload goes on
            return;
        const gallery::Item* item = m_index.find(id);
        m_updateFailures.push_back(tr("%1 没有更新：%2").arg(item ? item->name.pick(m_settings->m_locale) : id, m_problems.value(id)));
    }
    m_updatingAll = false;
    QStringList parts;
    if (m_updateDone > 0)
        parts.push_back(tr("已更新 %n 个插件", "", m_updateDone));
    parts += m_updateFailures;
    m_updateStatus = parts.join(u"；"_s);
    rebuild();
    emit stateChanged();
}

void PluginGallery::noteUpdate(const QString& id, const QString& problem)
{
    if (problem.isEmpty()) {
        ++m_updateDone;
        m_problems.remove(id);
    } else {
        m_problems.insert(id, problem);
        const gallery::Item* item = m_index.find(id);
        m_updateFailures.push_back(tr("%1 没有更新：%2").arg(item ? item->name.pick(m_settings->m_locale) : id, problem));
    }
    nextUpdate();
}

void PluginGallery::applyNow(const QString& id)
{
    if (m_preview || !m_updates)
        return;
    // Once the button's handler has returned: stopping the plugin runs events,
    // in which its row is made anew (see PluginSettings, GitHub #715).
    QMetaObject::invokeMethod(this, [this, id] {
        const QString problem = m_updates->applyNow(id);
        if (problem.isEmpty())
            m_problems.remove(id);
        else
            m_problems.insert(id, problem);
        m_settings->rebuild();
    }, Qt::QueuedConnection);
}

QString PluginGallery::networkProblem(const gallery::Fetched& fetched) const
{
    if (fetched.status == 403 || fetched.status == 429)
        return tr("GitHub 暂时不让下载（访问太频繁），过一会儿再试。");
    if (fetched.status == 404)
        return tr("GitHub 上没有这个文件了，可能刚更新过：点“刷新”再试。");
    if (fetched.status != 0)
        return tr("GitHub 返回了错误（%1）。").arg(fetched.status);
    // The proxy that was set by hand, when the way to it is what failed (GitHub #84).
    if (const QString proxy = http::proxyServer(); !proxy.isEmpty() && connectionFailed(fetched))
        return tr("连不上你设置的代理 %1。看看代理软件开着没有，或者到“网络代理”里改一下。").arg(proxy);
    switch (fetched.error) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return tr("找不到 GitHub。网络不通，或者要设置网络代理才能访问。");
    case ERROR_WINHTTP_TIMEOUT:
        return tr("连不上 GitHub，等了太久也没有回应。网络没问题的话，要设置网络代理才能访问。");
    case ERROR_FILE_NOT_FOUND:
    case ERROR_ACCESS_DENIED:
    case ERROR_READ_FAULT: // a list or package of a file (WINSHUN_PLUGIN_INDEX)
        return tr("读不了这个文件（错误 %1）。").arg(fetched.error);
    default:
        return tr("连不上 GitHub。网络没问题的话，要设置网络代理才能访问。");
    }
}

bool PluginGallery::connectionFailed(const gallery::Fetched& fetched)
{
    // No answer at all, and not for want of the file (a list or package of a file).
    return fetched.status == 0 && fetched.error != ERROR_FILE_NOT_FOUND && fetched.error != ERROR_ACCESS_DENIED
        && fetched.error != ERROR_READ_FAULT && fetched.error != ERROR_CANCELLED;
}

void PluginGallery::openRepository()
{
    shell::openUrl(QString(gallery::kRepositoryUrl));
}

// 说明 (GitHub #304): the package's README as the list names it, fetched when
// asked for and held to the list's hash, then shown in the window the
// installed plugins' 说明 uses. Text only: nothing in it is loaded or run.
void PluginGallery::openReadme(const QString& id)
{
    if (m_preview || !m_readmeId.isEmpty())
        return;
    const gallery::Item* found = m_index.find(id);
    if (!found || found->readme.isEmpty())
        return;
    const std::vector<PluginGalleryModel::Row>& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    QVariantMap about {{u"name"_s, row != rows.end() ? row->name : id}, {u"version"_s, found->version}};
    if (row != rows.end())
        about.insert(u"icon"_s, row->icon);
    m_readmeId = id;
    m_problems.remove(id);
    rebuild();
    constexpr qint64 kLimit = 1024 * 1024;
    QThreadPool::globalInstance()->start([self = QPointer(this), id, about, url = found->readme, sha = found->readmeSha256] {
        const auto fits = [&](const QByteArray& bytes) {
            return bytes.size() <= kLimit && QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) == sha;
        };
        gallery::Fetched fetched = gallery::fetch(url, kLimit + 1, webFetcher(kListTimeoutMs), {}, fits);
        const bool good = fetched.status == 200 && fits(fetched.body);
        QMetaObject::invokeMethod(qApp, [self, id, about, good, fetched = std::move(fetched)] {
            if (!self)
                return;
            self->m_readmeId.clear();
            const readme::Document document = good ? readme::fromMarkdown(fetched.body) : readme::Document {};
            if (good && document.error.isEmpty()) {
                emit self->m_settings->readmeRequested(about, document.html);
            } else if (good) {
                self->m_problems.insert(id, document.error);
            } else if (fetched.status == 200 || fetched.status == 404) {
                // Not what the list says, or gone: the list here is behind the library's.
                self->m_problems.insert(id, tr("说明和插件列表对不上，已经在刷新列表，稍后再点一次。"));
                qWarning().noquote() << "Plugin library: README of" << id << "does not match the list" << fetched.status;
                self->refresh();
            } else {
                self->m_problems.insert(id, tr("说明没能下载：%1").arg(self->networkProblem(fetched)));
            }
            self->rebuild();
        }, Qt::QueuedConnection);
    });
}

// 更新内容 (GitHub #337): the notes of the release the list's version came
// in, carried in the (signed) list itself: nothing to fetch. Shown as
// passive text, with what the entry is here so that the update it describes
// is a click away.
void PluginGallery::openNotes(const QString& id)
{
    const gallery::Item* found = m_index.find(id);
    if (!found || found->notes.isEmpty())
        return;
    const QString& locale = m_settings->m_locale;
    const readme::Document document = readme::fromMarkdown(found->notes.pick(locale).toUtf8());
    if (!document.error.isEmpty()) {
        m_problems.insert(id, document.error);
        rebuild();
        return;
    }
    const std::vector<PluginGalleryModel::Row>& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    QVariantMap about {{u"id"_s, id}, {u"name"_s, found->name.pick(locale)}, {u"version"_s, found->version}};
    if (row != rows.end()) {
        about.insert(u"icon"_s, row->icon);
        about.insert(u"stage"_s, row->stage);
        about.insert(u"installedVersion"_s, row->installedVersion);
        about.insert(u"staged"_s, row->staged);
    }
    emit m_settings->notesRequested(about, document.html);
}

void PluginGallery::openHomepage(const QString& id)
{
    const std::vector<PluginGalleryModel::Row>& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    // Looked at again here, whatever the row was given: shell::openUrl starts
    // what it is handed, a program as readily as a page.
    if (row != rows.end() && readme::webLink(row->homepage))
        shell::openUrl(row->homepage);
}

void PluginGallery::openPurchaseUrl(const QString& id)
{
    const std::vector<PluginGalleryModel::Row>& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    if (row != rows.end() && gallery::isSafeHttpsUrl(row->purchaseUrl))
        shell::openUrl(row->purchaseUrl);
}

void PluginGallery::openSponsorUrl(const QString& id)
{
    const std::vector<PluginGalleryModel::Row>& rows = m_list.rows();
    const auto row = std::ranges::find_if(rows, [&](const PluginGalleryModel::Row& r) { return r.id == id; });
    if (row != rows.end() && gallery::isSafeHttpsUrl(row->sponsorUrl))
        shell::openUrl(row->sponsorUrl);
}

void PluginGallery::openSettings(const QString& id)
{
    if (m_preview)
        return;
    m_settings->showSettings(id);
}

void PluginGallery::loadPreview()
{
    m_preview = true;
    m_hasIndex = true;
    m_fetchedThisRun.start();
    const bool dark = darkMode();
    const auto glyph = [&](const QString& code) { return FileIconProvider::pluginIconUrl(u"preview"_s, u"glyph:"_s + code, dark); };
    const auto permission = [](plugin::Permission p) { return QVariantMap {{u"text"_s, PluginSettings::permissionText(p)}, {u"risky"_s, risky(p)}}; };
    // Counted, kinds and dates as a list gives them: by default in this order
    // (the most installed first), 最新上架 the other way round, 最近更新 in
    // another; 天气 of no kind (其他).
    const QDateTime now = QDateTime::currentDateTimeUtc();
    int made = 0;
    const auto row = [&](const QString& id, const QString& name, const QString& description, const QString& version, const QString& stage) {
        constexpr std::array<qint64, 9> installs {2315, 1204, 863, 512, 431, 96, 58, 23, 7};
        PluginGalleryModel::Row r;
        r.rank = {installs[static_cast<std::size_t>(made % 9)], now.addDays(-3 * (8 - made)), now.addDays(-((made * 5) % 9))};
        ++made;
        r.id = id;
        r.name = name;
        r.description = description;
        r.author = u"LingCore"_s;
        r.homepage = offeredHomepage(QString(gallery::kRepositoryUrl)); // as a row of the real list gets it
        r.version = version;
        r.stage = stage;
        r.icon = glyph(u"U+EA86"_s);
        r.hasReadme = true;
        r.words = (id + u'\n' + name + u'\n' + description).toLower();
        return r;
    };
    std::vector<PluginGalleryModel::Row> rows;
    {
        PluginGalleryModel::Row r = row(u"lingcore.translate"_s, tr("翻译"), tr("fy 词：中英互译，Enter 复制译文"), u"1.0.0"_s, u"installed"_s);
        r.icon = glyph(u"U+E8C1"_s);
        r.installed = true;
        r.pluginEnabled = true;
        r.installedVersion = u"1.0.0"_s;
        r.keywords = {u"fy"_s};
        r.categories = {u"ai"_s};
        r.permissions = {permission(plugin::Permission::Network)};
        r.needs = tr("需要 Python 3");
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.kill"_s, tr("结束进程"), tr("kill <进程名或 PID> 列出进程，Enter 结束，Ctrl+Enter 连同子进程"), u"1.2.0"_s, u"update"_s);
        r.icon = glyph(u"U+E711"_s);
        r.installed = true;
        r.pluginEnabled = true;
        r.installedVersion = u"1.1.0"_s;
        r.keywords = {u"kill"_s, u"jc"_s};
        r.categories = {u"system"_s, u"developer"_s};
        r.permissions = {permission(plugin::Permission::Processes)};
        r.updatable = true;
        r.morePermissions = PluginSettings::permissionText(plugin::Permission::Processes); // the version before asked for none
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.todo"_s, tr("待办"), tr("dbn 事项：记一件事，到点提醒"), u"1.1.0"_s, u"update"_s);
        r.icon = glyph(u"U+E73E"_s);
        r.installed = true;
        r.pluginEnabled = true;
        r.installedVersion = u"1.0.0"_s;
        r.keywords = {u"dbn"_s};
        r.categories = {u"productivity"_s};
        r.updatable = true;
        r.staged = r.version; // kept aside: it takes effect when Win顺 starts again
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.clock"_s, tr("世界时钟"), tr("sj 城市：几个城市现在几点"), u"1.0.3"_s, u"update"_s);
        r.icon = glyph(u"U+E916"_s);
        r.installed = true;
        r.pluginEnabled = true;
        r.installedVersion = u"1.0.2"_s;
        r.keywords = {u"sj"_s};
        r.categories = {u"productivity"_s};
        r.sponsorUrl = u"https://afdian.com/a/lingcore"_s;
        r.updatable = true;
        r.allUpdate = true;
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"winshun.bookmarks"_s, tr("浏览器书签"), tr("bm 词：搜 Chrome 和 Edge 的书签，Enter 打开"), u"2.0.0"_s, u"install"_s);
        r.icon = glyph(u"U+E728"_s);
        r.keywords = {u"bm"_s, u"sq"_s};
        r.categories = {u"search"_s};
        r.permissions = {permission(plugin::Permission::FilesRead)};
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.clips"_s, tr("剪贴板存档"), tr("cb 词：把剪贴板记录存成每天一个文本文件"), u"0.3.0"_s, u"install"_s);
        r.keywords = {u"cb"_s};
        r.categories = {u"files"_s};
        r.homepage.clear(); // none given: this one's entry is without its 主页
        r.permissions = {permission(plugin::Permission::ClipboardRead), permission(plugin::Permission::FilesWrite)};
        r.needs = tr("需要 Node.js");
        r.needsMissing = true;
        r.pricingModel = u"freemium"_s;
        r.paid = true;
        r.pricingTag = tr("含付费 · %1").arg(u"¥19"_s);
        r.pricingTip = tr("含付费功能") + u" · "_s + tr("永久买断") + u" · ¥19\n"_s + tr("每日归档免费，加密同步与批量导出需授权");
        r.pricingSummary = tr("收费：%1").arg(tr("含付费功能") + u" · "_s + tr("永久买断") + u" · ¥19"_s) + u'\n'
            + tr("每日归档免费，加密同步与批量导出需授权") + u'\n' + tr("交易与售后由作者及外部平台负责，Win顺 不参与收款");
        r.purchaseUrl = u"https://afdian.com/item/clips-pro"_s;
        r.words += u"\n"_s + r.pricingTag.toLower() + u"\npaid freemium 付费 买断"_s;
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.prostudio"_s, tr("批量音视频工坊"), tr("av 文件：一键批量压制、提取音轨与自定义工作流"), u"2.1.0"_s, u"install"_s);
        r.author = u"StudioDev"_s;
        r.keywords = {u"av"_s};
        r.categories = {u"images"_s, u"productivity"_s};
        r.permissions = {permission(plugin::Permission::FilesRead), permission(plugin::Permission::FilesWrite)};
        r.unreviewed = true;
        r.closedSource = true;
        r.reviewLabel = tr("未审核的闭源原生插件");
        r.pricingModel = u"paid"_s;
        r.paid = true;
        r.pricingTag = tr("%1 买断").arg(u"¥29"_s);
        r.pricingTip = tr("需购买授权") + u" · "_s + tr("买断或按年") + u" · ¥29 / ¥12/年\n"_s
            + tr("支持 7 天全功能免费试用") + u'\n' + tr("源码未公开（闭源）");
        r.pricingSummary = tr("收费：%1").arg(tr("需购买授权") + u" · "_s + tr("买断或按年") + u" · ¥29 / ¥12/年"_s) + u'\n'
            + tr("支持 7 天全功能免费试用") + u'\n' + tr("交易与售后由作者及外部平台负责，Win顺 不参与收款");
        r.purchaseUrl = u"https://store.example.com/prostudio"_s;
        r.words += u"\n"_s + r.pricingTag.toLower() + u"\npaid 付费 买断 授权"_s;
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.weather"_s, tr("天气"), tr("tq 词：今天和明天的天气"), u"1.0.2"_s, u"install"_s);
        r.icon = glyph(u"U+E753"_s);
        r.keywords = {u"tq"_s};
        r.permissions = {permission(plugin::Permission::Network)};
        r.needs = tr("需要 Python 3");
        r.busy = true;
        r.progress = 0.42;
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.timer"_s, tr("倒计时"), tr("ds 5m：五分钟后提醒"), u"2.0.0"_s, u"install"_s);
        r.icon = glyph(u"U+E916"_s);
        r.keywords = {u"ds"_s};
        r.categories = {u"productivity"_s};
        // Not an address of the web (and nothing that is there): 主页 is not offered for it.
        r.homepage = offeredHomepage(u"file:///C:/no-such-folder/tool.exe"_s);
        r.problem = tr("下载的文件校验不对，没有安装。再试一次；还不行就过一会儿再试。");
        rows.push_back(r);
    }
    {
        PluginGalleryModel::Row r = row(u"lingcore.notes"_s, tr("便签"), tr("bq 词：记一句话，再搜出来"), u"1.0.0"_s, u"app"_s);
        r.icon = glyph(u"U+E70B"_s);
        r.keywords = {u"bq"_s};
        r.categories = {u"productivity"_s};
        r.minWinShun = u"0.14.0"_s;
        rows.push_back(r);
    }
    m_previewRows = std::move(rows);
    rebuild();
    emit stateChanged();
}

} // namespace ws

#include "moc_PluginGallery.cpp"
