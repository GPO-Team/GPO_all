import WebSocket from "ws";
import { describe, expect, it, vi } from "vitest";
import routeServerModule from "./route-server.cjs";

const { createRouteServer, WS_AUTH_PROTOCOL, WS_TOKEN_PREFIX } = routeServerModule;
const goodToken = "g".repeat(43);
const silentLogger = { warn() {}, error() {} };

const fakeAccounts = () => {
  const valid = new Set([goodToken]);
  return {
    valid,
    verifySession: vi.fn(async token => {
      if (!valid.has(token)) throw Object.assign(new Error("Invalid credentials."), { statusCode: 401, code: "invalid_credentials" });
      return { id: 1, username: "operator", role: "user", permissions: [] };
    }),
  };
};

const start = async (accounts, options) => {
  const artifactStore = { writeRoute: vi.fn(async () => {}) };
  const missionService = { list: vi.fn(async () => []), drain: async () => {} };
  const server = createRouteServer({ artifactStore, missionService, accounts, host: "127.0.0.1", port: 0, logger: silentLogger, ...options });
  await new Promise(resolve => server.wss.once("listening", resolve));
  return { server, artifactStore, port: server.wss.address().port };
};

const connect = (url, protocols) => new Promise(resolve => {
  const socket = new WebSocket(url, protocols);
  socket.once("open", () => resolve({ socket, status: "open" }));
  socket.once("unexpected-response", (request, response) => { resolve({ socket, status: response.statusCode }); request.destroy(); });
  socket.once("error", () => resolve({ socket, status: "error" }));
});

describe("route service authorization", () => {
  it("blocks protected APIs and UI sockets when authorization is required without a database", async () => {
    const { server, port } = await start(undefined, { requireAuth: true });
    try {
      expect((await fetch(`http://127.0.0.1:${port}/health`)).status).toBe(200);
      expect((await fetch(`http://127.0.0.1:${port}/api/missions`)).status).toBe(503);
      const { socket, status } = await connect(`ws://127.0.0.1:${port}/ui`);
      socket.terminate();
      expect(status).toBe(503);
    } finally { await server.close(); }
  });

  it("selects the warehouse by authenticated group and can open the shared workspace", async () => {
    const accounts = fakeAccounts();
    accounts.verifySession.mockResolvedValue({ id: 1, group_id: 7 });
    const warehouseService = { get: async () => ({ ok: true, workspace: "shared" }), drain: async () => {} };
    const warehouseForGroup = vi.fn(groupId => ({ get: async () => ({ ok: true, workspace: groupId }) }));
    const { server, port } = await start(accounts, { warehouseService, warehouseForGroup });
    try {
      const url = `http://127.0.0.1:${port}/api/warehouse`;
      const headers = { Authorization: `Bearer ${goodToken}` };
      expect(await (await fetch(url, { headers })).json()).toMatchObject({ workspace: 7 });
      expect(await (await fetch(url + "?workspace=shared", { headers })).json()).toMatchObject({ workspace: "shared" });
      expect(warehouseForGroup).toHaveBeenCalledExactlyOnceWith(7);
    } finally { await server.close(); }
  });

  it("rejects stale workspace requests after switching a session to a different group", async () => {
    const accounts = fakeAccounts();
    accounts.verifySession.mockResolvedValue({ id: 1, group_id: 7 });
    const { server, port } = await start(accounts);
    try {
      const response = await fetch(`http://127.0.0.1:${port}/api/missions`, {
        headers: { Authorization: `Bearer ${goodToken}`, "X-GPO-Group": "8" },
      });
      expect(response.status).toBe(409);
      expect(await response.json()).toMatchObject({ code: "workspace_changed" });
      const connected = await connect(`ws://127.0.0.1:${port}/ui`, [WS_AUTH_PROTOCOL, `${WS_TOKEN_PREFIX}${goodToken}`]);
      expect(connected.status).toBe("open");
      accounts.verifySession.mockResolvedValue({ id: 1, group_id: 8 });
      const reply = new Promise(resolve => connected.socket.once("message", data => resolve(JSON.parse(data))));
      connected.socket.send(JSON.stringify({ type: "route", requestId: "stale", route: [] }));
      expect(await reply).toMatchObject({ code: "workspace_changed", statusCode: 409 });
      connected.socket.terminate();
    } finally { await server.close(); }
  });
  it("requires a bearer session for mission APIs but keeps health checks public", async () => {
    const accounts = fakeAccounts();
    const { server, port } = await start(accounts);
    const base = `http://127.0.0.1:${port}`;
    try {
      expect((await fetch(`${base}/health`)).status).toBe(200);
      const anonymous = await fetch(`${base}/api/missions`, { headers: { Origin: "http://127.0.0.1:5173" } });
      expect(anonymous.status).toBe(401);
      expect(anonymous.headers.get("access-control-allow-origin")).toBe("http://127.0.0.1:5173");
      expect(await anonymous.json()).toMatchObject({ code: "unauthorized" });
      expect((await fetch(`${base}/api/missions`, { headers: { Authorization: "Bearer wrong" } })).status).toBe(401);
      const signedIn = await fetch(`${base}/api/missions`, { headers: { Authorization: `Bearer ${goodToken}` } });
      expect(signedIn.status).toBe(200);
      const preflight = await fetch(`${base}/api/missions`, { method: "OPTIONS", headers: { Origin: "http://127.0.0.1:5173" } });
      expect(preflight.status).toBe(204);
      expect(preflight.headers.get("access-control-allow-headers")).toContain("Authorization");
    } finally { await server.close(); }
  });

  it("accepts UI sockets only with a valid session subprotocol and re-checks each command", async () => {
    const accounts = fakeAccounts();
    const { server, port, artifactStore } = await start(accounts);
    const url = `ws://127.0.0.1:${port}/ui`;
    const sockets = [];
    try {
      const anonymous = await connect(url);
      sockets.push(anonymous.socket);
      expect(anonymous.status).toBe(401);
      const forged = await connect(url, [WS_AUTH_PROTOCOL, `${WS_TOKEN_PREFIX}${"x".repeat(43)}`]);
      sockets.push(forged.socket);
      expect(forged.status).toBe(401);

      const signedIn = await connect(url, [WS_AUTH_PROTOCOL, `${WS_TOKEN_PREFIX}${goodToken}`]);
      sockets.push(signedIn.socket);
      expect(signedIn.status).toBe("open");
      expect(signedIn.socket.protocol).toBe(WS_AUTH_PROTOCOL);

      accounts.valid.delete(goodToken);
      const closed = new Promise(resolve => signedIn.socket.once("close", code => resolve(code)));
      const reply = new Promise(resolve => signedIn.socket.once("message", data => resolve(JSON.parse(data.toString()))));
      signedIn.socket.send(JSON.stringify({ type: "route", requestId: "r-1", route: [{ x: 0, y: 0 }] }));
      expect(await reply).toMatchObject({ requestId: "r-1", ok: false, code: "unauthorized" });
      expect(await closed).toBe(4401);
      expect(artifactStore.writeRoute).not.toHaveBeenCalled();
    } finally {
      sockets.forEach(socket => socket.terminate());
      await server.close();
    }
  });

  it("keeps the open behaviour when account storage is not configured", async () => {
    const { server, port } = await start(undefined);
    try {
      expect((await fetch(`http://127.0.0.1:${port}/api/missions`)).status).toBe(200);
      const { socket, status } = await connect(`ws://127.0.0.1:${port}/ui`, [WS_AUTH_PROTOCOL, `${WS_TOKEN_PREFIX}mock-token-1`]);
      expect(status).toBe("open");
      expect(socket.protocol).toBe(WS_AUTH_PROTOCOL);
      socket.terminate();
    } finally { await server.close(); }
  });
});
