#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QLocale>
#include <QStringView>
#include <QTranslator>

namespace ws::uiLanguage {

inline bool isTraditionalChinese(const QLocale& locale) noexcept
{
    if (locale.language() != QLocale::Chinese)
        return false;
    if (locale.script() == QLocale::TraditionalHanScript)
        return true;
    const auto territory = locale.territory();
    return territory == QLocale::Taiwan || territory == QLocale::HongKong || territory == QLocale::Macao;
}

inline QString code(const QLocale& locale)
{
    using namespace Qt::StringLiterals;
    if (locale.language() == QLocale::Chinese)
        return isTraditionalChinese(locale) ? u"zh_TW"_s : u"zh"_s;
    return locale.language() == QLocale::Russian ? u"ru"_s : u"en"_s;
}

inline QString code(QLocale::Language language)
{
    using namespace Qt::StringLiterals;
    if (language == QLocale::Chinese)
        return u"zh"_s;
    return language == QLocale::Russian ? u"ru"_s : u"en"_s;
}

inline QString normalize(QStringView language)
{
    using namespace Qt::StringLiterals;
    const QString lower = language.trimmed().toString().toLower();
    if (lower == u"zh" || lower == u"zh_cn" || lower == u"zh-cn" || lower == u"zh_hans" || lower == u"zh-hans")
        return u"zh"_s;
    if (lower == u"zh_tw" || lower == u"zh-tw" || lower == u"zh_hk" || lower == u"zh-hk"
        || lower == u"zh_mo" || lower == u"zh-mo" || lower == u"zh_hant" || lower == u"zh-hant")
        return u"zh_TW"_s;
    if (lower == u"en")
        return u"en"_s;
    if (lower == u"ru")
        return u"ru"_s;
    return {};
}

inline bool isChinese(QStringView language) noexcept
{
    return language.startsWith(u"zh", Qt::CaseInsensitive);
}

// Use the host's resolved language, including regional codes from helper
// processes. Only known, embedded catalogs can supply application text.
inline void apply(QTranslator& translator, const QString& catalog, const QString& language)
{
    using namespace Qt::StringLiterals;
    QString id = normalize(language);
    if (id.isEmpty()) {
        const QLocale locale(language.isEmpty() ? u"zh"_s : language);
        id = code(locale);
    }
    QCoreApplication::removeTranslator(&translator);
    QLocale::setDefault(QLocale(id));
    if (id == u"zh")
        return;
    const QString path = u":/i18n/"_s + catalog + u"_"_s + id + u".qm"_s;
    if (translator.load(path))
        QCoreApplication::installTranslator(&translator);
    else
        qWarning() << "Missing translation" << path;
}

} // namespace ws::uiLanguage
