# 0.86.0 发布验证记录（2026-12-11）

## 本版内容

- 修复：显示器拔插、休眠唤醒或远程连接后截图整屏变黑（官网反馈 da227800，`38131d27`）。
- 修复：焦点在桌面整理软件（酷呆桌面）的窗口上时剪贴板一开就收起（官网反馈 04d7373a，`eefeb7e8`）。
- 修复：权限更高的窗口在前面时，鼠标手势拦下的右键补发不出去（#588，`0383205d`）。
- 修复：文档第二次预览没有格式（`082f0594`）；卸载软件遗留的文件类型显示成代号（`dbbdd3a2`）。
- 鼠标手势 2.9.0 划词工具条，默认关闭（`069dc337`，另 `672cf07b`：权限更高的窗口里不弹）。

## 打包

`scripts/release.ps1`，源码提交 `d9986d50`，**立即推送**（用户要求）。

- 合并后全量构建通过。安装器实测（`verify-installer.ps1`，自动）7 项全部通过。发布时有一次 `desktop-shortcut-removed` 因测试自己生成的 `.lnk` 被别的进程占用而报错（脚本随即停下，没有发出任何东西），重跑。
- 增量包：对 0.85.0、0.84.0、0.83.0，7.5–9.3 MB，逐文件还原比对通过。
- 测试 16 个全部通过：`tst_capture`、`tst_captureui_d3d11_1`、`tst_captureui_1.5`、`tst_captureui_d3d11_1.5`、`tst_captureui_idle_graphics`、`tst_capturesurface`、`tst_capturesettings`、`tst_capturekeys`、`tst_keyrouter`（含实机按键）、`tst_previewhost`、`tst_filetypename`、`tst_gestures`、`tst_gesturepad`、`tst_gestureclick`（含实机鼠标和管理员窗口用例）、`tst_qrencode`、`tst_encoding`。

## 线上核对

- GitHub Release `v0.86.0`：8 个附件的大小和 SHA256 与本地一致，标签指向 `d9986d50`，说明末尾有 `winshun-push now` 和 `winshun-delta` 两行。
- CNB 镜像 8 个文件；Scoop 清单 `d80ca7cb`。
- lcstp.com 安装版、便携版两个接口都给出 0.86.0（发布后约 7 分钟），校验值与 `SHA256SUMS.txt` 一致，第一个镜像是 cnb.cool。
- 插件库 index（签名通过）：截图与录屏 1.1.76、鼠标手势 2.9.0、开发工具 1.0.23、图片文字搜索 1.0.48、模型预览 1.0.1，权限没有新增。
- 官网反馈 04d7373a、da227800 已回复并归档；#588 已回复关闭。

## 打包成品实测

用打包出来的目录（不是构建目录）：

- 截图插件 1.1.76 在真实屏幕上 `--overlay-pixels --prewarmed` 逐像素核对通过。
- 主程序用隔离配置打开搜索框、剪贴板、设置窗口，正常退出，没有告警。

各修复自己的实测见对应提交：黑屏用过期的显示器句柄复现（`picturesNameTheMonitorsAsTheyAreNow`）；桌面剪贴板用同样结构的窗口复现，端到端连开 3 次都停住；#588 用管理员辅助进程在真实钩子上复现丢点击。划词工具条在 Windows 10 1809 虚拟机里装进 Win顺 实际操作过。

## 没有覆盖的

- 应用内升级实测（`verify-installed-upgrade.ps1`）没有跑：会替换本机装着的 Win顺，本次没有征得同意；安装脚本和更新代码这一版没有改动。
- 黑屏问题没有在真实拔插显示器的情况下验证。
- 酷呆桌面、Clover、Windows 11 26H2 没有实测。
- 划词工具条没有在 Chrome / Edge 里完整走一遍，多显示器和高缩放下没有实屏看过。
- 没有补拍海报。
