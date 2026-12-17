# 按后缀查找并浏览结果

单独输入带点后缀，优先看到以它结尾的文件，仍能向下查看名称中包含该片段的其他结果。

## Sub-features

- SUFFIX-01 在「全部」优先显示后缀完整匹配的文件。
- SUFFIX-02 从「全部」切到「文件」时保留查询和匹配顺序。
- SUFFIX-03 向下浏览，核对最后一个完整匹配及其后面的相似项。

## How to get to it (user POV)

在「全部」输入 `.wspack`，按 Tab 切换到「文件」，按 ↓ 逐行移动。用指定目录时输入对应后缀。

## Driving it with desktop.py

Preconditions: 使用[默认样本或指定目录](../SKILL.md)。指定目录应只含待核对的 1 至 50 个目标文件，目录路径不能含分号。

- 运行 `py -3 tests/live/file-search/desktop.py`。在 `02-all.json` 中，`report.wspack`、`sheet.wspack` 均应排在 `.wspackignore`、`.wspack-metadata.yaml` 前。
- 按 Tab 后查看 `03-files.png`。应选中「文件」，查询保持不变，前两条仍是目标文件。
- 核对 `04-boundary.png`，向下浏览能看到两个相似项。核对指定目录时，用 `expected.json` 对照两种范围的前 N 个完整路径，逐张检查滚动截图。

## Gotchas

「不限」包括相似项。顺序检查以完整路径为准，目标文件之间的次序可能随修改时间改变。脚本支持单段字母数字、下划线和连字符后缀，`.txt`、`.md`、`.yaml` 留给样本。只有一个目标时省略 `04-last`。
