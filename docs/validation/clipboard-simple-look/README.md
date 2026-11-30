# 剪贴板“简洁样式”与鼠标手势设置的标签（2026-11-30）

用户反馈两件事：鼠标手势设置里，画手势的区域滚到页标签底下时标签点不动；剪贴板希望像 Windows 自带的那样简洁（隐藏按钮、类型图标、来源时间、截图标记、底部栏，图片不显示名字，图文一样高）。

## 鼠标手势设置：标签点不动

| 检查 | 结果 |
|---|---|
| `ctest -R ^tst_gesturepad$`（改前） | 3 项失败：标签上、列表边缘外、打开的面板上按下都开始画手势 |
| `ctest -R "^(tst_gesturepad\|tst_gestures)$"`（改后） | 全部通过 |
| `WinShunGestures.exe --editor --preview <png> --page 1 --scroll 180 --click-at 233,119 --app-dir "C:\Program Files\WinShun"` | 旧版 `page now: 1`（点不动），新版 `page now: 2` |
| 同上加 `--draw ULUL` | 画板照常记录手势（拖动中截图有轨迹和方向） |

## 剪贴板简洁样式

设置 › 剪贴板 › 记录 › 粘贴动作与列表显示 › 简洁样式（`Clipboard/Simple`，默认关）。

| 检查 | 结果 |
|---|---|
| `WinShun.exe --preview-results <dir> --clipboard-send --renderer d3d11` | 退出码 0，0 条警告。新增断言：顶上没有按钮、没有底部栏和快捷键按钮、文字没有类型图标；底部栏的高度让给列表（窗口按原行数变矮）；长文字两行并省略、短文字一行；图片不显示名字；“小”缩略图时图片行和文字行一样高、缩略图高于图标；提示消息出现时底部栏出现、3 秒后消失；选中条目时底部栏出现；关掉后恢复原样 |
| `--preview-settings <dir> --page 7`（中文、`--english`） | 新开关在“剪贴板大小”上面，说明两行内排下，无警告 |
| `ctest -R "^(tst_settings\|tst_aisettings\|tst_numberhints)$"` | 全部通过 |

简洁样式（标准缩略图）：

![简洁样式](clipboard-simple.png)

简洁样式 + 图片缩略图“小”（图片行和文字行一样高）：

![简洁样式，小缩略图](clipboard-simple-small.png)

没做真实键鼠实测：改动只在界面布局和显示，离屏夹具跑的是正式 QML 和真实剪贴板对象。
