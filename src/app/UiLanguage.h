#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QLocale>
#include <QTranslator>

namespace ws::uiLanguage {

inline QString code(QLocale::Language language)
{
    using namespace Qt::StringLiterals;
    if (language == QLocale::Chinese)
        return u"zh"_s;
    return language == QLocale::Russian ? u"ru"_s : u"en"_s;
}

// Use the host's resolved language, including regional codes from helper
// processes. Only known, embedded catalogs can supply application text.
inline void apply(QTranslator& translator, const QString& catalog, const QString& language)
{
    using namespace Qt::StringLiterals;
    const QLocale locale(language.isEmpty() ? u"zh"_s : language);
    const QString id = code(locale.language());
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
