# 本地模型 · Local models

在这台电脑上运行 AI 模型，断网也能用，内容不出本机。在设置 → 插件 → 插件库安装。

**怎么用**

1. 装好后打开“本地模型”的卡片，模型默认是 Qwen3.5 2B（1.2 GB）。想聊天可直接点模型旁的“下载模型并开始对话”，只下载则点卡片上方的“下载”。从 ModelScope 下载（国内快），断了下次接着下，下完核对 SHA-256 才用。
2. 下好后卡片上写着它现在能做什么。**翻译**：到“翻译”插件的设置里，把“翻译服务”选成“本地模型（离线）”，之后 `tr 句子`、`aidict 单词` 就用本机的模型，截图翻译、鼠标手势的翻译、AI 调用的 translate_text 也一样。离线词典命令 `dict` 使用本地下载的 ECDICT/JMdict 数据，不调用模型。翻译 2.6.0 起，所选服务还没填密钥时自动先用本地模型，翻译卡片上点“就用本地模型”就固定选它。
3. **对话**：选 Qwen，点模型旁的“下载模型并开始对话”。校验完成后，浏览器会自动打开本机聊天页。以后点“开始对话”就能继续提问。只想下载时点卡片上方的“下载”。较旧的 Win顺 下载完成后点“和它对话”。
4. **给别的软件用**（1.1.0）：卡片上点“复制接口地址”（需要 Win顺 0.57.0；`llm ` 里也有这一行），把 `http://127.0.0.1:39281/v1` 填进支持 OpenAI 兼容接口的软件，比如社区插件“截图翻译”的“AI 翻译”：服务地址填它，模型名随便填，不用密钥。
5. 搜索框输入 `llm `（或 `本地模型 `）可以看状态、下载、释放内存、对话、复制接口地址，回车打开这张卡片。

**选哪个模型**

| 模型 | 大小 | 适合 |
|---|---|---|
| Qwen3.5 2B（默认，推荐） | 1.2 GB | 翻译、AI 词典、对话都行，哪台电脑都跑得动 |
| Qwen3.5 4B（1.1.0） | 2.6 GB | 更聪明，慢一些 |
| Qwen3.5 9B（1.1.0） | 5.3 GB | 最聪明，最好有 8 GB 显存的显卡 |
| 腾讯混元 HY-MT1.5 1.8B | 1.1 GB | 只会翻译（33 种语言），不能查词典、对话 |
| 腾讯混元 HY-MT1.5 7B（1.1.0） | 4.3 GB | 只会翻译，译得更好，最好有显卡 |
| 自己的模型文件 | — | 任何 llama.cpp 能用的对话模型（.gguf） |

选的模型对这台电脑的内存来说太大时（加载后剩不到四成内存），下载前卡片上会提醒。换下来的模型留在硬盘上，换回去不用再下；不要了就输入 `llm `，选“删除没在用的模型”（1.1.0），没下完的部分也一起删掉。卡片上会写没在用的模型还占多少空间。模型正被加载着时删不掉，先点“释放内存”。

自己的模型：模型选“自己的模型文件”，下面才出现“模型文件”，在那里选 .gguf（文件名带 HY-MT 或 Hunyuan-MT 的当作只会翻译）。LM Studio 下好的模型在它的模型文件夹里（默认 `%USERPROFILE%\.lmstudio\models`）。要对话模型（文件名常带 Instruct、Chat 或 it），2B–8B、Q4_K_M 的最合适；mmproj（多模态的视觉部分）和 LoRA 适配器不行，嵌入模型要选到“嵌入模型文件”里，选错了卡片会直接说明。已经在用 Ollama 的话，也可以不装这个插件：在“翻译”里选“OpenAI 兼容”，接口地址填 `http://127.0.0.1:11434/v1`，模型填 Ollama 里的名字，不用密钥。

**按意思找也能离线**

“按意思找”插件（1.1.0）把“模型服务”选成“本地模型（离线）”，建索引和查找就都在本机算，文档的文字不上传。它用的是另一个模型，嵌入模型（把文字变成向量）：默认 Qwen3-Embedding 0.6B（610 MB，多语言）；要找得更准可以选 Qwen3-Embedding 4B（2.3 GB，1.1.0），建索引会慢得多，最好有显卡。“按意思找”第一次要用时，这张卡片上会多出“下载嵌入模型”；也可以输入 `llm ` 直接下载。“按意思找”1.3.0 起，还没选模型服务时它的卡片和 `?` 的提示行都有“用本地模型”，点一下就选好；还缺嵌入模型时它的卡片上有“打开本地模型”，直接到这里。只用翻译的话看不到它，也不用下载。

- 对话模型和嵌入模型各用各的：谁被用到才加载谁，各自空闲后释放。Qwen3-Embedding 0.6B 加载后约占 1.4 GB。
- 自己的嵌入模型：设置最下面“嵌入模型”选“自己的模型文件”，在“嵌入模型文件”里选 .gguf（比如 bge-m3）。换了嵌入模型，“按意思找”会重新建索引（不同模型的向量不能比）。
- 接口是 `/v1/embeddings`，同一个地址和端口。

**显卡和内存**

- “显卡”默认“有显卡就用”：NVIDIA、AMD、Intel 显卡都行（Vulkan，随显卡驱动带的）。显存不够时自动少放几层到显卡上，还不行、或显卡上一直加载不完时改用 CPU，卡片上会写明（刚启动就卡住的，45 秒后就换，1.2.6）。选“只用 CPU”时完全不碰显卡驱动（1.2.7）。CPU 也够用：默认模型在近几年的 CPU 上一句话约半秒。
- 模型在第一次用到时才加载（几秒），这么久没用就释放（默认 5 分钟），卡片上的“释放内存”可以立即释放。加载后占 1–2 GB 内存；用显卡时，显存里的模型在 Windows 上也算进进程的内存，所以卡片上的数字和用 CPU 时差不多。
- 一个进程最多用 16 GB（插件的内存上限），模型文件大约 12 GB 以内都行。

**本机接口**

模型在 `http://127.0.0.1:39281/v1` 提供 OpenAI 兼容的接口（`/v1/chat/completions` 和 `/v1/embeddings`，模型名随意，不用密钥），端口可以在设置里改。只有本机的程序能连：只监听 127.0.0.1，Host 必须是本机地址，别的网站的网页不能调用。浏览器打开 `http://127.0.0.1:39281/` 是 llama.cpp 自带的对话页面。

**隐私和网络**

只有点“下载”时才联网，从 ModelScope 下载所选模型；翻译和对话都在本机完成。日志（数据文件夹里的 `server.log`、`embed.log` 和 Win顺 日志）只记加载、设备、耗时和错误，不记要翻译的文字、文档的文字和回答。

**许可**

- llama.cpp：MIT，见 `licenses\llama.cpp.txt`；LLVM OpenMP：Apache 2.0 with LLVM exception，见 `licenses\llvm-openmp.txt`。
- Qwen3.5（2B、4B、9B）、Qwen3-Embedding（0.6B、4B）：Apache 2.0。
- HY-MT1.5（1.8B、7B）：腾讯混元社区许可协议，不适用于欧盟、英国和韩国境内。
- 自己导入的模型按它自己的许可使用。

## English

Runs an AI model on this computer: no network needed, and the text you translate stays on this PC. Install it from Settings → Plugins → Plugin library.

1. Open the Local models card. Qwen3.5 2B (1.2 GB) is selected by default. Click **Download model and start chat** to chat, or **Download** to save the model for later. It comes from ModelScope, resumes where it stopped, and is checked by SHA-256 before use.
2. In the Translate plugin's settings, set the service to Local model (offline). `tr sentence`, `aidict word`, screenshot translation, the gestures' translation and the AI's translate_text then use it. The `dict` command uses its local ECDICT/JMdict database and does not call a model. From Translate 2.6.0 a service still waiting for its key is stood in for by the local model, and Keep local model on Translate's card chooses it for good.
3. Choose Qwen and click **Download model and start chat** beside it. The browser opens the local chat page after verification. Once the model is ready, click **Start chat**. Older versions of WinShun offer **Chat with it** on the card. Copy API address (1.1.0, WinShun 0.57.0; also under `llm `) puts `http://127.0.0.1:39281/v1` on the clipboard for other programs: any model name, no key.
4. Type `llm ` in the search box for its state, Download, Free memory, chat and the API address; Enter opens the card.

Models: Qwen3.5 2B (default, recommended: translation, dictionary and chat; any PC runs it), Qwen3.5 4B (1.1.0; 2.6 GB, smarter, a little slower), Qwen3.5 9B (1.1.0; 5.3 GB, smartest, best with an 8 GB GPU), Tencent HY-MT1.5 1.8B (1.1 GB, translation only, 33 languages: no dictionary, no chat), HY-MT1.5 7B (1.1.0; 4.3 GB, translation only and better at it, best with a GPU), or a .gguf chat model of your own (LM Studio keeps them in `%USERPROFILE%\.lmstudio\models`; 2B–8B at Q4_K_M suits most PCs; mmproj files and LoRA adapters are refused with a reason). Search by meaning (1.1.0) works offline too: set its model service to Local model, and indexing and searching are computed here by a second model, an embedding model: Qwen3-Embedding 0.6B (610 MB, multilingual; about 1.4 GB loaded) or 4B (1.1.0; 2.3 GB, finds better, indexes much slower), offered as Download embedding model on the card once Search by meaning first asks for it (or under `llm `), or a .gguf of your own (bge-m3…) under Embedding model at the bottom of the settings. Each model loads when it is used and is let go of when idle; a change of embedding model makes Search by meaning build its index again. Before a download, the card warns when the model would leave this PC too little memory. A model switched from stays on the disk, so switching back needs no download; Remove the models not in use under `llm ` (1.1.0) takes them away, parts of downloads too, and the card says how much room they take. Ollama users can skip this plugin: set Translate to OpenAI-compatible with `http://127.0.0.1:11434/v1`, the Ollama model's name and no key.

GPU: by default any NVIDIA, AMD or Intel GPU (Vulkan, part of the graphics driver); fewer layers on the GPU when its memory is short, the CPU when that fails or a load on the GPU never ends, and the card says which. The CPU is fine too (about half a second a sentence with the default model). The model loads when first needed (a few seconds) and is let go of after 5 idle minutes (Free memory does it at once); loaded it takes 1–2 GB. A model in video memory counts towards the process's memory on Windows too. The plugin may use up to 16 GB, so model files up to about 12 GB.

Local API: `http://127.0.0.1:39281/v1`, OpenAI-compatible (chat completions and embeddings, any model name), port changeable in the settings. Programs on this computer only (127.0.0.1, a loopback Host, no other site's web pages). `http://127.0.0.1:39281/` is llama.cpp's chat page.

Only Download goes online (ModelScope). Logs hold loading, device, timing and errors, never the text or the answers.

Licenses: llama.cpp MIT (`licenses\llama.cpp.txt`), LLVM OpenMP Apache 2.0 with LLVM exception (`licenses\llvm-openmp.txt`), Qwen3.5 (2B, 4B, 9B) and Qwen3-Embedding (0.6B, 4B) Apache 2.0, HY-MT1.5 under the Tencent Hunyuan Community License (not for use in the EU, the UK or South Korea); your own models under their own licenses.
