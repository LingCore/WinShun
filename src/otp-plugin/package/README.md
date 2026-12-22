# 两步验证码 · Two-step codes

登录 GitHub、谷歌、阿里云这类网站时，除了密码还要一串 6 位数字。这个插件替手机上的验证器算出这串数字：输入 `otp git`，回车就复制好了。

## 用

- 输入 `otp`（或 `验证码`、`2fa`）列出所有账号，最近用过的在前；后面写网站或账号的名字就只剩对得上的。
- 每行写着验证码、网站和还有几秒过期；快过期时，下一个验证码也一起显示。
- `Enter` 复制。复制出来的验证码不进 Win顺 和 Windows（`Win+V`）的剪贴板历史，也不同步到别的设备。
- 验证码只在这里显示，不混进平时的搜索结果，也不给 AI 和命令行。

## 添加账号

在网站上打开两步验证时，网页会给一个二维码，旁边通常有“手动输入”或“无法扫码？”。三种办法都行：

- **二维码**：用 Win顺 的截图框住它，点二维码上的标记，复制认出的文字，再输入 `otp`，第一行就是“添加：…”。
- **一串密钥**：复制下来，输入 `otp 网站的名字`，选“添加”。也可以直接写成 `otp GitHub 密钥`。
- **填表**：`otp` › 管理账号 › 添加。

添加之后网站会让你填一次验证码来确认。填对了才算设好。

## 从别的程序导入

`otp` › 管理账号 › 从文件导入。能读这些程序导出的**不加密**的文件：

- Bitwarden（.json、.csv）、KeePassXC（.csv）、1Password（.csv）
- 2FAS、Aegis、Proton Authenticator、Ente Auth、andOTP、Stratum、FreeOTP+
- 每行一条 `otpauth://` 链接的文本（这个插件自己导出的就是）

**谷歌验证器**没有导出文件：在手机上选“转移账号 › 导出账号”，用 Win顺 截图识别它的二维码（账号多时有好几张），复制认出的文字，再输入 `otp` 就能一次导入。

设了密码的导出文件读不出来：它们各用各的加密办法。在原来的程序里重新导出一次，不设密码，导入后把文件删掉。按次数变的验证码（HOTP）还不支持。

## 密钥存在哪

密钥用 Windows 自带的加密（DPAPI）存在这台电脑上，只有你现在的 Windows 用户能解开，插件不联网。所以：

- **换电脑或重装系统之前，先导出**，不然密钥就解不开了。Win顺 的设置备份里也没有它们。
- 导出的文件没有加密，在新电脑上导入后就删掉，不要放网盘或发给别人。

## 先想清楚

两步验证的意思是“密码被偷了，还差你手上的另一样东西”。验证码和密码放在同一台电脑上，用起来方便，但不如单独放在手机上安全：有人能用你的电脑时，两样就都有了。很重要的账号（邮箱、网银）建议手机上也留一份，或者只放手机上。

验证码是按时间算的，电脑的时间差得太多就对不上。一直说不对时，到 Windows 设置 › 时间和语言 › 日期和时间，点“立即同步”。

---

GitHub, Google and other sites ask for six digits besides the password. This plugin works them out as the authenticator on a phone does: type `otp git`, press Enter, and the code is copied.

- **Use**: `otp` (or `2fa`) lists the accounts, the ones used last first; add words of the site's or the account's name to narrow it down. Each row shows the code, whose it is and the seconds left, and near the end the next code too. Enter copies the code without a trace in the clipboard histories of WinShun and Windows (`Win+V`), and it is not synced to other devices. Codes show only here: not among ordinary results, not to AI, not on the command line.
- **Add**: the page that turns two-step sign-in on shows a QR code and, behind “enter manually” or “can't scan?”, a key. Capture the QR code with WinShun, click its mark, copy what it says and type `otp`: the first row offers to add it. Or copy the key and type `otp` and the site's name, write `otp GitHub KEY`, or fill in the form (`otp` › Manage › Add). The site then asks for one code to confirm.
- **Import** (`otp` › Manage › Import a file): files exported *without a password* by Bitwarden (.json, .csv), KeePassXC and 1Password (.csv), 2FAS, Aegis, Proton Authenticator, Ente Auth, andOTP, Stratum and FreeOTP+, and any text with an `otpauth://` link a line. Google Authenticator has no file: choose Transfer accounts › Export accounts on the phone, capture its QR codes one after another and copy what they say. Codes that change with every use (HOTP) are not supported.
- **Where the keys are**: on this PC, encrypted by Windows (DPAPI) for your Windows user alone; the plugin never goes online. **Export them before you move to a new PC or reinstall Windows**: nobody can read them afterwards, and WinShun's settings backup does not have them. The exported file is not encrypted, so delete it once it is imported.
- **Think first**: two-step sign-in is meant to need something besides a stolen password. With password and codes on the same PC it is handier but less safe than codes on a phone: keep the accounts that matter most on the phone as well, or only there.
- Codes go by the clock. If they are always refused, let Windows set the time: Settings › Time & language › Date & time › Sync now.
