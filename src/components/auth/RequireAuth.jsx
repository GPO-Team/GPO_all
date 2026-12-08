import { useEffect, useReducer } from "react";
import { Navigate, useLocation } from "react-router-dom";
import { AUTH_MOCK, AUTH_REQUIRED } from "../../lib/runtimeConfig";
import { fetchMe } from "../../lib/auth/authApi";
import PageLoading from "../PageLoading";
import { expireSession, getSession, hasAccountSession, hasDemo, SESSION_EXPIRED_EVENT } from "../../lib/auth/authSession";

// Tokens the server has already confirmed during this page load.
const confirmedTokens = new Set();

// Demo access is available only when server authentication is not required.
export default function RequireAuth({ children, required = AUTH_REQUIRED, mock = AUTH_MOCK, checkSession = fetchMe }) {
  const location = useLocation();
  const [, refresh] = useReducer(value => value + 1, 0);
  const session = getSession();
  const token = session?.token;
  const needsCheck = hasAccountSession(session) && !confirmedTokens.has(token);

  useEffect(() => {
    window.addEventListener(SESSION_EXPIRED_EVENT, refresh);
    return () => window.removeEventListener(SESSION_EXPIRED_EVENT, refresh);
  }, []);

  useEffect(() => {
    if (!needsCheck) return undefined;
    let active = true;
    checkSession().then(
      () => { confirmedTokens.add(token); },
      error => {
        if (error?.status === 401) expireSession();
        // The server is unreachable: show the page, its API calls are still authorized by the server.
        else confirmedTokens.add(token);
      },
    ).finally(() => { if (active) refresh(); });
    return () => { active = false; };
  }, [needsCheck, token, checkSession]);

  // Mock tokens are produced by the offline login and are meaningless to a real server.
  const usableSession = session && (mock || hasAccountSession(session));
  if (usableSession) return needsCheck ? <PageLoading label="Проверяем сессию…" /> : children;
  if (!required && hasDemo()) return children;
  return <Navigate to="/login" replace state={{ from: `${location.pathname}${location.search}` }} />;
}
