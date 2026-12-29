#pragma once

#include "Engine.h"
#include "winshun.h"

#include <algorithm>

namespace shunsync::pairing {

inline std::string spaced(const std::string& digits)
{
    return digits.size() == 6 ? digits.substr(0, 3) + " " + digits.substr(3) : digits;
}

inline std::string address(const std::string& ip, std::uint16_t port)
{
    return port == kTcpPort ? ip : ip + ":" + std::to_string(port);
}

inline std::string review(std::uint64_t id, bool zh)
{
    return (zh ? "配对 #" : "pair #") + std::to_string(id);
}

inline const PairView* reviewed(const Snapshot& s, const std::string& words)
{
    const auto it = std::ranges::find_if(s.pairs, [&](const PairView& p) {
        return p.incoming && (words == review(p.id, true) || words == review(p.id, false));
    });
    return it == s.pairs.end() ? nullptr : &*it;
}

inline const PairView* pending(const Snapshot& s)
{
    const auto it = std::ranges::find_if(s.pairs, [](const PairView& p) {
        return p.incoming && p.stage == PairView::Stage::Confirm;
    });
    return it == s.pairs.end() ? nullptr : &*it;
}

// The host follows the old keyboard row on a live refresh (#113). Enter
// there may open the request, but can neither grant it nor pause sync.
inline std::string selfAction(const Snapshot& s)
{
    return pending(s) ? "reviewPair" : s.paused ? "resume" : "pause";
}

inline winshun::Item request(const PairView& p, const std::string& name, bool zh)
{
    const auto code = spaced(p.sas);
    return winshun::Item("pair-" + std::to_string(p.id),
        zh ? "确认码 " + code + " · 「" + name + "」请求加入" : "Code " + code + " · " + name + " wants to join",
        zh ? "两台电脑的数字一致才按 Enter 同意 · Ctrl+Enter 拒绝" : "Enter agrees only if both codes match · Ctrl+Enter declines")
        .withSubtitleAway(zh ? "选中这行核对数字，按 Enter 同意，或直接点击这行" : "Compare the codes, then select this row and press Enter or click it")
        .withIcon("ph:handshake")
        .withData(winshun::Json::Object {{"pair", static_cast<double>(p.id)}})
        .withActions({{"accept", zh ? "同意加入" : "Agree", "Enter"}, {"decline", zh ? "拒绝" : "Decline", "Ctrl+Enter"}});
}

} // namespace shunsync::pairing
