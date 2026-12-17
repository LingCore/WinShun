# 限定搜索结果

通过扩展名或排除词缩小已有的文件搜索结果。

## Sub-features

- FILTER-01 用 `ext:` 精确限定扩展名。
- FILTER-02 用 `!` 排除名称含指定词的文件。

## How to get to it (user POV)

切换到「文件」，按 Ctrl+A 替换搜索词，先输入 `ext:wspack`，再替换为 `wsproof-report !draft`。

## Driving it with desktop.py

Preconditions: [启动流程](../SKILL.md)已准备样本，已进入「文件」。

- 运行 `py -3 tests/live/file-search/desktop.py`。核对 `05-extension.png` 及同名 JSON，`ext:wspack` 只返回两个后缀为 `.wspack` 的文件。
- 在 `06-exclude.png` 中确认只剩 `wsproof-report.txt`，与 `01-name.json` 对比确认草稿被排除。

## Gotchas

`ext:` 后输入不带点的扩展名。指定目录时，第一项使用对应后缀和该目录的预期文件数。`!draft` 前保留空格。
