import {send} from "./bridge.js";

// Only the worker keeps the short-lived session key. A restarted plugin
// issues a new key, so always authenticate the ping before pausing anything.
export const nativeHost = "com.winshun.download";
let session = "", connecting;
const ping = async code => {
  try { return !!code && (await send(code, "ping")).ok; }
  catch { return false; }
};

async function discover() {
  const prefs = await chrome.storage.local.get({code: "", disconnected: false});
  if (prefs.disconnected) return "";
  if (await ping(session)) return session;
  session = "";
  if (await ping(prefs.code)) return prefs.code; // existing 1.1 installations
  let timer;
  try {
    const reply = await Promise.race([
      chrome.runtime.sendNativeMessage(nativeHost, {op: "connect"}),
      new Promise(resolve => { timer = setTimeout(resolve, 1500); })
    ]);
    if (typeof reply?.key !== "string" || !/^[0-9a-f]{64}$/.test(reply.key)) return "";
    const code = btoa(String.fromCharCode(...reply.key.match(/../g).map(hex => parseInt(hex, 16))));
    if (await ping(code)) session = code;
    return session;
  } catch {
    return ""; // host offline or not installed
  } finally {
    clearTimeout(timer);
  }
}

export async function connection() {
  connecting ??= discover().finally(() => { connecting = null; });
  const code = await connecting;
  if (!code || (await chrome.storage.local.get("disconnected")).disconnected) return "";
  return code;
}

export function resetConnection() { session = ""; }
