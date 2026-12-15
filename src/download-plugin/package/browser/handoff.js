import {httpUrl} from "./media.js";
import {connection} from "./connection.js";
import {send} from "./bridge.js";

const prefix = "resume:";
const pending = new Set();
const safe = item => item && item.state === "in_progress" && !item.incognito &&
  !item.byExtensionId && item.danger === "safe" && !/html|mpegurl|dash\+xml/i.test(item.mime || "");
const lookup = async id => (await chrome.downloads.search({id}))[0];

async function forget(name) {
  await chrome.storage.local.remove(name);
  await chrome.alarms.clear(name);
}

// Chrome reports both manual and API cancellations as USER_CANCELED. Only
// erase a record we saw paused and cancelled ourselves after a positive ACK.
async function settle(name, id, {start, accepted, cancelled}) {
  let item = await lookup(id);
  if (!start || item?.startTime !== start) return;
  if (!cancelled) {
    if (item.state !== "in_progress" || !item.paused) return;
    if (!accepted) return chrome.downloads.resume(id);
    await chrome.downloads.cancel(id);
    item = await lookup(id);
  }
  if (!accepted || item?.startTime !== start || item.state !== "interrupted" ||
      item.error !== "USER_CANCELED") return;
  try {
    await chrome.downloads.erase({id, startTime: start, state: "interrupted", error: "USER_CANCELED"});
  } catch {
    // Let the existing recovery alarm retry history cleanup once, without
    // issuing another cancel or resuming a download owned by WinShun.
    if (!cancelled) {
      await chrome.storage.local.set({[name]: {start, accepted, cancelled: true}});
      return false;
    }
  }
}

// A service worker may be discarded mid-request. Only resume downloads
// for which this extension recorded responsibility, never a reused ID.
export async function recover(name) {
  if (!name.startsWith(prefix)) return;
  const id = Number(name.slice(prefix.length));
  if (!Number.isInteger(id) || pending.has(id)) return;
  pending.add(id);
  try {
    const record = (await chrome.storage.local.get(name))[name];
    if (record && await settle(name, id, record) !== false) await forget(name);
  } finally {
    pending.delete(id);
  }
}

export async function recoverAll() {
  for (const name of Object.keys(await chrome.storage.local.get(null))) await recover(name);
}

export async function take(item, excluded) {
  const {id, startTime: start} = item;
  const url = httpUrl(item.finalUrl || item.url);
  if (!safe(item) || item.paused || !url || pending.has(id) || excluded(item.url, url)) return;
  const name = prefix + id;
  pending.add(id);
  let paused = false, recorded = false, accepted = false;
  try {
    const enabled = async () => {
      const prefs = await chrome.storage.local.get({auto: true, disconnected: false});
      return prefs.auto && !prefs.disconnected;
    };
    if (!await enabled()) return;
    const code = await connection();
    if (!code || !await enabled()) return;
    const live = await lookup(id);
    if (!safe(live) || live.paused || live.startTime !== start || excluded(live.url, url)) return;
    await chrome.storage.local.set({[name]: {start}});
    recorded = true;
    await chrome.alarms.create(name, {delayInMinutes: 0.5, periodInMinutes: 0.5});
    if (!await enabled()) return;
    await chrome.downloads.pause(id);
    paused = true;
    const current = await lookup(id);
    if (!safe(current) || !current.paused || current.startTime !== start ||
        httpUrl(current.finalUrl || current.url) !== url || !await enabled()) return;
    const result = await send(code, "take", url, current.totalBytes);
    if (result.ok) {
      accepted = true;
      await chrome.storage.local.set({[name]: {start, accepted}});
    }
  } catch {
    // Offline, invalid pairing, browser finished first or the user cancelled.
  } finally {
    try {
      if (recorded && (!paused || await settle(name, id, {start, accepted}) !== false))
        await forget(name);
    } catch {
      // Keep the recovery alarm if the browser operation failed.
    } finally {
      pending.delete(id);
    }
  }
}
