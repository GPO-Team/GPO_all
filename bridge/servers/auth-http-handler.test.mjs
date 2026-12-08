import { describe, expect, it, vi } from "vitest";
import { createServer } from "node:http";
import authHandlerModule from "./auth-http-handler.cjs";
const { createAuthHttpHandler } = authHandlerModule;

describe("auth API before storage and email are connected", () => {
  it("validates input on the server and reports services unavailable without pretending success", async () => {
    const server = createServer(createAuthHttpHandler());
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    const base = `http://127.0.0.1:${server.address().port}/api/auth`;
    const post = (path, body) => fetch(`${base}/${path}`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
    try {
      const invalid = await post("register", { email: "bad", displayName: "x", password: "short" });
      expect(invalid.status).toBe(400);
      expect(await invalid.json()).toMatchObject({ code: "invalid_input", errors: { email: expect.any(String), displayName: expect.any(String), password: expect.any(String) } });
      const valid = { email: "test@example.com", displayName: "Robot_operator", password: "a long passphrase" };
      expect((await post("register", valid)).status).toBe(503);
      expect((await post("register", { ...valid, email: "user@пример.рф" })).status).toBe(503);
      expect((await post("register", { ...valid, email: "user@example.123" })).status).toBe(400);
      expect((await post("register", { ...valid, email: "user@1.1.1.1" })).status).toBe(400);
      expect((await post("register", { ...valid, displayName: "---" })).status).toBe(400);
      expect((await post("login", { identifier: valid.email, password: valid.password })).status).toBe(503);
      expect((await post("login", { identifier: "Ivan_42", password: "password" })).status).toBe(503);
      expect((await post("login", { identifier: "bad name", password: "password" })).status).toBe(400);
      expect((await post("forgot-password", { email: valid.email })).status).toBe(503);
      expect((await post("reset-password", { token: "bad", password: valid.password })).status).toBe(400);
      expect((await post("reset-password", { token: "x".repeat(43), password: valid.password })).status).toBe(503);
    } finally { await new Promise(resolve => server.close(resolve)); }
  });
});

describe("auth API rate limits and error logging", () => {
  const startHandler = async options => {
    const server = createServer(createAuthHttpHandler(options));
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    return { server, base: `http://127.0.0.1:${server.address().port}/api/auth` };
  };
  const post = (base, path, body) => fetch(`${base}/${path}`, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });

  it("limits failed sign-ins per account and auth requests per address", async () => {
    const accounts = { login: vi.fn(async ({ identifier }, beforePasswordCheck) => {
      beforePasswordCheck(identifier.toLowerCase() === "other" ? 2 : 1);
      throw Object.assign(new Error("bad"), { statusCode: 401, code: "invalid_credentials" });
    }) };
    const { server, base } = await startHandler({ accounts, limits: { requests: 6, loginFailures: 3 } });
    try {
      for (let attempt = 0; attempt < 3; attempt += 1) expect((await post(base, "login", { identifier: "Victim", password: "guess" })).status).toBe(401);
      const locked = await post(base, "login", { identifier: "victim@example.org", password: "guess" });
      expect(locked.status).toBe(429);
      expect(locked.headers.get("retry-after")).toMatch(/^\d+$/);
      expect(await locked.json()).toMatchObject({ code: "too_many_requests" });
      expect(accounts.login).toHaveBeenCalledTimes(4);
      expect((await post(base, "login", { identifier: "other", password: "guess" })).status).toBe(401);
      expect((await post(base, "login", { identifier: "other", password: "guess" })).status).toBe(401);
      expect((await post(base, "register", { email: "a@example.com", displayName: "abc", password: "x" })).status).toBe(429);
    } finally { await new Promise(resolve => server.close(resolve)); }
  });

  it("logs unexpected storage errors without exposing them", async () => {
    const logger = { error: vi.fn(), warn() {} };
    const accounts = { register: vi.fn(async () => { throw Object.assign(new Error("password authentication failed"), { code: "28P01" }); }) };
    const { server, base } = await startHandler({ accounts, logger });
    try {
      const response = await post(base, "register", { email: "user@example.com", displayName: "Robot_operator", password: "a long passphrase" });
      expect(response.status).toBe(503);
      expect(await response.json()).toEqual({ ok: false, code: "auth_unavailable" });
      expect(logger.error).toHaveBeenCalledWith(expect.stringContaining("28P01"));
    } finally { await new Promise(resolve => server.close(resolve)); }
  });
});
