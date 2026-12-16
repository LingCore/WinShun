"""Checks what winshun.semantic says when Win顺 lists no documents for it: the
reason that holds, not "看看下面的文件夹和文件类型" whatever it is (a user
with no folders and 文档 chosen was shown that for good: Win顺 ran without the
index service, so its content index held no file of this PC at all).

Runs WinShunSemantic.exe by itself against a made-up Win顺 (the one of
verify_semantic_keep.py), at rest, whose content index lists nothing; only
what its index_status says about the content index changes:

- disks: how many of this PC's disks the content index reads (0: none, the
  disks are walked: no index service, no administrator rights; or none is
  NTFS). Absent while Win顺 does not know yet, or from a Win顺 before it.
- local: whether this PC's files are taken in at all (建立内容索引), not only
  the network places'.
- documents: whether Word, Excel, PowerPoint, PDF and WPS files are read.

    python tests/live/semantic-plugin/verify_semantic_empty.py build/<dir>/WinShunSemantic.exe

Exit code 0 when every check held.
"""
import os, sys, tempfile, threading, time
from http.server import ThreadingHTTPServer

from verify_semantic_keep import Model, Plugin, WinShun, check, failures


class Told(WinShun):
    """A Win顺 at rest that lists nothing, and says `content` about its content index."""

    def __init__(self, content):
        super().__init__()
        self.content = content

    def answer(self, name, args):
        out = super().answer(name, args)
        if name == 'index_status':
            out['content_index'].update(self.content)
        return out


def row(p, fits, seconds=10):
    """The status row once it fits (or the last one seen)."""
    end = time.time() + seconds
    while True:
        rows = p.rows()
        if rows and fits(rows[0]) or time.time() > end:
            return rows[0] if rows else {'title': '', 'subtitle': ''}
        time.sleep(0.1)


def main():
    exe = os.path.abspath(sys.argv[1])
    server = ThreadingHTTPServer(('127.0.0.1', 0), Model)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    endpoint = 'http://127.0.0.1:%d/v1' % server.server_address[1]
    nothing = '没有要建索引的文件'
    cases = [
        # (what Win顺 says, the plugin's folders, its types, what the row must say, what it must not)
        ({}, '', 'documents', lambda r: r['title'] == nothing, 'a Win顺 that does not say: as before'),
        ({'disks': 0, 'documents': True}, '', 'documents',
         lambda r: '这台电脑' in r['title'] and '搜索范围' in r.get('subtitle', ''), 'no disk read: the settings page is named'),
        ({'disks': 0, 'documents': True, 'files': 0}, 'D:\\工作', 'notes',
         lambda r: '这台电脑' in r['title'], 'no disk read wins over the folders'),
        ({'local': False, 'disks': 0, 'documents': True}, '', 'documents',
         lambda r: '这台电脑' in r['title'] and '建立内容索引' in r.get('subtitle', ''), 'only network places indexed: 建立内容索引 is named'),
        ({'disks': 2, 'documents': False, 'files': 300}, '', 'documents',
         lambda r: 'Word' in r['title'] and '搜索文档' in r.get('subtitle', ''), 'documents not read: 搜索文档 is named'),
        ({'disks': 2, 'documents': True, 'files': 300}, 'D:\\工作', 'documents',
         lambda r: '只看这些文件夹' in r['title'], 'folders chosen: they are named'),
        ({'disks': 2, 'documents': True, 'files': 300}, '', 'documents',
         lambda r: 'Word' in r['title'] and '文档和笔记' in r.get('subtitle', ''), 'none of the types: 文档和笔记 offered'),
        ({'disks': 2, 'documents': True, 'files': 300}, '', 'notes',
         lambda r: 'Word' in r['title'] and '文档和笔记' not in r.get('subtitle', ''), 'notes chosen already: not offered again'),
        ({'documents': True}, '', 'documents',
         lambda r: nothing not in r['title'] and '没有' not in r['title'], 'disks not known yet: no verdict, it looks again'),
    ]
    with tempfile.TemporaryDirectory(prefix='ws-semantic-empty-') as root:
        for content, folders, types, fits, what in cases:
            data = os.path.join(root, 'data%d' % cases.index((content, folders, types, fits, what)))
            os.makedirs(data)
            winshun = Told(content)
            p = Plugin(exe, data, endpoint, winshun, folders)
            try:
                if types != p.settings['types']:
                    p.settings['types'] = types
                    p.pass_again()
                r = row(p, fits, 3 if 'disks' not in content and content else 10)
                check(fits(r), '%s: %s / %s' % (what, r['title'], r.get('subtitle', '')))
            finally:
                p.stop()
    server.shutdown()
    print('\n%s' % ('ALL OK' if not failures else '%d FAILED' % len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
