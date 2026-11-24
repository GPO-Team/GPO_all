const { isAllowedOrigin } = require("../protocol/origin-policy.cjs");
const { sendJson, readJson } = require("./service-http.cjs");

const authForms = {
  "/api/auth/login": "login",
  "/api/auth/register": "register",
  "/api/auth/forgot-password": "forgot",
  "/api/auth/reset-password": "reset",
};
const groupPath = "/api/auth/group";
const unavailable = response => sendJson(response, 503, { ok: false, code: "auth_unavailable" });

const createAuthHttpHandler = ({ accounts, groups } = {}) => async (request, response) => {
  if (!isAllowedOrigin(request.headers.origin)) return sendJson(response, 403, { ok: false, code: "origin_forbidden" });
  if (request.headers.origin) { response.setHeader("Access-Control-Allow-Origin", request.headers.origin); response.setHeader("Vary", "Origin"); }
  if (request.method === "OPTIONS") {
    response.setHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    response.setHeader("Access-Control-Allow-Headers", "Authorization, Content-Type");
    response.writeHead(204); response.end(); return;
  }
  try {
    const path = new URL(request.url, "http://localhost").pathname;
    const token = /^Bearer ([A-Za-z0-9_-]+)$/i.exec(request.headers.authorization || "")?.[1];
    if (path === groupPath && request.method === "GET") {
      return groups ? sendJson(response, 200, await groups(token)) : unavailable(response);
    }
    if (request.method === "POST") {
      if (path === "/api/auth/logout") {
        if (!accounts) return unavailable(response);
        await accounts.logout(token);
        return sendJson(response, 200, { ok: true });
      }
      if (path.startsWith(`${groupPath}/`)) {
        if (!groups) return unavailable(response);
        const action = path.slice(groupPath.length + 1);
        if (action) return sendJson(response, 200, await groups(token, action, await readJson(request, 8192)));
      }
      const kind = Object.hasOwn(authForms, path) ? authForms[path] : null;
      if (kind) {
        const body = await readJson(request, 8192);
        const { validateAuth, normalizeEmail, normalizeIdentifier } = await import("../../shared/auth-validation.js");
        const errors = validateAuth(kind, body);
        if (Object.keys(errors).length) return sendJson(response, 400, { ok: false, code: "invalid_input", errors });
        if (!accounts) return unavailable(response);
        if (kind === "login") {
          return sendJson(response, 200, await accounts.login({
            identifier: normalizeIdentifier(body.identifier), password: body.password,
          }));
        }
        if (kind === "register") {
          await accounts.register({
            displayName: body.displayName.trim(), email: normalizeEmail(body.email), password: body.password,
          });
          return sendJson(response, 201, { ok: true });
        }
        return unavailable(response);
      }
    }
    return sendJson(response, 404, { ok: false, code: "not_found" });
  } catch (error) {
    if (!error.statusCode) return unavailable(response);
    return sendJson(response, error.statusCode, { ok: false, code: error.code });
  }
};
module.exports = { createAuthHttpHandler };
