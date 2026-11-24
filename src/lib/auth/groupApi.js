import { authBase, AuthError } from "./authApi";
import { authHeaders, clearSession, getSession, hasAccountSession } from "./authSession";

export async function groupRequest(action, body = {}, signal) {
  const url = `${authBase()}/group`;
  const headers = { ...authHeaders(), Accept: "application/json" };
  const response = await fetch(action ? `${url}/${action}` : url, {
    signal,
    ...(action ? { method: "POST", body: JSON.stringify(body) } : {}),
    headers: action ? { ...headers, "Content-Type": "application/json" } : headers,
  });
  const data = await response.json();
  if (!response.ok) throw new AuthError(data.code || "unavailable", "", response.status);
  return data;
}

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
