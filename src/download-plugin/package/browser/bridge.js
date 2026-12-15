const encoder = new TextEncoder();
const encode = bytes => btoa(String.fromCharCode(...bytes));
const decode = text => Uint8Array.from(atob(text), c => c.charCodeAt(0));

export const generateCode = () => encode(crypto.getRandomValues(new Uint8Array(32)));

export async function send(code, op, url, size) {
  if (!code) throw new Error("unpaired");
  const key = await crypto.subtle.importKey("raw", decode(code), "AES-GCM", false, ["encrypt", "decrypt"]);
  const iv = crypto.getRandomValues(new Uint8Array(12));
  const bytes = encoder.encode(JSON.stringify({op, url, size, at: Date.now()}));
  const encrypted = await crypto.subtle.encrypt(
    {name: "AES-GCM", iv, additionalData: encoder.encode("winshun/1/request")}, key, bytes);
  const response = await fetch("http://127.0.0.1:41687/v1", {
    method: "POST", body: encode([...iv, ...new Uint8Array(encrypted)]),
    credentials: "omit", redirect: "error", cache: "no-store",
    signal: AbortSignal.timeout(op === "ping" ? 1500 : 5500)
  });
  if (!response.ok || !(Number(response.headers.get("Content-Length")) > 0 &&
                        Number(response.headers.get("Content-Length")) <= 8192)) throw new Error("offline");
  const packet = decode(await response.text());
  const result = await crypto.subtle.decrypt(
    {name: "AES-GCM", iv: packet.slice(0, 12), additionalData: encoder.encode("winshun/1/reply")},
    key, packet.slice(12));
  const ack = JSON.parse(new TextDecoder().decode(result));
  if (ack.id !== encode(iv) || typeof ack.ok !== "boolean") throw new Error("bad reply");
  return ack;
}
