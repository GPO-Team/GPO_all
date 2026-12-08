import { AUTH_LOGIN_URL, AUTH_MOCK } from "../runtimeConfig";
import { normalizeEmail, normalizeIdentifier } from "../../../shared/auth-validation";
import { authFetch, readJsonResponse } from "./authFetch";
import { setActiveGroup } from "./authSession";

export const AUTH_ERROR_CODES = Object.freeze({
  invalidCredentials: "invalid_credentials", unavailable: "unavailable", badRequest: "bad_request", badResponse: "bad_response",
  emailNotVerified: "email_not_verified", tooManyRequests: "too_many_requests", invalidToken: "invalid_token",
});
export const LOGIN_TIMEOUT_MS = 10000;
export const MOCK_CREDENTIALS = Object.freeze({ email: "admin@example.com", password: "admin" });
export const MOCK_OFFLINE_LOGIN = "offline@example.com";

export class AuthError extends Error {
  constructor(code, message, status = null, details = {}) {
    super(message || code);
    this.name = "AuthError"; this.code = code; this.status = status;
    this.retryAfter = details.retryAfter ?? null; this.errors = details.errors ?? null;
  }
}

const parseAccount = (user) => ({
  login: String(user?.login || ""), name: String(user?.name || ""),
  role: typeof user?.role === "string" ? user.role : "",
  ...(user?.activeGroupId !== undefined ? { activeGroupId: user.activeGroupId } : {}),
  permissions: Array.isArray(user?.permissions) ? user.permissions.filter(item => typeof item === "string") : [],
});
export const parseLoginResponse = (payload) => {
  const token = typeof payload?.token === "string" ? payload.token.trim() : "";
  if (!token) throw new AuthError(AUTH_ERROR_CODES.badResponse, "Ответ сервера без токена");
  return { token, expiresAt: typeof payload.expiresAt === "string" ? payload.expiresAt : null, user: parseAccount(payload.user) };
};

const passthroughCodes = new Set([
  "account_exists", AUTH_ERROR_CODES.emailNotVerified, AUTH_ERROR_CODES.invalidToken, AUTH_ERROR_CODES.tooManyRequests,
  "password_reset_unavailable",
]);
export const errorFromResponse = (response, payload) => {
  const details = { retryAfter: Number(payload?.retryAfter) || null, errors: payload?.errors && typeof payload.errors === "object" ? payload.errors : null };
  if (passthroughCodes.has(payload?.code) || response.status === 429) {
    return new AuthError(response.status === 429 ? AUTH_ERROR_CODES.tooManyRequests : payload.code, "", response.status, details);
  }
  if (response.status === 401 || response.status === 403) return new AuthError(AUTH_ERROR_CODES.invalidCredentials, "", response.status, details);
  if (response.status >= 500) return new AuthError(AUTH_ERROR_CODES.unavailable, "", response.status, details);
  return new AuthError(AUTH_ERROR_CODES.badRequest, "", response.status, details);
};

const postAuth = async (url, body, { fetchImpl = globalThis.fetch, timeoutMs = LOGIN_TIMEOUT_MS } = {}) => {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  let response, payload;
  try {
    response = await fetchImpl(url, { method: "POST", headers: { "Content-Type": "application/json", Accept: "application/json" }, body: JSON.stringify(body), signal: controller.signal });
    payload = await readJsonResponse(response);
    if (controller.signal.aborted) throw controller.signal.reason;
  } catch (error) { throw new AuthError(AUTH_ERROR_CODES.unavailable, error?.message); }
  finally { clearTimeout(timer); }
  if (response.ok) {
    if (!payload || typeof payload !== "object" || Array.isArray(payload)) throw new AuthError(AUTH_ERROR_CODES.badResponse);
    return payload;
  }
  throw errorFromResponse(response, payload);
};

export async function login(credentials, options = {}) {
  const { url = AUTH_LOGIN_URL, mock = AUTH_MOCK, mockDelayMs = 600 } = options;
  const body = { identifier: normalizeIdentifier(credentials?.identifier), password: String(credentials?.password || "") };
  if (mock) {
    await new Promise(resolve => setTimeout(resolve, mockDelayMs));
    if (body.identifier === MOCK_OFFLINE_LOGIN) throw new AuthError(AUTH_ERROR_CODES.unavailable);
    if ((body.identifier !== MOCK_CREDENTIALS.email && body.identifier !== "admin") || body.password !== MOCK_CREDENTIALS.password) throw new AuthError(AUTH_ERROR_CODES.invalidCredentials);
    return { token: `mock-token-${Date.now()}`, expiresAt: null, user: { login: body.identifier, name: "", role: "", permissions: [] } };
  }
  return parseLoginResponse(await postAuth(url, body, options));
}

export const authBase = () => AUTH_LOGIN_URL.replace(/\/login\/?$/, "");
export const register = (data, options = {}) => postAuth(options.url || `${authBase()}/register`, { email: normalizeEmail(data.email), displayName: data.displayName.trim(), password: data.password }, options);
export const requestPasswordReset = (email, options = {}) => postAuth(options.url || `${authBase()}/forgot-password`, { email: normalizeEmail(email) }, options);
export async function passwordRecoveryAvailable(signal) {
  const response = await fetch(`${authBase()}/password-recovery`, { signal });
  return response.ok && (await readJsonResponse(response))?.available === true;
}
export const resetPassword = (token, password, options = {}) => postAuth(options.url || `${authBase()}/reset-password`, { token, password }, options);
export const verifyEmail = (token, options = {}) => postAuth(options.url || `${authBase()}/verify-email`, { token }, options);
export const resendVerification = (email, options = {}) => postAuth(options.url || `${authBase()}/resend-verification`, { email: normalizeEmail(email) }, options);

// Подтверждает у сервера, что сохранённая сессия ещё действует.
export async function fetchMe() {
  let response;
  try { response = await authFetch(`${authBase()}/me`, { headers: { Accept: "application/json" } }); }
  catch (error) { throw new AuthError(AUTH_ERROR_CODES.unavailable, error?.message); }
  const payload = await readJsonResponse(response);
  if (!response.ok) throw errorFromResponse(response, payload);
  if (payload?.activeGroupId !== undefined) setActiveGroup(payload.activeGroupId);
  return parseAccount(payload);
}
