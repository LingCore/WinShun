# 一言 · One line

点插件开关旁的 **设置**，在「搜索框文字」里写一句话，或点击变量插入到光标处。预览满意后点 **保存**。清空后保存可恢复默认提示。

- 只看时间日期可以用 `{日期} {星期} · {时间}`。想让短句前带上星期，可以用 `{星期} · {一言}`。
- 来源选 **我的句库**，每行一句，或追加 UTF-8 TXT 文件。空行和重复项会自动跳过，合并后最多 65,536 个 UTF-16 单元。导出的是正在编辑的句子。点取消不会改动原设置。
- 内置短句和自己的句子支持顺序循环、随机每轮不重复。每次唤出、每小时、每天或每隔 1 至 1440 分钟或小时换一句。定时轮换会在插件数据目录保存进度，不另存句子。
- 默认离线。选 **在线一言** 后勾选分类，显示短句时才向 [Hitokoto](https://developer.hitokoto.cn/sentence/) 请求随机中文短句。只发送分类和长度限制，网站可见 IP。预览不联网。请求至少间隔 10 秒，失败后至少等一分钟，期间使用内存缓存或本地内容。
- 文字太长时，输入 `一言` 加空格看完整内容。窗口和文件权限用于设置界面和读写你选择的 TXT 文件。

Open **Settings** next to the plugin switch. Type a phrase or insert fields at the caret. Try `{date} {weekday} · {time}` or `{weekday} · {quote}`. Preview your changes and save. Save an empty pattern to restore the default.

Choose built-in quotes, your own lines or Chinese quotes from Hitokoto. Import appends UTF-8 TXT files, skipping blank lines and duplicates. Export writes the current draft. Cycle or shuffle local lines on open, hourly, daily or after a custom number of minutes or hours. Timed local lists remember their position.

Local by default. Only online quotes use the network. The service sees your IP, category choices and length limit. File access is for the TXT files you choose. Type `yiyan` followed by a space to see the full line.
