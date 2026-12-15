import {generateCode, send} from "./bridge.js";
import {pageVideos, detect, merge} from "./media.js";

const $ = selector => document.querySelector(selector);
const store = chrome.storage.local;
const [tab] = await chrome.tabs.query({active: true, currentWindow: true});
const key = "media:" + tab.id;
const settings = await store.get({sniff: true, auto: true, code: "", disconnected: false});
const errors = {
  unavailable: "链接需要登录、已过期或无法独立下载，可试用浏览器保存。",
  offline: "请打开 Win顺 并启用「下载管理」，再点重新连接。",
  unpaired: "请先连接 Win顺，或用浏览器保存。"
};
let domRows = [], list = [], connected = false, refreshId = 0;

function note(text, error = false) {
  $("#note").textContent = text;
  $("#note").classList.toggle("error", error);
}

function pairing(show) {
  $("#pair").hidden = !show;
  $("#status").setAttribute("aria-expanded", String(show));
}

let checkId = 0;
async function check() {
  const id = ++checkId;
  let online = false;
  const off = settings.disconnected;
  if (!off) {
    try { online = (await chrome.runtime.sendMessage({op: "connect"})).ok; }
    catch { /* Win顺 or the worker is restarting */ }
  }
  if (id !== checkId) return;
  connected = online;
  $("#status").dataset.state = online ? "ok" : off ? "new" : "offline";
  $("#status").textContent = online ? "已连接 Win顺" : off ? "已断开" : "未连接";
  $("#connectionTitle").textContent = online ? "已连接 Win顺" : off ? "已断开此浏览器" : "未连接 Win顺";
  $("#connectionInfo").textContent = online ? "重启后会自动连接。" :
    off ? "点击重新连接，恢复此浏览器的自动连接。" : errors.offline;
  $("#reset").hidden = off;
  $("#legacy").hidden = online || off;
  $("#test").hidden = online;
  pairing(!online);
  note(online ? (settings.auto ? "下载将交给 Win顺，输入 dm 查看进度。" : "自动接管已关闭。") :
       "文件仍由浏览器下载。");
  render();
}

async function copy(text, success) {
  try {
    await navigator.clipboard.writeText(text);
    note(success);
    return true;
  } catch {
    note("复制失败，请重新打开扩展后重试。", true);
    return false;
  }
}

$("#status").onclick = () => pairing($("#pair").hidden);
$("#test").onclick = async () => {
  $("#test").disabled = true;
  try {
    settings.disconnected = false;
    await store.set({disconnected: false});
    await check();
  } finally { $("#test").disabled = false; }
};
$("#copy").onclick = async () => {
  const code = settings.code || generateCode();
  if (await copy(code, "配对码已复制，请粘贴到 Win顺。请勿分享配对码。")) {
    settings.code = code;
    await store.set({code});
  }
};
$("form").onsubmit = async event => {
  event.preventDefault();
  const code = $("#code").value.trim();
  try {
    if (!/^[A-Za-z0-9+/]{43}=$/.test(code) || !(await send(code, "ping")).ok) throw new Error();
    settings.code = code;
    $("#code").value = "";
    settings.disconnected = false;
    await store.set({code, disconnected: false});
    await check();
  } catch { note("未能连接，请核对配对码和插件设置。", true); }
};
$("#reset").onclick = async () => {
  settings.code = "";
  settings.disconnected = true;
  await store.set({disconnected: true, code: ""});
  await check();
};

function rowFor(entry) {
  const row = $("#item").content.firstElementChild.cloneNode(true);
  const url = new URL(entry.url);
  let filename = url.pathname.split("/").pop() || url.hostname;
  try { filename = decodeURIComponent(filename); } catch { /* keep encoded name */ }
  row.querySelector("strong").textContent = filename;
  const details = [entry.format];
  if (entry.playlist) details.push("流媒体清单");
  if (entry.height) details.push(entry.width + "×" + entry.height);
  if (!entry.playlist && entry.size > 0)
    details.push(entry.size >= 1048576 ? (entry.size / 1048576).toFixed(1) + " MiB" : Math.ceil(entry.size / 1024) + " KiB");
  details.push(url.hostname);
  row.querySelector("small").textContent = details.join(" · ");
  row.querySelector(".link").onclick = () => copy(entry.url, entry.playlist ?
    "已复制流媒体清单地址。暂不合并分片。" : "已复制视频链接，请勿分享带凭据的链接。");
  const button = row.querySelector(".main");
  button.hidden = entry.playlist;
  let native = !connected;
  if (native) button.textContent = "浏览器保存";
  button.onclick = async () => {
    button.disabled = true;
    try {
      if (native) {
        await chrome.downloads.download({url: entry.url, saveAs: true});
        button.textContent = "已提交";
        return;
      }
      button.textContent = "检查中";
      const result = await chrome.runtime.sendMessage({op: "video", url: entry.url});
      if (!result.ok) {
        note(errors[result.error] || result.error || "无法添加任务", true);
        native = true;
        button.disabled = false;
        button.textContent = "浏览器保存";
        return;
      }
      button.textContent = "已添加";
      note("已交给 Win顺，在 dm 中查看进度。");
    } catch {
      button.disabled = false;
      button.textContent = native ? "浏览器保存" : "下载";
      note("未能提交下载，请检查链接或重试。", true);
    }
  };
  return row;
}

function render() {
  const rows = settings.sniff ? structuredClone(list) : [];
  if (settings.sniff) for (const row of domRows) merge(rows, row);
  $("#count").textContent = String(rows.length);
  $("#clear").hidden = !rows.length;
  const area = $("main");
  if (rows.length) {
    area.replaceChildren(...rows.map(rowFor));
  } else {
    const hint = document.createElement("p");
    hint.textContent = settings.sniff ? "播放视频后再查看，或刷新页面重新检测。" : "视频嗅探已关闭";
    area.replaceChildren(hint);
  }
}

async function refresh(scan) {
  const id = ++refreshId;
  if (scan && settings.sniff && !tab.incognito) {
    try {
      const results = await chrome.scripting.executeScript({
        target: {tabId: tab.id, allFrames: true}, func: pageVideos
      });
      domRows = results.flatMap(frame => frame.result || []).map(detect).filter(Boolean).slice(0, 40);
    } catch { domRows = []; } // browser or other restricted page
  }
  const rows = (await chrome.storage.session.get(key))[key] || [];
  if (id !== refreshId) return;
  list = rows;
  render();
}
for (const name of ["auto", "sniff"]) {
  const input = $("#" + name);
  input.checked = settings[name];
  input.onchange = async () => {
    settings[name] = input.checked;
    await store.set({[name]: input.checked});
    if (name === "sniff") {
      domRows = [];
      await refresh(input.checked);
    } else {
      note(input.checked ? "连接后自动接管新下载。" : "新下载由浏览器处理。");
    }
  };
}
$("#clear").onclick = async () => {
  domRows = [];
  await chrome.runtime.sendMessage({op: "clear", tab: tab.id});
  await refresh(false);
};
chrome.storage.onChanged.addListener((changes, area) => {
  if (area === "session" && changes[key]) refresh(false);
});
await Promise.all([check(), refresh(true)]);
