// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { authHeaders, clearSession, getSession, saveSession, routeSocketProtocols, SESSION_STORAGE_KEY } from "./authSession";
import { groupRequest } from "./groupApi";

describe("authSession", () => {
  afterEach(() => clearSession());

  it("keeps the token in sessionStorage until it is cleared", () => {
    saveSession({ token: "abc", user: { login: "operator" } });
    expect(JSON.parse(sessionStorage.getItem(SESSION_STORAGE_KEY))).toEqual({ token: "abc", expiresAt: null, login: "operator" });
    expect(getSession()).toMatchObject({ token: "abc" });
    expect(authHeaders()).toEqual({ Authorization: "Bearer abc" });
    clearSession();
    expect(getSession()).toBeNull();
    expect(authHeaders()).toEqual({});
  });

  it("drops an expired or corrupted session", () => {
    saveSession({ token: "abc", expiresAt: "2026-01-01T00:00:00Z" });
    expect(getSession(Date.parse("2026-01-02T00:00:00Z"))).toBeNull();
    expect(sessionStorage.getItem(SESSION_STORAGE_KEY)).toBeNull();
    sessionStorage.setItem(SESSION_STORAGE_KEY, "{not json");
    expect(getSession()).toBeNull();
  });

  it("uses the newly selected group for HTTP and WebSocket requests after a reload", async () => {
    saveSession({ token: "abc", user: { login: "operator", activeGroupId: 7 } });
    const request = vi.fn(async () => new Response(JSON.stringify({ groups: [{id:8}], group: {id:8} })));
    vi.stubGlobal("fetch", request);
    try {
      await groupRequest("select", { groupId: 8 });
      expect(request.mock.calls[0][1].headers["X-GPO-Group"]).toBe("7");
      expect(JSON.parse(sessionStorage.getItem(SESSION_STORAGE_KEY)).activeGroupId).toBe(8);
      expect(authHeaders()["X-GPO-Group"]).toBe("8");
      expect(routeSocketProtocols()).toContain("gpo.group.8");
      request.mockResolvedValueOnce(new Response(JSON.stringify({ groups: [], group: null })));
      await groupRequest("select", { groupId: null });
      expect(authHeaders()["X-GPO-Group"]).toBe("shared");
      expect(routeSocketProtocols()).toContain("gpo.group.shared");
    } finally { vi.unstubAllGlobals(); }
  });
});
