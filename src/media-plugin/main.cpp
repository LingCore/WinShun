// WinShunMediaDecode.exe: the winshun.media plugin in the plugin library
// (package/, "媒体预览增强"; not in the setup).
//
// Two modes in one small standalone Win32 binary (no Qt):
//   --plugin  WinShun plugin protocol (mode: once): reports whether the LGPL
//             FFmpeg runtime is ready without loading the FFmpeg DLLs.
//   --decode  Launched directly by VideoView inside a Job Object whenever
//             Windows' Media Foundation cannot play a video or audio file.
//             Reads JSON commands from stdin, writes BGRA32 preview frames to
//             shared memory, plays audio via miniaudio (WASAPI), and writes
//             JSON events to stdout.

#include "Decoder.h"
#include "winshun.h"

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>

namespace {

using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

class MediaPlugin : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.media"; }

    Items query(const Query&) override
    {
        std::wstring missing;
        const bool ok = ws::mediadec::ffmpegRuntimePresent(&missing);
        const bool zh = chinese();
        Items items;
        if (ok) {
            items.push_back(Item("status",
                zh ? "媒体预览增强已就绪" : "Media preview decoder is ready",
                zh ? "空格预览遇到系统播不了的视频（如索尼 H.265 10-bit 4:2:2 + LPCM、MKV、MOV）时自动接管"
                   : "Automatically handles videos Windows cannot play in Space preview (Sony H.265 10-bit 4:2:2 + LPCM, MKV, MOV)")
                .withIcon("ph:film-strip")
                .withUrl("winshun:settings"));
        } else {
            items.push_back(Item("missing",
                zh ? "缺少 FFmpeg 解码组件，请重新安装本插件" : "FFmpeg decoder files are missing; reinstall this plugin",
                zh ? "缺失文件：" + winshun::utf8(missing) : "Missing: " + winshun::utf8(missing))
                .withIcon("ph:warning")
                .withUrl("winshun:settings"));
        }
        return items;
    }
};

int runDecodeWorker()
{
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    ::_setmode(::_fileno(stdin), _O_BINARY);
    ::_setmode(::_fileno(stdout), _O_BINARY);

    std::mutex outMutex;
    auto emit = [&](const std::string& line) {
        std::lock_guard lock(outMutex);
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    };

    ws::mediadec::Decoder decoder(emit);

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const auto parsed = Json::parse(line);
        if (!parsed || !parsed->isObject())
            continue;
        const Json& msg = *parsed;
        const std::string& cmd = msg["cmd"].toString();
        if (cmd == "open") {
            ws::mediadec::OpenParams p;
            p.path = msg["path"].toString();
            p.shmName = msg["shm"].toString();
            p.targetWidth = static_cast<int>(msg["w"].toNumber(960));
            p.targetHeight = static_cast<int>(msg["h"].toNumber(540));
            p.volume = msg["volume"].toNumber(1.0);
            p.muted = msg["muted"].toBool(false);
            p.autoPlay = msg["autoPlay"].toBool(true);
            decoder.open(std::move(p));
        } else if (cmd == "play") {
            decoder.setPlaying(true);
        } else if (cmd == "pause") {
            decoder.setPlaying(false);
        } else if (cmd == "seek") {
            decoder.seek(msg["pos"].toNumber(0.0));
        } else if (cmd == "volume") {
            decoder.setVolume(msg["value"].toNumber(1.0));
        } else if (cmd == "mute") {
            decoder.setMuted(msg["value"].toBool(false));
        } else if (cmd == "size") {
            decoder.setTargetSize(static_cast<int>(msg["w"].toNumber(960)), static_cast<int>(msg["h"].toNumber(540)));
        } else if (cmd == "quit") {
            break;
        }
    }

    decoder.stop();
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--decode")
            return runDecodeWorker();
    }
    MediaPlugin plugin;
    return plugin.serve();
}
