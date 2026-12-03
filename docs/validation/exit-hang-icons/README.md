# 退出 Win顺 一直退不掉（2026-12-03）

## 现象

本机退出 Win顺（`--quit`）后，主进程一直不结束。它还占着单实例锁，再启动 Win顺 只是把命令转给这个卡住的进程，所以看起来“打不开”；要求的重启也不会发生。同一时间，本机有 3 个资源管理器文件夹窗口无响应。

## 原因

调用栈（cdb `~*kc`）：

- 界面线程：`QObject::~QObject` → `QQuickPixmap::clear` → `QThread::wait`，在等 Qt 的图片读取线程。
- 图片读取线程（`QQuickPixmapReader`）：`FileIconProvider::requestImage` → `CShellItem::GetImage` → `SHAddIconsToCache` → `CThumbnailCache::_AcquireInitializationMutex` → `CNamedMutex::Acquire`，在等系统缩略图缓存的初始化锁。这把锁被无响应的资源管理器窗口占着，本机任何进程通过外壳取图标都会卡在这里。

图标提供器是同步提供器，运行在每个引擎唯一的 Qt 图片线程上。这个外壳调用不返回，同一引擎后面的图片全都加载不出来；退出时 Qt 要等这个线程结束，于是永远等下去。

剪贴板独立显示进程的图标请求由主进程的 `ClipboardDisplay` 处理，它的线程池在析构时也是无限等待，属于同一类问题。

## 修复

- `FileIconProvider` 改为 `QQuickAsyncImageProvider`：缓存里已有的图标当场返回；没有的交给自带的 3 线程池，这个线程池永不析构，退出时不等它。每个提供器的缓存用 `shared_ptr` 保存，引擎销毁后仍在做的任务照常写回缓存，但不再通知任何人。
- `ClipboardDisplay`：任务通过一个加锁的 link 找回显示对象，析构时先清空 link；正在做的图标最多等 2 秒，等不到就把线程池留下，不再等它。所有请求共用一个缓存（以前每个请求都新建一个提供器，从来命中不了缓存）。
- 退出兜底 `platform/ExitWatch.h`：事件循环结束 30 秒后，如果收尾还没完成，看守线程依次写完设置、放开单实例锁、执行要求的重启，然后记一行日志并结束进程。

## 验证

- 先写测试，在旧实现上复现：`tst_commandicons` 的 `aStuckLookupHoldsNothingUp` 让一个图标查找卡住，旧实现下第二个图标 3 秒内一直加载不出来（FAIL）。新实现下通过：第二个图标照常显示，引擎在 1 秒内销毁完毕，不等卡住的那个查找。
- 真实程序 A/B，系统缩略图缓存仍卡着时跑 `WinShun.exe --preview-results <目录> --renderer d3d11`：
  - 已安装的 0.63.0：出完图后进程 60 秒仍未结束，界面线程卡在 `QQuickPixmap::clear` → `QThread::wait`。
  - 本次构建：4.8 秒正常退出，0 条 QML 警告。两边出的图一致（只有时间戳不同）。
- `tst_exitwatch`：按时完成不会被截断；超时后只截断一次；完成与超时同时发生时，两边只有一边生效（循环 200 次）。
- `tst_foldermenu`（QML 里用真实外壳图标）通过；`tst_commandicons` 中不依赖外壳的 5 项通过。

## 没有覆盖的

- `tst_commandicons` 中依赖外壳取图标的 3 项（`thumbnailsOfTypesWithAHandler`、`resolvesProgramsWithoutRunningThem`、`missingAndOfflineProgramsKeepAnIcon`），本机缩略图缓存卡着时会卡住；调用栈与上文相同，与本次改动无关。等资源管理器恢复后再跑。
- 剪贴板独立显示进程的图标路径没有实跑（完整探针要弹出系统浮窗、注入按键）。改动只涉及线程归属和析构顺序，请求与应答流程不变。
- `ExitWatch` 的 30 秒截断没有在真实程序里触发过：已知的卡住原因修好后，无法稳定制造退出卡死。
