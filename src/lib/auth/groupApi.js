import { authBase, AuthError } from "./authApi";
import { authFetch, readJsonResponse } from "./authFetch";
import { authHeaders, clearSession, getSession, hasAccountSession, setActiveGroup } from "./authSession";

async function authJson(url, { method = "GET", body, signal } = {}) {
  let response;
  try {
    response = await authFetch(url, {
      method, signal,
      headers: { Accept: "application/json", ...(body !== undefined ? { "Content-Type": "application/json" } : {}) },
      ...(body !== undefined ? { body: JSON.stringify(body) } : {}),
    });
  } catch (error) {
    if (error?.name === "AbortError") throw error;
    throw new AuthError("unavailable", error?.message);
  }
  const data = await readJsonResponse(response);
  if (!response.ok || !data || typeof data !== "object") throw new AuthError(data?.code || "unavailable", "", response.status);
  return data;
}

export async function groupRequest(action, body = {}, signal) {
  const url = `${authBase()}/group`;
  const profile = await authJson(action ? `${url}/${action}` : url, action ? { method: "POST", body, signal } : { signal });
  if (Array.isArray(profile.groups)) setActiveGroup(profile.group?.id ?? null);
  return profile;
}

const userPageQuery = after => after == null ? "" : `?after=${encodeURIComponent(after)}`;
export const listUsers = (signal, after) => authJson(`${authBase()}/admin/users${userPageQuery(after)}`, { signal });
export const updateUser = (userId, changes, after) => authJson(`${authBase()}/admin/users/${encodeURIComponent(userId)}${userPageQuery(after)}`, { method: "POST", body: changes });
export const logoutEverywhere = () => authJson(`${authBase()}/logout-all`, { method: "POST", body: {} });

export function logout() {
  const session = getSession();
  clearSession();
  if (hasAccountSession(session)) {
    void fetch(`${authBase()}/logout`, {
      method: "POST",
      headers: authHeaders(session),
      keepalive: true,
    }).catch(() => {});
  }
}
