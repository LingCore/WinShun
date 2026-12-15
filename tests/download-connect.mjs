// Run with Node 22.7+ from any directory. No browser, network or registry writes.
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {createHash} from "node:crypto";

const dir = new URL("../src/download-plugin/package/", import.meta.url);
const read = name => readFile(new URL(name, dir), "utf8");
const manifest = JSON.parse(await read("browser/manifest.json"));
assert.ok(manifest.permissions.includes("nativeMessaging"), "extension needs nativeMessaging");
const id = createHash("sha256").update(Buffer.from(manifest.key, "base64"))
  .digest("hex").slice(0, 32).replace(/./g, c => "abcdefghijklmnop"[parseInt(c, 16)]);

const ids = await read("../BrowserIds.h.in");
assert.ok(ids.includes('developmentId = "' + id + '"'));
const {connection, nativeHost, resetConnection} = await import("../src/download-plugin/package/browser/connection.js");
assert.ok(ids.includes('hostName = "' + nativeHost + '"'));
const {take, recover} = await import("../src/download-plugin/package/browser/handoff.js");

const prevFetch = globalThis.fetch, prevChrome = globalThis.chrome;
let key = crypto.getRandomValues(new Uint8Array(32));
const b64 = bytes => Buffer.from(bytes).toString("base64");
let starts = 0, mode = "ok", accepted = true;
const prefs = {}, calls = [];
const item = {id: 7, startTime: "now", url: "https://example.org/test.zip", state: "in_progress",
  danger: "safe", paused: false, totalBytes: 128};
const handlers = {};
const listener = name => ({addListener(fn) { handlers[name] = fn; }});
globalThis.chrome = {
  runtime: {
    async sendNativeMessage(name, message) {
      assert.equal(name, nativeHost);
      assert.deepEqual(message, {op: "connect"});
      ++starts;
      if (mode === "missing") throw Error("not installed");
      if (mode === "malformed") return {key: "invalid"};
      if (mode === "disabled") prefs.disconnected = true;
      return {key: Buffer.from(key).toString("hex")};
    },
    onStartup: listener("startup"), onInstalled: listener("installed"), onMessage: listener("message"),
    getURL: path => "chrome-extension://" + id + "/" + path
  },
  webRequest: {onBeforeRequest: listener("before"), onHeadersReceived: listener("headers")},
  webNavigation: {onCommitted: listener("commit")},
  tabs: {onRemoved: listener("removed"), onReplaced: listener("replaced")},
  storage: {local: {
    get: async query => typeof query === "string" ? {[query]: prefs[query]} : {...query, ...prefs},
    set: async patch => Object.assign(prefs, patch), remove: async k => delete prefs[k]
  }, onChanged: listener("changed")},
  alarms: {create: async () => {}, clear: async () => {}, onAlarm: listener("alarm")},
  downloads: {
    onCreated: listener("download"), search: async () => [{...item}],
    pause: async () => { item.paused = true; calls.push("pause"); },
    resume: async () => { item.paused = false; calls.push("resume"); },
    cancel: async () => {
      Object.assign(item, {paused: false, state: "interrupted", error: "USER_CANCELED"});
      calls.push("cancel");
    },
    erase: async query => { calls.push(["erase", query]); return [item.id]; }
  }
};
const enc = new TextEncoder();
globalThis.fetch = async (endpoint, options) => {
  assert.equal(endpoint, "http://127.0.0.1:41687/v1");
  const bytes = Buffer.from(options.body, "base64");
  const k = await crypto.subtle.importKey("raw", key, "AES-GCM", false, ["encrypt", "decrypt"]);
  const decrypt = await crypto.subtle.decrypt({name: "AES-GCM", iv: bytes.subarray(0, 12),
    additionalData: enc.encode("winshun/1/request")}, k, bytes.subarray(12));
  const msg = JSON.parse(new TextDecoder().decode(decrypt));
  if (msg.op !== "ping") calls.push(msg.op);
  const iv = crypto.getRandomValues(new Uint8Array(12));
  const ack = {id: b64(bytes.subarray(0, 12)), ok: msg.op === "ping" || accepted};
  const answer = await crypto.subtle.encrypt({name: "AES-GCM", iv,
    additionalData: enc.encode("winshun/1/reply")}, k, enc.encode(JSON.stringify(ack)));
  const body = b64([...iv, ...new Uint8Array(answer)]);
  return {ok: true, headers: {get: () => String(body.length)}, text: async () => body};
};

try {
  await import("../src/download-plugin/package/browser/worker.js");
  await handlers.installed();
  assert.equal(starts, 1);
  assert.deepEqual(await Promise.all([connection(), connection()]), [b64(key), b64(key)]);
  assert.equal(starts, 1);
  assert.deepEqual(prefs, {}); // no session key on disk
  key = crypto.getRandomValues(new Uint8Array(32));
  await take({...item}, () => false);
  const erase = ["erase", {id: 7, startTime: "now", state: "interrupted", error: "USER_CANCELED"}];
  assert.deepEqual(calls.splice(0), ["pause", "take", "cancel", erase]);
  assert.equal(starts, 2);
  // An accepted handoff alone is not proof that the extension cancelled it.
  const record = {start: item.startTime, accepted: true};
  const recoverItem = async (changes = {}) => {
    prefs["resume:7"] = {...record, ...changes};
    await recover("resume:7");
    return calls.splice(0);
  };
  assert.deepEqual(await recoverItem(), []);
  assert.deepEqual(await recoverItem({start: "other", cancelled: true}), []);
  item.error = "NETWORK_FAILED";
  assert.deepEqual(await recoverItem({cancelled: true}), []);
  Object.assign(item, {state: "complete", error: undefined});
  assert.deepEqual(await recoverItem({cancelled: true}), []);
  Object.assign(item, {state: "in_progress", paused: true});
  assert.deepEqual(await recoverItem(), ["cancel", erase]);
  const normalCancel = chrome.downloads.cancel;
  const normalErase = chrome.downloads.erase;
  const reset = () => Object.assign(item, {state: "in_progress", paused: false, error: undefined});
  reset();
  chrome.downloads.erase = async () => { throw Error("history unavailable"); };
  await take({...item}, () => false);
  assert.deepEqual(calls.splice(0), ["pause", "take", "cancel"]);
  assert.equal(prefs["resume:7"].cancelled, true);
  chrome.downloads.erase = normalErase;
  await recover("resume:7");
  assert.deepEqual(calls.splice(0), [erase]);
  reset();
  chrome.downloads.cancel = async () => { item.state = "complete"; calls.push("cancel"); };
  await take({...item}, () => false);
  assert.deepEqual(calls.splice(0), ["pause", "take", "cancel"]);
  chrome.downloads.cancel = normalCancel;
  reset();
  const normalSet = chrome.storage.local.set;
  chrome.storage.local.set = async patch => {
    await normalSet(patch);
    if (patch["resume:7"]?.accepted)
      Object.assign(item, {paused: false, state: "interrupted", error: "USER_CANCELED"});
  };
  await take({...item}, () => false);
  assert.deepEqual(calls.splice(0), ["pause", "take"]);
  chrome.storage.local.set = normalSet;
  reset();
  accepted = false;
  await take({...item}, () => false);
  assert.deepEqual(calls.splice(0), ["pause", "take", "resume"]);
  prefs.auto = false;
  await take({...item}, () => false);
  prefs.auto = true;
  resetConnection();
  for (mode of ["malformed", "missing", "disabled"]) {
    await take({...item}, () => false);
    assert.deepEqual(calls, []);
  }
  assert.equal(prefs.disconnected, true);
  const before = starts;
  await handlers.startup();
  assert.equal(await connection(), "");
  assert.equal(starts, before);
  prefs.disconnected = false;
  resetConnection();
  prefs.code = b64(key);
  mode = "missing";
  assert.equal(await connection(), prefs.code);
  assert.equal(starts, before);
  delete prefs.code;
  mode = "ok";
  const reply = await new Promise(resolve =>
    handlers.message({op: "connect"}, {url: chrome.runtime.getURL("popup.html")}, resolve));
  assert.deepEqual(reply, {ok: true});
  assert.equal(handlers.message({op: "connect"}, {url: "https://example.org"}, assert.fail), undefined);
  await handlers.startup();
  assert.equal(starts, before + 1);
  assert.equal(prefs.code, undefined);

  // A real popup initialization without a DOM library. Keep user-visible
  // controls in sync with the HTML and verify opt-out survives startup.
  const html = await read("browser/popup.html");
  const elements = new Map();
  const control = name => {
    assert.ok(name === "form" || name === "main" || html.includes('id="' + name.slice(1) + '"'), name);
    if (!elements.has(name)) elements.set(name, {
      dataset: {}, classList: {toggle() {}}, setAttribute() {}, replaceChildren() {}
    });
    return elements.get(name);
  };
  const prevDocument = globalThis.document;
  try {
    globalThis.document = {querySelector: control, createElement: () => ({})};
    chrome.tabs.query = async () => [{id: 3}];
    chrome.storage.session = {get: async () => ({})};
    chrome.runtime.sendMessage = message => new Promise(resolve =>
      handlers.message(message, {url: chrome.runtime.getURL("popup.html")}, resolve));
    await import("../src/download-plugin/package/browser/popup.js");
    assert.equal(control("#status").textContent, "已连接 Win顺");
    assert.equal(control("#pair").hidden, true);
    assert.equal(control("#auto").checked, true);
    await control("#reset").onclick();
    assert.equal(control("#status").textContent, "已断开");
    await handlers.startup();
    assert.equal(await connection(), "");
    await control("#test").onclick();
    assert.equal(control("#status").textContent, "已连接 Win顺");
  } finally {
    globalThis.document = prevDocument;
  }
} finally {
  globalThis.fetch = prevFetch;
  globalThis.chrome = prevChrome;
}
