const http = require("http");
const { bearerToken, createAuthHttpHandler } = require("./auth-http-handler.cjs");
const { sendJson } = require("./service-http.cjs");
const {createMissionHttpHandler} = require("./mission-http-handler.cjs");
const {createWarehouseHttpHandler} = require("./warehouse-http-handler.cjs");
const WebSocket = require("ws");
const { createRouteService } = require("../services/route-service.cjs");
const { isAllowedOrigin, verifyWebSocketOrigin } = require("../protocol/origin-policy.cjs");

// Browsers cannot set headers on WebSocket, so the UI offers the session token as a subprotocol.
const WS_AUTH_PROTOCOL = "gpo.auth";
const WS_TOKEN_PREFIX = "gpo.token.";
const publicPaths = new Set(["/health", "/ready"]);
const webSocketToken = request => String(request.headers["sec-websocket-protocol"] || "")
  .split(",").map(value => value.trim()).find(value => value.startsWith(WS_TOKEN_PREFIX))?.slice(WS_TOKEN_PREFIX.length);

const safeJsonParse = (text) => {
  try {
    return JSON.parse(text);
  } catch {
    return null;
  }
};

const normalizeIncomingPayload = async (payload) => {
  if (payload?.type !== "route.command") return payload;
  const { unwrapRouteCommand } = await import("../../shared/contracts/index.js");
  return unwrapRouteCommand(payload);
};

const createRouteServer = ({ artifactStore, host, port, routeService: suppliedRouteService, missionService, warehouseService, warehouseForGroup, accounts, groups, admin, requireAuth = Boolean(accounts), passwordResetAvailable, trustProxy, ready, logger = console }) => {
  const missionHandler = createMissionHttpHandler({missionService,getStatus:() => getStatus(),ready});
  const warehouseHandler = warehouseService && createWarehouseHttpHandler({warehouseService, warehouseForGroup});
  const authHandler = createAuthHttpHandler({ accounts, groups, admin, passwordResetAvailable, trustProxy, logger });
  const authEnabled = requireAuth || Boolean(accounts);
  // With account storage configured, every mission and warehouse request needs a valid session.
  const authorize = async (request, response) => {
    if (!accounts) {
      const origin = request.headers.origin;
      if (origin) { response.setHeader("Access-Control-Allow-Origin", origin); response.setHeader("Vary", "Origin"); }
      sendJson(response, 503, { ok: false, code: "auth_unavailable", error: "Authorization service unavailable." });
      return false;
    }
    try {
      request.user = await accounts.verifySession(bearerToken(request));
      const expectedGroup = request.headers["x-gpo-group"];
      if (expectedGroup !== undefined && expectedGroup !== String(request.user.group_id ?? "shared")) {
        const origin = request.headers.origin;
        if (origin && isAllowedOrigin(origin)) response.setHeader("Access-Control-Allow-Origin", origin);
        sendJson(response, 409, { ok: false, code: "workspace_changed", error: "Активная группа изменилась. Обновите страницу." });
        return false;
      }
      return true;
    } catch (error) {
      const origin = request.headers.origin;
      if (origin && isAllowedOrigin(origin)) { response.setHeader("Access-Control-Allow-Origin", origin); response.setHeader("Vary", "Origin"); }
      if (error.statusCode === 401) {
        response.setHeader("WWW-Authenticate", "Bearer");
        sendJson(response, 401, { ok: false, code: "unauthorized", error: "Sign in required." });
      } else {
        logger.error(JSON.stringify({ service: "route", code: "auth_check_failed", error: error.message }));
        sendJson(response, 503, { ok: false, code: "auth_unavailable", error: "Authorization service unavailable." });
      }
      return false;
    }
  };
  const server = http.createServer(async (request,response) => {
    const pathname = (request.url || "/").split("?")[0];
    if (/^\/api\/auth(?:\/|$)/.test(pathname)) return authHandler(request,response);
    if (authEnabled && request.method !== "OPTIONS" && !publicPaths.has(pathname)
      && isAllowedOrigin(request.headers.origin) && !await authorize(request, response)) return;
    return warehouseHandler && /^\/api\/warehouse(?:\/|$)/.test(pathname)
      ? warehouseHandler(request,response) : missionHandler(request,response);
  });
  const verifyClient = (info, done) => {
    if (!verifyWebSocketOrigin(info)) return done(false, 403);
    if (!authEnabled || (info.req.url || "/").split("?")[0] !== "/ui") return done(true);
    if (!accounts) return done(false, 503);
    accounts.verifySession(webSocketToken(info.req)).then(
      user => {
        const groupProtocol = String(info.req.headers["sec-websocket-protocol"] || "").split(",")
          .map(value => value.trim()).find(value => value.startsWith("gpo.group."));
        if (groupProtocol && groupProtocol !== `gpo.group.${user.group_id ?? "shared"}`) return done(false, 409);
        info.req.user = user;
        done(true);
      },
      error => done(false, error.statusCode === 401 ? 401 : 503),
    );
  };
  const wss = new WebSocket.Server({
    server, maxPayload: 1024 * 1024, verifyClient,
    handleProtocols: protocols => (protocols.has(WS_AUTH_PROTOCOL) ? WS_AUTH_PROTOCOL : false),
  });
  const uiClients = new Set();
  let controllerConnection = null;
  const routeService = suppliedRouteService || createRouteService({ artifactStore });
  let pending = Promise.resolve();

  wss.on("connection", (ws, request) => {
    const url = request?.url || "/";
    const isUi = url.split("?")[0] === "/ui";
    if (isUi) uiClients.add(ws);
    else controllerConnection = ws;
    console.log(`[route] client connected (${isUi ? "ui" : "controller"})`);

    ws.on("error", error => console.error("[route] socket error:", error.message));
    ws.on("message", (data) => {
      if (!isUi) return;
      const raw = safeJsonParse(data.toString());
      const requestId = typeof raw?.requestId === "string" ? raw.requestId : null;
      const reply = result => {
        if (ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify({ type: "route.ack", requestId, ...result }));
      };
      pending = pending.then(async () => {
        try {
          // Re-check on every command so logout or blocking stops an already open socket.
          let user;
          if (accounts) {
            try { user = await accounts.verifySession(webSocketToken(request)); }
            catch (error) {
              if (error.statusCode !== 401) throw error;
              reply({ ok: false, error: "Sign in required.", code: "unauthorized", statusCode: 401 });
              ws.close(4401, "unauthorized");
              return;
            }
          }
          const payload = await normalizeIncomingPayload(raw);
          if (user && (user.group_id ?? null) !== (request.user?.group_id ?? null)) {
            reply({ ok: false, code: "workspace_changed", error: "Активная группа изменилась. Обновите страницу.", statusCode: 409 });
            ws.close(4409, "workspace changed");
            return;
          }
          if (!payload) throw new Error("Invalid command contract.");
          const result = await routeService.handle(payload, {requestId, groupId: user?.group_id ?? null});
          if (!result.handled) throw new Error("Unsupported command type.");
          if (!result.missionId && controllerConnection?.readyState === WebSocket.OPEN) controllerConnection.send(JSON.stringify(payload));
          reply({ ok: true, status: "persisted", ...result });
        } catch (error) {
          reply({ ok: false, error: error.message, code:error.code || "command_failed", statusCode:error.statusCode || 503 });
        }
      });
    });

    ws.on("close", () => {
      if (isUi) uiClients.delete(ws);
      if (controllerConnection === ws) controllerConnection = null;
      console.log("[route] client disconnected");
    });
  });

  const getStatus = () => ({
    controllerConnected: controllerConnection?.readyState === WebSocket.OPEN,
    uiClientCount: uiClients.size,
  });
  server.listen(port,host);
  return {
    close: async () => {
      await pending;
      await missionService?.drain();
      await warehouseService?.drain();
      for (const client of wss.clients) client.terminate();
      await new Promise(resolve => wss.close(resolve));
      await new Promise(resolve => server.close(resolve));
    },
    getStatus,
    persistMessage: routeService.handle,
    wss,
    server,
  };
};

module.exports = { createRouteServer, normalizeIncomingPayload, safeJsonParse, WS_AUTH_PROTOCOL, WS_TOKEN_PREFIX };
