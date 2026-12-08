import { authHeaders, expireSession, getSession } from "./authSession";

// Adds the session token and ends the local session when the server rejects it.
export async function authFetch(url, options = {}) {
  const session = getSession();
  const response = await fetch(url, { ...options, headers: { ...(options.headers || {}), ...authHeaders(session) } });
  if (response.status === 401 && session) expireSession();
  return response;
}

export async function readJsonResponse(response) {
  try { return await response.json(); } catch { return null; }
}
