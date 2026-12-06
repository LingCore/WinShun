# 结果行缺图标（0.69.0 反馈）

现象：搜索后某个程序那一行没有图标（反馈里是网易云音乐），重启 Win顺 后搜同一个词仍然没有。

根因：进程里第一批图标是几个线程同时向 Windows 要的。Windows 为第一个线程准备图标缓存时，对其余线程答“还没好”（`E_PENDING`），或答“成功”却给一张通用占位图（Windows 10 上可能是空图）。旧代码把它当成该程序的图标记到退出。

验证（Windows 11，Qt 6.12.0）：

| 项目 | 改动前 | 改动后 |
|---|---|---|
| `tst_commandicons theFirstIconsAskedTogetherAreTheirOwn`（6 个程序同时取首批图标，逐个与单独取的结果比对） | 10 次失败 8 次 | 30 次全过，另一轮 60 次全过 |
| `aLookupThatDoesNotComeBackIsNamed`（单个查询卡住时日志点名） | 失败（无任何记录） | 通过 |
| `tst_commandicons` 全套、`tst_pooledimageresponse`、`tst_encoding` | — | 全过 |
| `WinShun.exe --preview-results <dir> --icon-stand-in --renderer d3d11`（100%/150%/200%） | — | 全过：占位字形 24 px，居中在 32 px 图标位；图标回来后换回 |

`stand-in-150.png`：第一行的图标查询被故意卡住时显示的占位字形（150%）。

未验证：没有在 Windows 10 上复现“空图”本身（本机 Windows 11 给的是通用占位图）；“没有可见像素的图不算图标”这条保护没有能造出真实素材的测试。
