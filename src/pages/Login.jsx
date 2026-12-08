import { useEffect, useState } from "react";
import { useNavigate, useLocation } from "react-router-dom";
import ThemeToggle from "../components/ThemeToggle";
import LoginForm from "../components/auth/LoginForm";
import ManipulatorIllustration from "../components/auth/ManipulatorIllustration";
import { AUTH_ERROR_CODES, login as requestLogin, MOCK_CREDENTIALS, verifyEmail as requestEmailVerification } from "../lib/auth/authApi";
import { saveSession, enterDemo } from "../lib/auth/authSession";
import { AUTH_MOCK, AUTH_REQUIRED } from "../lib/runtimeConfig";

// Verify tokens are single-use: a remount (e.g. StrictMode) must reuse the first request, not consume the token again.
const verifyRequests = new Map();
const verifyOnce = (verifyEmail, token) => {
  if (!verifyRequests.has(token)) verifyRequests.set(token, verifyEmail(token));
  return verifyRequests.get(token);
};

const safeRedirect = (from, fallback = "/dashboard") => (typeof from === "string" && from.startsWith("/") && !from.startsWith("//") && from !== "/login" ? from : fallback);

export default function Login({ loginRequest = requestLogin, verifyEmail = requestEmailVerification, mock = AUTH_MOCK }) {
  const navigate = useNavigate();
  const location = useLocation();
  const [resetToken] = useState(() => new URLSearchParams(location.search).get("token") || "");
  const [verifyToken] = useState(() => new URLSearchParams(location.search).get("verify") || "");
  const [notice, setNotice] = useState(verifyToken ? "Подтверждаем почту…" : "");

  // Tokens must not stay in the address bar or browser history.
  useEffect(() => {
    const params = new URLSearchParams(location.search);
    if (params.has("token") || params.has("verify")) navigate("/login", { replace: true });
  }, [location.search, navigate]);

  useEffect(() => {
    if (!verifyToken) return undefined;
    let active = true;
    verifyOnce(verifyEmail, verifyToken).then(
      () => { if (active) setNotice("Почта подтверждена. Теперь можно войти."); },
      error => {
        if (!active) return;
        setNotice(error?.code === AUTH_ERROR_CODES.invalidToken || error?.code === AUTH_ERROR_CODES.badRequest
          ? "Ссылка подтверждения недействительна или устарела. Войдите, чтобы запросить новое письмо."
          : "Не удалось подтвердить почту: сервис недоступен. Откройте ссылку позже.");
      },
    );
    return () => { active = false; };
  }, [verifyToken, verifyEmail]);

  const handleSubmit = async (credentials) => {
    const result = await loginRequest(credentials);
    saveSession(result);
    navigate(safeRedirect(location.state?.from, mock ? "/dashboard" : "/account"), { replace: true });
  };

  const hint = mock
    ? `Тестовый режим без сервера. Логин: ${MOCK_CREDENTIALS.email}, пароль: ${MOCK_CREDENTIALS.password}.`
    : null;

  return (
    <div className="login-page flex min-h-screen w-full items-center justify-center px-4 text-stone-900">
      <div className="login-top"><ThemeToggle /></div>
      <div className="login-layout">
      <div className="login-form-column">
        <LoginForm onSubmit={handleSubmit} hint={hint} notice={notice} resetToken={resetToken} onDemo={!AUTH_REQUIRED ? () => { enterDemo(); navigate(safeRedirect(location.state?.from), { replace: true }); } : null} />
      </div>
      <div className="login-visual"><ManipulatorIllustration /></div>
      </div>
    </div>
  );
}
