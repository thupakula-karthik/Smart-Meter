import { getStore } from "@netlify/blobs";

const STORE_NAME = "smartmeter";
const DEFAULT_DATA = {
  v: 0, i: 0, p: 0, e: 0, f: 0, pf: 0,
  trip: false, limit: 15.0, low_limit: 0.25,
  low_alert: false, relay: false, daily_kwh: 0.0,
  s_bulb: false, s_fan: false, s_tv: false,
  s_fridge: false, s_ac: false,
  r_bulb_i: 0.09, r_fan_p: 75.0, r_tv_p: 120.0,
  r_fridge_p: 250.0, r_ac_p: 1800.0,
  last_seen: 0
};

export default async (req) => {
  const store = getStore(STORE_NAME);
  const url = new URL(req.url);
  const path = url.pathname.replace(/^\/(\.netlify\/functions\/api|api)/, "");

  const json = (body, status = 200) =>
    new Response(JSON.stringify(body), {
      status,
      headers: {
        "Content-Type": "application/json",
        "Cache-Control": "no-store",
        "Access-Control-Allow-Origin": "*",
        "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
        "Access-Control-Allow-Headers": "Content-Type"
      }
    });

  if (req.method === "OPTIONS") {
    return json({ ok: true });
  }

  // 1. ESP32 pushes live telemetry
  if (req.method === "POST" && path === "/telemetry") {
    const incoming = await req.json().catch(() => null);
    if (!incoming) return json({ ok: false, error: "Invalid JSON" }, 400);
    const current = (await store.get("latest", { type: "json" })) || DEFAULT_DATA;
    const merged = { ...current, ...incoming, last_seen: Date.now() };
    await store.setJSON("latest", merged);
    return json({ ok: true });
  }

  // 2. Dashboard fetches latest telemetry
  if (req.method === "GET" && path === "/latest") {
    const data = (await store.get("latest", { type: "json" })) || DEFAULT_DATA;
    const online = Date.now() - (data.last_seen || 0) < 10000;
    return json({ online, data });
  }

  // 3. Dashboard queues a command (relay / threshold / toggle)
  if (req.method === "POST" && path === "/command") {
    const cmd = await req.json().catch(() => null);
    if (!cmd) return json({ ok: false, error: "Invalid JSON" }, 400);
    const queue = (await store.get("commands", { type: "json" })) || [];
    queue.push(cmd);
    await store.setJSON("commands", queue);
    return json({ ok: true, queued: queue.length });
  }

  // 4. ESP32 pulls & clears queued commands
  if (req.method === "GET" && path === "/commands") {
    const queue = (await store.get("commands", { type: "json" })) || [];
    if (queue.length > 0) await store.setJSON("commands", []);
    return json({ commands: queue });
  }

  return json({ ok: true, service: "smartmeterkucet-netlify-api" });
};
