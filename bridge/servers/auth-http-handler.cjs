const { isAllowedOrigin } = require("../protocol/origin-policy.cjs");
const { createRateLimiter } = require("../services/rate-limiter.cjs");
const { sendJson, readJson } = require("./service-http.cjs");

const authForms = {
  "/api/auth/login": "login",
  "/api/auth/register": "register",
  "/api/auth/forgot-password": "forgot",
  "/api/auth/reset-password": "reset",
  "/api/auth/verify-email": "verify",
  "/api/auth/resend-verification": "resend",
};
const groupPath = "/api/auth/group";
const adminUsersPath = "/api/auth/admin/users";
const windowMs = 15 * 60 * 1000;
const unavailable = response => sendJson(response, 503, { ok: false, code: "auth_unavailable" });
const tooManyRequests = (response, retryAfter) => {
  response.setHeader("Retry-After", String(retryAfter));
  return sendJson(response, 429, { ok: false, code: "too_many_requests", retryAfter });
};
const bearerToken = request => /^Bearer ([A-Za-z0-9_-]+)$/i.exec(request.headers.authorization || "")?.[1];

const clientAddress = (request, trustProxy) => {
  const forwarded = trustProxy ? String(request.headers["x-forwarded-for"] || "").split(",")[0].trim() : "";
  return forwarded || request.socket?.remoteAddress || "unknown";
};

const createAuthHttpHandler = ({ accounts, groups, admin, passwordResetAvailable = Boolean(accounts), trustProxy = false, limits = {}, logger = console } = {}) => {
  // All auth forms from one address, and failed sign-ins for one account, are limited separately.
  const requestLimiter = createRateLimiter({ limit: limits.requests ?? 30, windowMs });
  const failureLimiter = createRateLimiter({ limit: limits.loginFailures ?? 10, windowMs });

  async function handleForm(kind, request, response) {
    const retryAfter = requestLimiter.hit(clientAddress(request, trustProxy));
    if (retryAfter) return tooManyRequests(response, retryAfter);
    const body = await readJson(request, 8192);
    const { validateAuth, normalizeEmail, normalizeIdentifier } = await import("../../shared/auth-validation.js");
    const errors = validateAuth(kind, body);
    if (Object.keys(errors).length) return sendJson(response, 400, { ok: false, code: "invalid_input", errors });
    if (!accounts) return unavailable(response);

    if (kind === "login") {
      const identifier = normalizeIdentifier(body.identifier);
      let accountKey;
      try {
        const session = await accounts.login({ identifier, password: body.password }, userId => {
          accountKey = userId ? `user:${userId}` : `identifier:${identifier.toLowerCase()}`;
          const retryAfter = failureLimiter.blocked(accountKey);
          if (retryAfter) throw Object.assign(new Error("Too many sign-in attempts"), { retryAfter });
        });
        failureLimiter.reset(accountKey);
        return sendJson(response, 200, session);
      } catch (error) {
        if (error.retryAfter) return tooManyRequests(response, error.retryAfter);
        if (error.statusCode === 401 && accountKey) failureLimiter.hit(accountKey);
        throw error;
      }
    }
    if (kind === "register") {
      const registration = await accounts.register({ displayName: body.displayName.trim(), email: normalizeEmail(body.email), password: body.password });
      return sendJson(response, 201, { ok: true, ...registration });
    }
    if (kind === "forgot" && !passwordResetAvailable) return sendJson(response, 503, { ok: false, code: "password_reset_unavailable" });
    if (kind === "forgot") await accounts.requestPasswordReset(normalizeEmail(body.email));
    else if (kind === "resend") await accounts.resendVerification(normalizeEmail(body.email));
    else if (kind === "reset") await accounts.resetPassword(body.token, body.password);
    else if (kind === "verify") await accounts.verifyEmail(body.token);
    return sendJson(response, 200, { ok: true });
  }

  return async (request, response) => {
    if (!isAllowedOrigin(request.headers.origin)) return sendJson(response, 403, { ok: false, code: "origin_forbidden" });
    if (request.headers.origin) { response.setHeader("Access-Control-Allow-Origin", request.headers.origin); response.setHeader("Vary", "Origin"); }
    if (request.method === "OPTIONS") {
      response.setHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
      response.setHeader("Access-Control-Allow-Headers", "Authorization, Content-Type, X-GPO-Group");
      response.writeHead(204); response.end(); return;
    }
    try {
      const { pathname: path, searchParams } = new URL(request.url, "http://localhost");
      const token = bearerToken(request);
      if (request.method === "GET") {
        if (path === "/api/auth/password-recovery") return sendJson(response, 200, { available: passwordResetAvailable });
        if (path === "/api/auth/me") return accounts ? sendJson(response, 200, await accounts.me(token)) : unavailable(response);
        if (path === groupPath) return groups ? sendJson(response, 200, await groups(token)) : unavailable(response);
        if (path === adminUsersPath) return admin ? sendJson(response, 200, await admin.listUsers(token, searchParams.get("after"))) : unavailable(response);
      }
      if (request.method === "POST") {
        if (path === "/api/auth/logout" || path === "/api/auth/logout-all") {
          if (!accounts) return unavailable(response);
          await (path === "/api/auth/logout" ? accounts.logout(token) : accounts.logoutAll(token));
          return sendJson(response, 200, { ok: true });
        }
        if (path.startsWith(`${groupPath}/`)) {
          if (!groups) return unavailable(response);
          const action = path.slice(groupPath.length + 1);
          if (action) return sendJson(response, 200, await groups(token, action, await readJson(request, 8192)));
        }
        const adminMatch = path.match(/^\/api\/auth\/admin\/users\/(\d{1,10})$/);
        if (adminMatch) {
          if (!admin) return unavailable(response);
          return sendJson(response, 200, await admin.updateUser(token, Number(adminMatch[1]), await readJson(request, 8192), searchParams.get("after")));
        }
        const kind = Object.hasOwn(authForms, path) ? authForms[path] : null;
        if (kind) return await handleForm(kind, request, response);
      }
      return sendJson(response, 404, { ok: false, code: "not_found" });
    } catch (error) {
      if (!error.statusCode) {
        logger.error(JSON.stringify({ service: "auth", code: "internal_error", error: error.message, dbCode: error.code }));
        return unavailable(response);
      }
      return sendJson(response, error.statusCode, { ok: false, code: error.code, ...(error.errors ? { errors: error.errors } : {}) });
    }
  };
};
module.exports = { createAuthHttpHandler, bearerToken };
