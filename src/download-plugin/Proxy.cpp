#include "Proxy.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace downloads {

Proxy Proxy::current;

static QString normalize(QString name)
{
    if (name.endsWith(u'.'))
        name.chop(1);
    QHostAddress ip;
    if (ip.setAddress(name))
        return ip.toString();
    const auto ace = QString::fromLatin1(QUrl::toAce(name)).toLower();
    static const QRegularExpression domain(uR"(^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)*[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$)"_s);
    return ace.size() <= 253 && domain.match(ace).hasMatch() ? ace : QString();
}

Proxy::Route Proxy::route(QString domain) const
{
    if (rules.isEmpty())
        return fallback;
    domain = normalize(domain);
    if (domain.isEmpty())
        return Blocked;
    if (rules.contains(domain))
        return rules.value(domain);
    if (QHostAddress(domain).isNull()) {
        for (auto i = domain.indexOf(u'.'); i >= 0; i = domain.indexOf(u'.', i + 1)) {
            const auto it = rules.constFind(u'*' + domain.mid(i));
            if (it != rules.cend())
                return it.value();
        }
    }
    return fallback;
}

QString Proxy::parse(const QJsonObject& values, bool zh)
{
    *this = {};
    const auto mode = values.value(u"mode"_s).toString();
    const auto protocol = values.value(u"protocol"_s).toString();
    if ((mode != u"system" && mode != u"direct" && mode != u"proxy") || (protocol != u"http" && protocol != u"socks5"))
        return zh ? u"请选择代理模式和协议"_s : u"Select a mode and protocol"_s;
    fallback = mode == u"proxy" ? Custom : mode == u"direct" ? Direct : System;
    socks = protocol == u"socks5";
    for (auto key : {u"via"_s, u"bypass"_s}) {
        const auto target = key == u"via" ? Custom : Direct;
        static const QRegularExpression sep(uR"([,，;；\s]+)"_s);
        for (const auto& item : values.value(key).toString().split(sep, Qt::SkipEmptyParts)) {
            const bool wildcard = item.startsWith(u"*.");
            auto domain = normalize(wildcard ? item.mid(2) : item);
            if (domain.isEmpty() || (wildcard && !QHostAddress(domain).isNull()))
                return zh ? u"域名格式有误，请填写 example.com 或 *.example.com"_s : u"Use example.com or *.example.com"_s;
            if (wildcard)
                domain.prepend(u"*."_s);
            if (rules.contains(domain) && rules.value(domain) != target)
                return (zh ? u"域名规则冲突，检查 "_s : u"Conflicting rules for "_s) + domain;
            rules.insert(domain, target);
        }
    }
    const auto address = values.value(u"host"_s).toString().trimmed();
    const auto number = values.value(u"port"_s).toString().trimmed();
    user = values.value(u"user"_s).toString().trimmed();
    password = values.value(u"password"_s).toString();
    if (address.isEmpty() && number.isEmpty() && fallback != Custom && !rules.values().contains(Custom)
        && user.isEmpty() && password.isEmpty())
        return {};
    host = normalize(address);
    port = number.toUShort();
    if (host.isEmpty() || !port)
        return zh ? u"请填写代理地址和 1 到 65535 之间的端口"_s : u"Enter a proxy host and a port from 1 to 65535"_s;
    if (user.isEmpty() && !password.isEmpty())
        return zh ? u"请填写代理用户名"_s : u"Enter the proxy username"_s;
    if (socks && (user.toUtf8().size() > 255 || password.toUtf8().size() > 255))
        return zh ? u"SOCKS5 用户名或密码过长"_s : u"SOCKS5 username or password too long"_s;
    return {};
}

} // namespace downloads
