# 媒体预览增强（`winshun.media`）

为 Win顺 的空格预览（`Space`）与预览窗（`Alt+P`）提供独立的 FFmpeg（LGPL）解码器兜底。

## 解决什么问题

- **相机专业视频**：索尼 XAVC HS / XAVC S 等 **H.265 10-bit 4:2:2 + LPCM 音频 MP4**、MOV、MXF、ProRes 等。
- **缺系统解码器**：未安装 Microsoft Store HEVC / AV1 / Web 媒体扩展的电脑，或精简版 / Windows N 系统。
- **视频有画面却没声音**：Windows 跳过音轨时，尝试同时播放画面和声音，例如 MP4 里的 ALAC 和 TS 里的 Opus。
- **音频兜底**：24-bit / 32-bit float / 多声道 WAV、FLAC、Opus 等。

## 工作方式

- 常规视频和音频继续优先使用 Windows 系统原生引擎，零额外负担。
- 系统引擎无法播放文件或只播画面时，Win顺 会按需启动独立的解码进程。若插件也找不到音轨，保留系统播放的画面。关闭预览或切换文件时，解码进程随即退出。
- 在搜索框输入 `media` 或 `解码` 可查看当前解码器是否就绪。

## 开源许可

插件源码采用 MIT 许可；随包动态链接的 FFmpeg 共享库采用 LGPLv2.1 许可，音频输出使用 miniaudio（Public Domain / MIT-0），许可正文见 `licenses/` 目录。
