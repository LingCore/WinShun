// Driven by tst_downloadplugin against its isolated real plugin and HTTP server.
// Chrome APIs are simulated. All cryptography and HTTP run in the shipped modules.
import assert from "node:assert/strict";
import {pathToFileURL} from "node:url";
import {join} from "node:path";
import {readFileSync} from "node:fs";

const [dir, host, code] = process.argv.slice(2);
const load = name => import(pathToFileURL(join(dir, name)));
const {send, generateCode} = await load("bridge.js");
const {take, recover} = await load("handoff.js");
const {merge, detect, responseVideo} = await load("media.js");

assert.equal((await send(code, "ping")).ok, true);
await assert.rejects(send(generateCode(), "ping"));
const original = fetch;
let captured, ack;
globalThis.fetch = async (url, options) => {
  captured = options;
  const res = await original(url, options);
  ack = res.clone();
  return res;
};
assert.equal((await send(code, "ping")).ok, true);
const endpoint = "http://127.0.0.1:41687/v1";
assert.equal((await original(endpoint, captured)).status, 403); // replayed nonce
assert.equal((await original(endpoint, {method: "POST", body: "{}"})).status, 403);
globalThis.fetch = async () => ack;
await assert.rejects(send(code, "ping")); // ACK from another request
globalThis.fetch = original;

const video = {tabId: 2, method: "GET", statusCode: 206, url: host + "movie?token=a",
  responseHeaders: [{name: "Content-Type", value: "video/mp4; codecs=avc1"},
                    {name: "Content-Range", value: "bytes 1-3/1048603"}]};
let list = merge([], responseVideo(video));
merge(list, detect({url: video.url + "#t=2", width: 1920, height: 1080, video: true}));
assert.equal(list.length, 1);
assert.equal(list[0].height, 1080);
assert.equal(list[0].size, 1048603);
assert.equal(list[0].format, "MP4");
assert.equal(responseVideo({...video, incognito: true}), undefined);
assert.equal(responseVideo({...video, method: "POST"}), undefined);
for (const path of ["file.ts", "clip.m4s", "init.mp4", "seg-2.mp4", "song.mp3"])
  assert.equal(responseVideo({...video, url: host + path}), undefined);
assert.equal(detect({url: host + "manifest.mpd"}).playlist, true);
assert.equal(detect({url: host + "playlist", mime: "application/vnd.apple.mpegurl"}).format, "HLS");
assert.equal(detect({url: "blob:https://example.org/id", video: true}), undefined);
for (let i = 0; i < 100; ++i) merge(list, detect({url: host + i + ".mp4"}));
assert.equal(list.length, 40);

const db = {code, auto: true};
let state, events;
const action = name => async id => {
  assert.equal(id, state.id);
  events.push(name);
  state.paused = name === "pause";
  if (name === "cancel") Object.assign(state, {state: "interrupted", error: "USER_CANCELED"});
};
globalThis.chrome = {
  storage: {local: {
    get: async key => typeof key === "string" ? {[key]: db[key]} : {...db},
    set: async patch => Object.assign(db, patch), remove: async name => delete db[name]
  }},
  alarms: {create: async () => {}, clear: async () => {}},
  downloads: {
    search: async () => [state],
    pause: action("pause"), cancel: action("cancel"), resume: action("resume"),
    erase: async query => { events.push(["erase", query]); return [state.id]; }
  }
};

async function run(path, expected, changes = {}, excluded = false) {
  events = [];
  state = {id: 4, startTime: "test", danger: "safe", url: host + path, paused: false,
           state: "in_progress", totalBytes: 5, ...changes};
  // Duplicate events for one download ID must never race two submissions.
  await Promise.all([take({...state}, () => excluded), take({...state}, () => excluded)]);
  assert.deepEqual(events, expected, path);
  assert.equal(db["resume:4"], undefined);
}
const fallback = ["pause", "resume"];
await run("plain", [], {incognito: true});
await run("plain", [], {paused: true});
await run("plain", [], {danger: "dangerous"});
await run("plain", [], {state: "complete"});
await run("plain", [], {byExtensionId: "other"});
await run("plain", [], {url: "blob:https://example.org/1"});
await run("plain", [], {}, true);
db.auto = false;
await run("plain", []);
db.auto = true;
db.code = generateCode();
await run("plain", []);
db.code = code;
await run("login", fallback);
await run("missing", fallback);
await run("plain", fallback, {totalBytes: 123});
await run("plain", ["pause", "cancel", ["erase",
  {id: 4, startTime: "test", state: "interrupted", error: "USER_CANCELED"}]]);
state.state = "in_progress";
delete state.error;
state.paused = true;
db["resume:4"] = {start: "test"};
events = [];
await recover("resume:4");
assert.deepEqual(events, ["resume"]);
assert.equal((await send(code, "video", host + "login")).ok, false);

const manifest = JSON.parse(readFileSync(join(dir, "manifest.json")));
const listeners = {};
const event = name => ({addListener(fn) { listeners[name] = fn; }});
const session = {}, badges = {};
Object.assign(chrome, {
  webRequest: {onBeforeRequest: event("start"), onHeadersReceived: event("headers")},
  webNavigation: {onCommitted: event("commit")},
  tabs: {onRemoved: event("removed"), onReplaced: event("replaced")},
  action: {setBadgeText: async ({tabId, text}) => { badges[tabId] = text; }},
  runtime: {
    onMessage: event("message"), onStartup: event("startup"), onInstalled: event("install"),
    getURL: path => "chrome-extension://test/" + path
  }
});
chrome.storage.session = {
  get: async name => name ? {[name]: structuredClone(session[name])} : structuredClone(session),
  set: async patch => Object.assign(session, structuredClone(patch)),
  remove: async name => delete session[name]
};
chrome.storage.onChanged = event("change");
chrome.alarms.onAlarm = event("alarm");
chrome.downloads.onCreated = event("created");
db.sniff = true;
await load(manifest.background.service_worker);
const flush = () => new Promise(resolve => setImmediate(resolve));
listeners.headers(video);
listeners.headers(video);
listeners.headers({...video, tabId: 3, url: host + "movie.mpd"});
await flush();
assert.equal(badges[2], "1");
assert.equal(badges[3], "1");
assert.equal(session["media:3"][0].format, "DASH");
// Attachment requests start as top-level navigations, but never commit.
const attachment = {type: "main_frame", tabId: 3, method: "GET", url: host + "export"};
listeners.start(attachment);
listeners.headers({...attachment, statusCode: 200, responseHeaders: [
  {name: "Content-Disposition", value: "attachment; filename=guide.zip"}
]});
await flush();
assert.equal(badges[3], "1", "an attachment must preserve the page's video badge");
assert.equal(session["media:3"][0].format, "DASH");
assert.ok(manifest.permissions.includes("webNavigation"));
listeners.commit({tabId: 3, frameId: 1, url: host + "child"});
await flush();
assert.equal(session["media:3"][0].format, "DASH");
listeners.commit({tabId: 3, frameId: 0, url: host});
await flush();
assert(!session["media:3"]);
assert.equal(badges[3], "");
assert(session["media:2"]);
// A video opened directly can send its headers before the document commits.
listeners.headers({...video, tabId: 3, url: host + "old.mpd"});
listeners.headers({...video, tabId: 3, type: "main_frame"});
listeners.commit({tabId: 3, frameId: 0, url: video.url + "#t=2"});
await flush();
assert.deepEqual(session["media:3"].map(row => row.url), [video.url]);
assert.equal(badges[3], "1");
listeners.start({type: "main_frame", tabId: 3, method: "POST", url: host + "report"});
events = [];
listeners.created({...state, paused: false, url: host + "report"});
await flush();
assert.deepEqual(events, []);
const message = {op: "video", url: video.url};
assert.equal(listeners.message(message, {url: host}, () => assert.fail()), undefined);
const reply = await new Promise(resolve => listeners.message(message, {url: chrome.runtime.getURL("popup.html")}, resolve));
assert.equal(reply.ok, true);
db.sniff = false;
await listeners.change({sniff: {newValue: false}}, "local");
await flush();
assert.deepEqual(session, {});
listeners.headers(video);
await flush();
assert.deepEqual(session, {});
db.sniff = true;
listeners.headers(video);
listeners.removed(2);
await flush();
assert.deepEqual(session, {});
