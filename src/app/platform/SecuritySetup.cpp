#include "SecuritySetup.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>

#include <array>
#include <vector>

#include <windows.h>
#include <wbemidl.h>
#include <winevt.h>

using namespace Qt::StringLiterals;

namespace ws::diagnostics {
namespace {

template <typename T>
void release(T*& p)
{
    if (p)
        p->Release();
    p = nullptr;
}

QString bstr(const VARIANT& v)
{
    return v.vt == VT_BSTR && v.bstrVal ? QString::fromWCharArray(v.bstrVal) : QString();
}

} // namespace

QJsonArray securityProducts()
{
    QJsonArray out;
    // Called on an export's own thread (App: the diagnostics jthread).
    const HRESULT init = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWbemLocator* locator = nullptr;
    IWbemServices* services = nullptr;
    IEnumWbemClassObject* rows = nullptr;
    BSTR space = ::SysAllocString(L"ROOT\\SecurityCenter2");
    BSTR language = ::SysAllocString(L"WQL");
    BSTR query = ::SysAllocString(L"SELECT displayName, productState FROM AntiVirusProduct");
    if (SUCCEEDED(::CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator)))
        && SUCCEEDED(locator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services))
        && SUCCEEDED(::CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
            RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE))
        && SUCCEEDED(services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &rows))) {
        for (int n = 0; n < 16; ++n) {
            IWbemClassObject* row = nullptr;
            ULONG got = 0;
            if (FAILED(rows->Next(5000, 1, &row, &got)) || got == 0)
                break;
            VARIANT name;
            VARIANT state;
            ::VariantInit(&name);
            ::VariantInit(&state);
            row->Get(L"displayName", 0, &name, nullptr, nullptr);
            row->Get(L"productState", 0, &state, nullptr, nullptr);
            QJsonObject product {{u"name"_s, bstr(name)}};
            if (state.vt == VT_I4 || state.vt == VT_UI4) {
                // 0xAABBCC: BB 0x10 on (0x00 off, 0x01 snoozed), CC 0x00 up to date.
                const quint32 value = state.vt == VT_I4 ? static_cast<quint32>(state.lVal) : state.ulVal;
                product[u"state"_s] = u"0x%1"_s.arg(value, 6, 16, u'0');
                product[u"on"_s] = (value & 0x1000) != 0;
                product[u"up_to_date"_s] = (value & 0x10) == 0;
            }
            out.append(product);
            ::VariantClear(&name);
            ::VariantClear(&state);
            row->Release();
        }
    }
    release(rows);
    release(services);
    release(locator);
    ::SysFreeString(query);
    ::SysFreeString(language);
    ::SysFreeString(space);
    if (SUCCEEDED(init))
        ::CoUninitialize();
    return out;
}

QStringList extractWinShunFiles(const QString& xml)
{
    static const QRegularExpression ownFile(u"[^\\\\/\"'<>|:*?\\s]*winshun[^\\\\/\"'<>|:*?\\s]*\\.(?:exe|dll)"_s,
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression pluginFile(
        u"winshun[\\\\/]plugins[\\\\/]([^\\\\/\"'<>|:*?\\s]+)[\\\\/](?:[^\\\\/\"'<>|:*?\\s]+[\\\\/])*([^\\\\/\"'<>|:*?\\s]+\\.(?:exe|dll))"_s,
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression elevatedPluginFile(
        u"winshun elevated plugins[\\\\/][^\\\\/\"'<>|:*?\\s]+[\\\\/]([^\\\\/\"'<>|:*?\\s]+)[\\\\/](?:[^\\\\/\"'<>|:*?\\s]+[\\\\/])*([^\\\\/\"'<>|:*?\\s]+\\.(?:exe|dll))"_s,
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression elevatedHashSuffix(u"-[0-9a-f]{8}$"_s, QRegularExpression::CaseInsensitiveOption);

    QSet<QString> files;
    for (auto it = ownFile.globalMatch(xml); it.hasNext();)
        files.insert(it.next().captured(0));
    const auto addPluginMatches = [&](const QRegularExpression& re, bool stripHash) {
        for (auto it = re.globalMatch(xml); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const QString fileName = m.captured(2);
            if (fileName.contains(u"winshun"_s, Qt::CaseInsensitive)) {
                files.insert(fileName);
                continue;
            }
            QString pluginId = m.captured(1);
            if (stripHash)
                pluginId.remove(elevatedHashSuffix);
            files.insert(u"winshun-plugin:"_s + pluginId + u':' + fileName);
        }
    };
    addPluginMatches(pluginFile, false);
    addPluginMatches(elevatedPluginFile, true);

    QStringList names(files.cbegin(), files.cend());
    names.sort(Qt::CaseInsensitive);
    return names;
}

QJsonArray programBlocks(int days, int most)
{
    struct Source {
        const wchar_t* channel;
        QString name; // as written into the summary
        const char* ids;
    };
    const std::array<Source, 3> sources {{
        {L"Microsoft-Windows-Windows Defender/Operational", u"Defender"_s, "1116 1117 1121 1123"},
        {L"Microsoft-Windows-CodeIntegrity/Operational", u"CodeIntegrity"_s, "3033 3077"},
        {L"Microsoft-Windows-AppLocker/EXE and DLL", u"AppLocker"_s, "8004"},
    }};
    static const QRegularExpression systemTime(u"SystemTime=['\"]([^'\"]+)['\"]"_s);
    QJsonArray out;
    std::vector<wchar_t> buffer(16384);
    for (const Source& source : sources) {
        QStringList ids;
        for (const QString& id : QString::fromLatin1(source.ids).split(u' '))
            ids << u"EventID=%1"_s.arg(id);
        const QString query = u"*[System[(%1) and TimeCreated[timediff(@SystemTime) <= %2]]]"_s.arg(ids.join(u" or "_s))
                                  .arg(static_cast<qint64>(days) * 86'400'000);
        const EVT_HANDLE results = ::EvtQuery(nullptr, source.channel, reinterpret_cast<LPCWSTR>(query.utf16()),
            EvtQueryChannelPath | EvtQueryReverseDirection);
        if (!results)
            continue; // no such log here, or not ours to read
        std::array<EVT_HANDLE, 16> events {};
        int seen = 0;
        while (out.size() < most && seen < 2000) {
            DWORD returned = 0;
            if (!::EvtNext(results, static_cast<DWORD>(events.size()), events.data(), 2000, 0, &returned))
                break;
            for (DWORD i = 0; i < returned; ++i, ++seen) {
                DWORD used = 0;
                DWORD count = 0;
                BOOL rendered = ::EvtRender(nullptr, events[i], EvtRenderEventXml, static_cast<DWORD>(buffer.size() * sizeof(wchar_t)),
                    buffer.data(), &used, &count);
                if (!rendered && ::GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
                    buffer.resize(used / sizeof(wchar_t) + 1);
                    rendered = ::EvtRender(nullptr, events[i], EvtRenderEventXml, static_cast<DWORD>(buffer.size() * sizeof(wchar_t)),
                        buffer.data(), &used, &count);
                }
                ::EvtClose(events[i]);
                if (!rendered || out.size() >= most)
                    continue;
                const QString xml = QString::fromWCharArray(buffer.data());
                const QStringList names = extractWinShunFiles(xml);
                if (names.isEmpty())
                    continue; // not about Win顺 or its plugins: never written out
                static const QRegularExpression eventId(u"<EventID[^>]*>(\\d+)</EventID>"_s);
                out.append(QJsonObject {{u"time"_s, systemTime.match(xml).captured(1)}, {u"log"_s, source.name},
                    {u"id"_s, eventId.match(xml).captured(1).toInt()}, {u"files"_s, QJsonArray::fromStringList(names)}});
            }
        }
        ::EvtClose(results);
    }
    return out;
}

} // namespace ws::diagnostics
