# 对话框定位文件时保留名称

![另存为对话框的搜索结果菜单](save-menu.png)

Windows 11、Qt 6.12.0 Release。隔离运行的 Win顺 通过搜索找到另一目录下的文件，用 `Ctrl+O` 打开结果菜单，向下选择“转到所在文件夹（保留文件名）”并回车。标准“另存为”窗口跳到目标目录，文件行出现短暂高亮。随后在该窗口点“保存”，`IFileSaveDialog::GetResult` 返回目标目录下原先填写的 `保存用草稿.txt`。

`tst_filedialog revealInSaveDialog` 覆盖跨目录、同目录内原本在视野外的文件、空文件名、类型筛选隐藏文件，以及隐藏的快捷方式与可见文件重名。测试通过高亮框下的辅助功能元素核对实际文件行，另行核对保存目标。旧式对话框的 `customNavigation` 和 `customRejectsMissingFolder` 也通过。
