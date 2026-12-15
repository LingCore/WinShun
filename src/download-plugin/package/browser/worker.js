import {connection, resetConnection} from "./connection.js";
import {take, recover, recoverAll} from "./handoff.js";
import {responseVideo, merge, httpUrl} from "./media.js";
import {send} from "./bridge.js";

const filters = {urls: ["http://*/*", "https://*/*"]};
const key = tab => "media:" + tab;
const chains = new Map();

// Serialize updates per tab. Parallel range requests often finish together.
function change(tab, action) {
  if (tab < 0) return;
  const task = (chains.get(tab) || Promise.resolve()).then(async () => {
    const name = key(tab);
    let rows = [];
    if (action) {
      if (!(await chrome.storage.local.get({sniff: true})).sniff) return;
      const current = (await chrome.storage.session.get(name))[name] || [];
      rows = action(current);
      if (!current.length && !rows.length) return;
    }
    if (rows.length) {
      await chrome.storage.session.set({[name]: rows});
    } else {
      await chrome.storage.session.remove(name);
    }
    await chrome.action.setBadgeText({tabId: tab, text: rows.length ? String(rows.length) : ""});
  }).catch(() => {}); // the tab may have closed
  chains.set(tab, task);
  task.finally(() => { if (chains.get(tab) === task) chains.delete(tab); });
  return task;
}

// Never replay a known form submission as an unauthenticated GET. Keep
// only recent non-GET targets in memory, without request bodies or headers.
const excluded = new Map();
function skip(url) {
  if (!url) return;
  excluded.set(url, Date.now() + 60000);
  if (excluded.size > 256) excluded.delete(excluded.keys().next().value);
}
const skipDownload = (initial, final) => [httpUrl(initial), final].some(url => excluded.get(url) > Date.now());
chrome.webRequest.onBeforeRequest.addListener(d => {
  if (d.incognito || d.tabId < 0) return;
  if (!["GET", "HEAD", "OPTIONS"].includes(d.method)) skip(httpUrl(d.url));
}, filters);

// An attachment starts a navigation but leaves the current document in place.
// A direct video response can arrive before its own navigation commits.
chrome.webNavigation.onCommitted.addListener(({tabId, frameId, url}) => {
  if (frameId !== 0) return;
  const documentUrl = httpUrl(url);
  change(tabId, rows => rows.filter(row => row.url === documentUrl));
});

chrome.webRequest.onHeadersReceived.addListener(d => {
  const entry = responseVideo(d);
  if (entry) change(d.tabId, rows => merge(rows, entry));
}, filters, ["responseHeaders"]);

chrome.tabs.onRemoved.addListener(tab => change(tab));
chrome.tabs.onReplaced.addListener((_, tab) => change(tab));
chrome.downloads.onCreated.addListener(item => { void take(item, skipDownload); });
const checkAlarm = "winshun-connect";
const checkConnection = () => connection().catch(() => "");
chrome.alarms.onAlarm.addListener(({name}) => {
  if (name === checkAlarm) void checkConnection();
  else void recover(name);
});

async function start() {
  await recoverAll();
  await chrome.alarms.create(checkAlarm, {periodInMinutes: 2});
  await checkConnection();
}
chrome.runtime.onStartup.addListener(start);
chrome.runtime.onInstalled.addListener(start);

chrome.storage.onChanged.addListener(async (changes, area) => {
  if (area === "local" && (changes.code || changes.disconnected)) resetConnection();
  if (area !== "local" || changes.sniff?.newValue !== false) return;
  const data = await chrome.storage.session.get(null);
  for (const name of Object.keys(data)) {
    if (name.startsWith("media:")) change(Number(name.slice(6)));
  }
});

async function handle({op, tab, url}) {
  if (op === "connect") return {ok: !!await connection()};
  if (op === "clear") {
    await change(tab);
    return {ok: true};
  }
  if (op !== "video" || !httpUrl(url)) return {ok: false};
  const code = await connection();
  if (!code) return {ok: false, error: "unpaired"};
  // The worker owns the request, even if the user closes the popup.
  return await send(code, "video", url);
}
chrome.runtime.onMessage.addListener((message, sender, reply) => {
  if (sender.url !== chrome.runtime.getURL("popup.html")) return;
  handle(message).then(reply, () => reply({ok: false, error: "offline"}));
  return true;
});
