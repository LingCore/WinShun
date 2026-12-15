export function httpUrl(raw) {
  if (!raw || raw.length > 8192) return "";
  try {
    const url = new URL(raw);
    if (!["https:", "http:"].includes(url.protocol) || url.username || url.password) return "";
    if (url.hostname === "127.0.0.1" && url.port === "41687") return "";
    url.hash = "";
    return url.href;
  } catch { return ""; }
}

const formats = new Map([
  ["video/mp4", "MP4"], ["application/mp4", "MP4"], ["video/webm", "WebM"],
  ["video/x-matroska", "MKV"], ["video/quicktime", "MOV"], ["video/x-flv", "FLV"],
  ["video/x-msvideo", "AVI"], ["video/ogg", "OGV"], ["video/mpeg", "MPEG"]
]);

export function detect({url: raw, mime = "", size = -1, width = 0, height = 0, video = false}) {
  const url = httpUrl(raw);
  if (!url) return;
  const path = new URL(url).pathname;
  const type = mime.split(";")[0].trim().toLowerCase();
  if (/\.(ts|m4s|m4a|cmf[av]|vtt|srt|aac|key|m4f|mp4v|mp3)$/i.test(path) ||
      /^(audio\/|image\/|text\/html|video\/mp2t|application\/json)/.test(type)) return;
  let format;
  if (/\.m3u8?$/i.test(path) || type.includes("mpegurl")) format = "HLS";
  else if (/\.mpd$/i.test(path) || type === "application/dash+xml") format = "DASH";
  const playlist = !!format;
  if (!playlist) {
    // Suppress common initialization and media chunks from adaptive players.
    if (/(?:^|\/)(?:init|seg(?:ment)?|chunk|frag(?:ment)?)[-_]?\d*\.mp4$/i.test(path)) return;
    const extension = path.match(/\.(mp4|m4v|webm|mkv|mov|flv|avi|ogv|mpeg|mpg|wmv|3gp)$/i);
    format = formats.get(type) || extension?.[1].toUpperCase();
    if (!format && (video || type.startsWith("video/"))) format = "视频";
  }
  if (!format) return;
  return {url, format, playlist, size, width, height};
}

export function responseVideo(details) {
  if (details.tabId < 0 || details.incognito || details.method !== "GET" ||
      ![200, 206].includes(details.statusCode)) return;
  const field = name => details.responseHeaders?.find(h => h.name.toLowerCase() === name)?.value || "";
  const size = details.statusCode === 206 ? field("content-range").split("/")[1] : field("content-length");
  return detect({url: details.url, mime: field("content-type"), size: Number(size) || -1});
}

export function merge(list, entry) {
  const old = list.find(row => row.url === entry.url);
  if (old) {
    if (entry.size > 0) old.size = entry.size;
    if (entry.width && entry.height) Object.assign(old, {width: entry.width, height: entry.height});
    if (entry.playlist || old.format === "视频") Object.assign(old, {format: entry.format, playlist: entry.playlist});
  } else {
    list.unshift(entry);
    list.splice(40);
  }
  return list;
}

// Runs inside the selected page's isolated world only when the user opens
// the popup. This also catches videos loaded from the browser cache.
export function pageVideos() {
  return Array.from(document.querySelectorAll("video")).slice(0, 20).flatMap(v => {
    const sources = Array.from(v.querySelectorAll("source[src]")).slice(0, 10)
      .map(s => ({url: s.src, mime: s.type, video: true}));
    return [{url: v.currentSrc || v.src, width: v.videoWidth, height: v.videoHeight, video: true}, ...sources];
  });
}
