# Win顺 0.61.0 发布验证

正式版在 Windows 11 上用 MSVC 2022 和 Qt 6.12.0 构建。工作区与 GitHub 远端（`LingCore/WinShun` 与 `LingCore/WinShun-plugins`）分支均只有 `main`（`menu-first-show` 已合并至 `main`，残留空目录 `.worktrees/menu-first-show` 已清理）。本次主程序发布提交为 `4e1b7867`（标签 `v0.61.0`），推送方式为默认**正常推送（分批）**。

## 对应功能的回归

- 合并后在隔离目录 `build/release061` 完成全量编译（3593/3593），本次改动涉及的 11 项回归测试全部通过：`tst_popupreveal_gpu`、`tst_popupreveal_software`、`tst_pointerrowkeys`、`tst_listrownames`、`tst_clipselect`、`tst_pinclipboard`、`tst_clipboardholdpick`、`tst_launchernavigation`、`tst_keyrouter`、`tst_encoding`、`tst_scoopinstall`，以及 `tst_core` 新增的 `hotkeySteps` 用例。
- **环境受限未覆盖子项**：在隔离执行环境中，`tst_core` 329/332 通过，3 项与本次改动无关的旧沙箱提取器用例（`docExtractorSandbox`、`docExtractorReadsLargeAlone`、`contentIndexerReadsCopiesOnce`）受隔离桌面限制失败，与 0.60.0 基线一致。

## 截图与官方插件

- 本次改动聚焦剪贴板 OLE 延迟读取、按住快捷键选条、键鼠协同、屏幕阅读器无障碍与右键菜单首帧防白闪，无新增或改版界面，沿用现有已核验海报。
- 逐一比对所有官方可选插件源码与共享头文件依赖，确认仅 **剪贴板同步 `winshun.sync` 1.0.2**（`1.0.1 → 1.0.2`，`minWinShun: 0.42.0`，415,900 字节，SHA256 `18171f33320727e5936be6f52629e0fc235b0f59297c6927ed72482f74015bbb`，权限不变）有实际改动：采用 OLE 后台直取图片位图且无在线设备时不打开剪贴板（#538）。
- `tools/check.py --online winshun.sync` 校验 0 错误，已发布至 `LingCore/WinShun-plugins`（提交 `9d2632d`，工作流 [46819426882](https://github.com/LingCore/WinShun-plugins/actions/runs/46819426882)），并核对线上 `index.json` 已更新至 `1.0.2`。

## 安装与升级

- 隔离安装器测试 `tools/verify-installer.ps1` **6/6 通过**（`plain-update`、`own-programs-running`、`library-loaded-elsewhere`、`file-read-by-another`、`file-nobody-may-touch`、`delta-setup`）。
- 便携包 `WinShun-0.61.0-x64-portable.zip` 核对仅含发布文件与空 `data/README.txt`，不含索引、设置或剪贴板历史；部署目录 `WinShun.exe` SHA256 为 `9a3f0e84812dccf4f5eccc25b91643363492213246f91ae4357278fb1cc2f645`。
- 从 `0.60.0`、`0.59.0`、`0.58.0` 生成的 3 份增量包（8,010,127 / 10,018,987 / 10,382,700 字节）均经 `WinShunDelta apply` 实际还原并逐文件哈希比对一致。
- **未覆盖的项**：经用户确认，本次跳过本机 `tools/verify-installed-upgrade.ps1 -Mode InApp` 真实应用内升级实测；便携版自更新、安装向导、仅当前用户安装模式与 `-Hold` 真实占用升级亦未单独实测。[0.61.0 发布说明](../../release-notes/v0.61.0.md)

## 发布后核对

- **GitHub Release**：`v0.61.0` 已公开并设为最新正式版（`draft: false`），标签指向 `4e1b7867fa22cbf67a68ec6805a5ba65dd090810`，说明末尾含 3 份增量包的 `<!-- winshun-delta 1 ... -->` 且不含 `winshun-push now`；8 个附件大小与 SHA256 全部与本地 `SHA256SUMS.txt` 一致。[GitHub Release](https://github.com/LingCore/WinShun/releases/tag/v0.61.0)
- **CNB 国内镜像**：8/8 个附件全部上传完成，并经无令牌回检下载逐一比对 SHA256 一致。[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases/tag/v0.61.0)
- **Scoop 清单**：在隔离工作树更新至 `0.61.0` 并推送（`9a94c340`），便携包 SHA256（`361dfd79c5cebd11fa1a103dba8741507bf468eb6d8620ba81f09857471ba570`）与正式发布一致。[Scoop 清单](https://github.com/LingCore/WinShun/blob/main/bucket/winshun.json)
- **官网更新源**：`lcstp.com` 安装版与便携版接口均已同步至 `v0.61.0`，文件名、大小与 SHA256 与 `SHA256SUMS.txt` 完全吻合，正文含 `winshun-delta` 隐藏行、无 `winshun-push now`。[安装版更新源](https://lcstp.com/updates/winshun/stable.json?platform=windows&arch=x64&osVersion=10.0.22631) · [便携版更新源](https://lcstp.com/updates/winshun/stable.json?platform=windows&arch=x64&osVersion=10.0.22631&package=portable)
- **Issue 处理**：已回复并关闭 [#537](https://github.com/LingCore/WinShun/issues/537)、[#538](https://github.com/LingCore/WinShun/issues/538)、[#539](https://github.com/LingCore/WinShun/issues/539)。WinGet `0.61.0` 清单待上游自动同步审核。