# 一言 · One line

在插件卡片的「搜索框文字」里写一句话，或组合变量，例如 `{日期} {星期} · {时间}`。清空后恢复原提示。输入 `一言` 加空格看完整文字。

- `{一言}` 从「我的句子」里选一句，每行写一句，留空用内置短句。可按唤出、小时或日期更换。
- 默认离线。选「在线一言」并勾选分类后，含短句的格式才会向 [Hitokoto](https://developer.hitokoto.cn/sentence/) 请求中文短句。网站会看到 IP、分类和长度限制。搜索词、自写的句子和文件信息都不会发送。
- 在线请求至少间隔 10 秒，失败后至少等一分钟。只在进程内保留最近成功的短句，取不到时先显示本地内容。没有选中分类时只用本地内容。
- 需要支持 `searchPlaceholder` 的 Win顺。插件在严格沙箱中运行，只声明网络权限。

Set the empty search box text to a phrase or combine `{date}`, `{weekday}`, `{time}` and `{quote}`. Type `yiyan` followed by a space to view the full line. Leave the pattern blank to restore the default.

Local by default. Add one phrase per line or use the built-in phrases. Rotate on open, hourly or daily. Optional Chinese quotes come from Hitokoto. Only categories and a length limit are sent. The service sees your IP. Recent results stay in memory.
