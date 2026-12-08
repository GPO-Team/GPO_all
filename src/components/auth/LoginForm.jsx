import { useEffect, useState } from "react";
import { Eye } from "lucide-react";
import { normalizeIdentifier, validateAuth } from "../../../shared/auth-validation";
import { AUTH_ERROR_CODES, passwordRecoveryAvailable, register, requestPasswordReset, resendVerification, resetPassword } from "../../lib/auth/authApi";

const cardCls = "rounded-2xl bg-white/95 backdrop-blur border border-stone-200 p-6";
const inputCls = "w-full rounded-xl border border-stone-300 bg-white px-3 py-2 text-sm text-stone-900 focus:border-sky-400 focus:outline-none focus:ring-2 focus:ring-sky-100 disabled:bg-stone-50 aria-[invalid=true]:border-rose-300";
const titles = { login: "Вход", register: "Регистрация", forgot: "Восстановление пароля", reset: "Новый пароль", resend: "Подтверждение почты" };
const submitLabels = { login: "Войти", register: "Зарегистрироваться", forgot: "Отправить сообщение", reset: "Сохранить пароль", resend: "Отправить письмо" };

const waitText = (seconds) => {
  const minutes = Math.ceil((Number(seconds) || 60) / 60);
  return `Слишком много попыток. Попробуйте через ${minutes} мин.`;
};
const errorText = (error) => {
  switch (error?.code) {
    case "account_exists": return "Аккаунт с такой почтой или логином уже существует.";
    case "password_reset_unavailable": return "Восстановление пароля пока недоступно.";
    case AUTH_ERROR_CODES.invalidCredentials: return "Неверная почта, логин или пароль.";
    case AUTH_ERROR_CODES.emailNotVerified: return "Почта ещё не подтверждена. Откройте ссылку из письма или запросите новое письмо.";
    case AUTH_ERROR_CODES.tooManyRequests: return waitText(error.retryAfter);
    case AUTH_ERROR_CODES.invalidToken: return "Ссылка недействительна или устарела. Запросите новую.";
    case AUTH_ERROR_CODES.badRequest: return "Запрос отклонён. Проверьте данные.";
    default: return "Сервис авторизации сейчас недоступен. Попробуйте позже.";
  }
};

const defaultApi = { register, passwordRecoveryAvailable, requestPasswordReset, resetPassword, resendVerification };

export default function LoginForm({ onSubmit, hint = null, onDemo = null, resetToken = "", notice = "", api = defaultApi }) {
  const [mode, setMode] = useState(resetToken ? "reset" : "login");
  const [token] = useState(resetToken);
  const [identifier, setIdentifier] = useState("");
  const [email, setEmail] = useState("");
  const [displayName, setDisplayName] = useState("");
  const [visiblePassword, setVisiblePassword] = useState(null);
  const [password, setPassword] = useState("");
  const [confirmPassword, setConfirmPassword] = useState("");
  const [loading, setLoading] = useState(false);
  const [errors, setErrors] = useState({});
  const [message, setMessage] = useState("");
  const [unverified, setUnverified] = useState(false);
  const [recoveryAvailable, setRecoveryAvailable] = useState(null);

  useEffect(() => {
    if (mode !== "forgot") return;
    const controller = new AbortController();
    api.passwordRecoveryAvailable(controller.signal).then(
      available => { if (!controller.signal.aborted) setRecoveryAvailable(available); },
      () => { if (!controller.signal.aborted) setRecoveryAvailable(false); },
    );
    return () => controller.abort();
  }, [api, mode]);

  const changeMode = (next) => { setMode(next); setPassword(""); setConfirmPassword(""); setVisiblePassword(null); setErrors({}); setMessage(""); setUnverified(false); setRecoveryAvailable(null); };
  const handleSubmit = async (event) => {
    event.preventDefault();
    if (loading || (mode === "forgot" && !recoveryAvailable)) return;
    const input = { identifier, email, displayName, password, token };
    const invalid = validateAuth(mode, input);
    if ((mode === "register" || mode === "reset") && password !== confirmPassword) invalid.confirmPassword = "Пароли не совпадают.";
    if (Object.keys(invalid).length) { setErrors(invalid); setMessage(""); return; }
    setErrors({}); setMessage(""); setUnverified(false); setLoading(true);
    try {
      if (mode === "login") await onSubmit({ identifier: normalizeIdentifier(identifier), password });
      else if (mode === "register") {
        const registration = await api.register(input);
        changeMode("login");
        setIdentifier(displayName.trim());
        setMessage(registration?.emailVerificationRequired === false
          ? "Аккаунт создан. Теперь можно войти."
          : "Аккаунт создан. Мы отправили на почту ссылку для подтверждения. Откройте её, затем войдите.");
      }
      else if (mode === "forgot") { await api.requestPasswordReset(email); setMessage("Если аккаунт с такой почтой существует, инструкция придёт на почту."); }
      else if (mode === "resend") { await api.resendVerification(email); setMessage("Если почта ещё не подтверждена, мы отправили новое письмо."); }
      else { await api.resetPassword(token, password); setPassword(""); setConfirmPassword(""); setMessage("Пароль изменён. Теперь можно войти."); }
    } catch (error) {
      const serverErrors = error?.errors && typeof error.errors === "object" ? error.errors : {};
      setErrors({ ...serverErrors, form: errorText(error) });
      if (mode === "login" && error?.code === AUTH_ERROR_CODES.emailNotVerified) setUnverified(true);
      if (error?.code === AUTH_ERROR_CODES.invalidCredentials) setPassword("");
    } finally { setLoading(false); }
  };
  const field = (name, label, value, setValue, type, autoComplete) => <div>
    <label className="mt-3 block text-xs font-semibold text-stone-600" htmlFor={`auth-${name}`}>{label}</label>
    <div className={type === "password" ? "auth-password-wrap" : undefined}>
    <input id={`auth-${name}`} name={name} type={type === "password" && visiblePassword === name ? "text" : type} autoComplete={autoComplete} value={value} onChange={event => setValue(event.target.value)} disabled={loading} aria-invalid={errors[name] ? "true" : undefined} aria-describedby={errors[name] ? `error-${name}` : undefined} className={`${inputCls} mt-1`} />
    {type === "password" && <button type="button" className="auth-password-reveal"
      aria-label={`${visiblePassword === name ? "Скрыть" : "Показать"} ${name === "confirmPassword" ? "повтор пароля" : "пароль"}`}
      aria-pressed={visiblePassword === name} aria-controls={`auth-${name}`}
      onClick={() => setVisiblePassword(value => value === name ? null : name)}><Eye size={17} aria-hidden="true" /></button>}
    </div>
    {errors[name] && <p id={`error-${name}`} className="auth-field-error">{errors[name]}</p>}
  </div>;
  const canSubmit = mode !== "forgot" || recoveryAvailable === true;
  const recoveryNotice = recoveryAvailable === null ? "Проверяем доступность восстановления…" : "Восстановление пароля пока недоступно.";
  const status = message || (mode === "login" ? notice : !canSubmit ? recoveryNotice : "");
  return <form className={`${cardCls} login-card`} onSubmit={handleSubmit} noValidate aria-busy={loading || undefined}>
    <div className="auth-tabs" aria-label="Авторизация">
      <button type="button" className={mode === "login" ? "auth-tab-active" : ""} aria-pressed={mode === "login"} onClick={() => changeMode("login")}>Вход</button>
      <button type="button" className={mode === "register" ? "auth-tab-active" : ""} aria-pressed={mode === "register"} onClick={() => changeMode("register")}>Регистрация</button>
    </div>
    <h1 className="text-xl font-semibold text-stone-900">{titles[mode]}</h1>
    {mode === "login" && field("identifier", "Почта или логин", identifier, setIdentifier, "text", "username")}
    {(mode === "register" || (mode === "forgot" && canSubmit) || mode === "resend") && field("email", "Электронная почта", email, setEmail, "email", "email")}
    {mode === "register" && field("displayName", "Логин для входа и отображения", displayName, setDisplayName, "text", "nickname")}
    {mode !== "forgot" && mode !== "resend" && field("password", "Пароль", password, setPassword, "password", mode === "login" ? "current-password" : "new-password")}
    {(mode === "register" || mode === "reset") && field("confirmPassword", "Повторите пароль", confirmPassword, setConfirmPassword, "password", "new-password")}
    {mode === "register" && <p className="mt-2 text-xs text-stone-500">Пароль: не менее 8 символов, не совпадает с логином или почтой и не из списка самых частых.</p>}
    {mode === "login" && <button type="button" className="auth-link" onClick={() => changeMode("forgot")}>Забыли пароль?</button>}
    {errors.form && <div role="alert" className="mt-3 rounded-xl border border-rose-200 bg-rose-50 px-3 py-2 text-xs text-rose-700">{errors.form}</div>}
    {unverified && <button type="button" className="auth-link" onClick={() => changeMode("resend")}>Отправить письмо ещё раз</button>}
    {errors.token && <div role="alert" className="auth-field-error">{errors.token}</div>}
    {status && <p role="status" className="auth-notice">{status}</p>}
    {canSubmit && <button type="submit" disabled={loading} className="mt-5 w-full rounded-xl bg-slate-900 px-3 py-2 text-sm font-semibold text-white shadow-sm transition hover:bg-slate-950 disabled:cursor-wait disabled:opacity-60">{loading ? "Подождите…" : submitLabels[mode]}</button>}
    {(mode === "forgot" || mode === "reset" || mode === "resend") && <button type="button" className="auth-link" onClick={() => changeMode("login")}>Вернуться ко входу</button>}
    {hint && mode === "login" && <p className="mt-3 text-xs text-stone-500">{hint}</p>}
    {onDemo && <div className="login-demo"><button type="button" onClick={onDemo}>Открыть проект в тестовом режиме</button></div>}
  </form>;
}
