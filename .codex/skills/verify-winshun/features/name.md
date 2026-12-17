# 按文件名查找

用户输入文件名的一部分即可找到不同格式的同名或近似文件。

## Sub-features

- NAME-01 打开空白搜索框。
- NAME-02 通过名称片段找到不同后缀的报告。

## How to get to it (user POV)

打开 Win顺，确认当前范围是「全部」，输入 `wsproof-report`。

## Driving it with desktop.py

Preconditions: 已按[启动说明](../SKILL.md)构建，桌面可交互。

- 运行 `py -3 tests/live/file-search/desktop.py`，查看 `00-open.png` 中的空输入框和「全部」。
- 查看 `01-name.png`，输入框为 `wsproof-report`，列表中应有 `wsproof-report.txt` 和 `wsproof-report-draft.md`。核对 `01-name.json` 中的两条路径。

## Gotchas

窗口已出现时索引可能尚未就绪。两个报告都出现才继续核对后续搜索。
