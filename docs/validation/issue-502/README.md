# #502 备份恢复时选内容、带密钥、云端列表操作 · 验证

2026-11-28，本机 Windows 11，Qt 6.12.0 Release，`build/release`。

## 自动测试（只跑相关套件）

```
./scripts/build.ps1 -Tests 'tst_backup$|tst_backupservice|tst_cloudbackup'
tst_backupservice  Passed
tst_cloudbackup    Passed
tst_backup         Passed
```

- `tst_backup`：键和文件归到五个部分（设置、搜索的位置、收藏、插件、密码和密钥）；只恢复选中的部分时，没选的键和文件保持原样，全选时整份替换，什么都不选时设置文件不动；`describe` 读出时间、电脑、版本和各部分；密钥封装（AES-256-GCM，PBKDF2-HMAC-SHA256 60 万次）同样的内容和密码得到同样的字节，错密码、改过的字节都打不开；写入凭据管理器全有或全无。
- `tst_backupservice`：插件的 `backup_restore` 只回 `{pending:true}` 并发出 `restoreOffered`，等用户确认；取消后什么都不留；只选收藏时只换收藏；备份密码不同的密钥要输入那个密码才能恢复，错密码不动任何东西。
- `tst_cloudbackup`（真进程 + 假 WebDAV/GitHub）：状态行带份数；Enter 直接交给 Win顺 恢复；Ctrl+Enter 存到“下载”（测试用自己的临时文件夹，同名时加“ (2)”，不是备份名的路径拒绝）；Shift+Enter 先问、“不删除”回到列表、确认后只删那一份；卡片按钮是“立即备份 + 测试连接”，Win顺 声明 `statusLinks` 且连上后换成“查看备份”，点了回 `setQuery("cloud ")`。

测试的凭据都在 `WinShunTest-<uuid>/` 下，跑完删掉；`cmdkey /list` 核对没有遗留。

## 界面（离屏出图，隔离配置）

`WinShun.exe --preview-settings <dir> --backup-settings --renderer d3d11`，100%、150%、175% 和深色各跑一遍，0 个警告。预览把凭据根换成 `WinShunPreview-<uuid>/`，结束时删掉备份密码，不碰用户的条目。检查项：

- 短密码不收，8 位以上的备份密码存上后“备份插件的密码和密钥”打开；
- 一份用别的密码封装密钥的备份交给 `offer()` 后，App 收到插件的备份时调用的 `showSetting(常规, 0, "恢复设置")` 从别的页直接跳到这一行（不是“恢复默认设置”）；
- 问题行写明时间、来自哪台电脑、版本和文件名，每个部分一个开关，“密码和密钥”下面有密码框，没输入时“恢复并重启”不可点；
- 输错密码：行内红字“备份密码不对”，待恢复的备份还在，没有写 `restore`；
- 全部关掉：按钮不可点、密码框收起，确认时提示“至少选一项”；取消后问题行和解开的文件都没了；
- 两次输入的新密码不一样：说明文字提示，第二个框标红。

| 文件 | 内容 |
|---|---|
| `restore-ask-100.png` | 100%：恢复这份备份？各部分开关和备份密码框 |
| `restore-wrong-150.jpg` | 150%：输错备份密码后的提示 |
| `password-edit-dark.png` | 深色：设置新的备份密码，两次不一样 |

## 没有实跑的

- 装上云备份插件 1.2.0、连真实的 WebDAV/GitHub 走一遍：插件要 Win顺 0.54.0，本机构建还是 0.53.0；插件与 Win顺 之间的协议由 `tst_cloudbackup` 用真进程覆盖。
- 在隔离配置里真的“恢复并重启”带密钥的备份：会写 `WinShun/plugin/*` 凭据（全局，不随配置隔离），改由单元测试在测试根下覆盖。
