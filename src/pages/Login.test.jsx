// @vitest-environment jsdom
import React, { act } from "react";
import { createRoot } from "react-dom/client";
import { MemoryRouter, Route, Routes } from "react-router-dom";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import Login from "./Login";
import RequireAuth from "../components/auth/RequireAuth";
import { AUTH_ERROR_CODES, AuthError } from "../lib/auth/authApi";
import { clearSession, enterDemo, getSession, saveSession } from "../lib/auth/authSession";

const setInput = (input, value) => {
  const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value").set;
  setter.call(input, value);
  input.dispatchEvent(new Event("input", { bubbles: true }));
};

const deferred = () => {
  let resolve;
  let reject;
  const promise = new Promise((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
};

describe("Login", () => {
  let container;
  let root;

  const confirmed = async () => ({ login: "operator", role: "user", permissions: [] });
  const render = async (loginRequest, { initialEntries = ["/login"], required = true, checkSession = confirmed, mock = true } = {}) => {
    await act(async () => root.render(
      <MemoryRouter initialEntries={initialEntries}>
        <Routes>
          <Route path="/login" element={<Login loginRequest={loginRequest} mock={false} />} />
          <Route path="/dashboard" element={<RequireAuth required={required} mock={mock} checkSession={checkSession}><div>Планировщик</div></RequireAuth>} />
        </Routes>
      </MemoryRouter>
    ));
  };
  const field = (name) => container.querySelector(`input[name="${name}"]`);
  const button = () => container.querySelector('button[type="submit"]');
  const alertText = () => container.querySelector('[role="alert"]')?.textContent;
  const fill = async (login, password) => act(async () => {
    setInput(field("identifier"), login);
    setInput(field("password"), password);
  });
  const submit = async () => act(async () => button().click());

  beforeEach(() => {
    globalThis.IS_REACT_ACT_ENVIRONMENT = true;
    clearSession();
    container = document.createElement("div");
    document.body.append(container);
    root = createRoot(container);
  });

  afterEach(async () => {
    await act(async () => root.unmount());
    container.remove();
    clearSession();
  });

  it("shows login and password fields with the sign-in button", async () => {
    await render(vi.fn());
    expect(container.querySelector('label[for="auth-identifier"]').textContent).toBe("Почта или логин");
    expect(container.querySelector('label[for="auth-password"]').textContent).toBe("Пароль");
    expect(field("password").type).toBe("password");
    expect(button().textContent).toBe("Войти");
    expect(alertText()).toBeUndefined();
  });

  it("validates email and password before calling the server", async () => {
    const loginRequest = vi.fn();
    await render(loginRequest);
    await submit();
    expect(field("identifier").getAttribute("aria-invalid")).toBe("true");
    expect(field("password").getAttribute("aria-invalid")).toBe("true");
    await fill("bad email", "secret");
    await submit();
    expect(field("identifier").getAttribute("aria-invalid")).toBe("true");
    expect(loginRequest).not.toHaveBeenCalled();
  });

  it("locks the button while the request runs and opens the dashboard on success", async () => {
    const pending = deferred();
    const loginRequest = vi.fn(() => pending.promise);
    await render(loginRequest, { initialEntries: ["/dashboard"] });
    expect(field("identifier")).not.toBeNull();
    await fill(" operator@example.com ", "secret");
    await submit();
    expect(loginRequest).toHaveBeenCalledWith({ identifier: "operator@example.com", password: "secret" });
    expect(button().disabled).toBe(true);
    expect(button().textContent).toBe("Подождите…");
    expect(container.querySelector("form").getAttribute("aria-busy")).toBe("true");
    await submit();
    expect(loginRequest).toHaveBeenCalledTimes(1);
    await act(async () => pending.resolve({ token: "abc", expiresAt: null, user: { login: "operator@example.com" } }));
    expect(container.textContent).toBe("Планировщик");
    expect(getSession()).toMatchObject({ token: "abc", login: "operator@example.com" });
  });

  it("explains wrong credentials and clears the password", async () => {
    const loginRequest = vi.fn().mockRejectedValue(new AuthError(AUTH_ERROR_CODES.invalidCredentials, "", 401));
    await render(loginRequest);
    await fill("operator@example.com", "wrong");
    await submit();
    expect(alertText()).toBe("Неверная почта, логин или пароль.");
    expect(field("password").value).toBe("");
    expect(field("identifier").value).toBe("operator@example.com");
    expect(button().disabled).toBe(false);
    expect(getSession()).toBeNull();
  });

  it("explains that the server is unavailable", async () => {
    const loginRequest = vi.fn().mockRejectedValue(new AuthError(AUTH_ERROR_CODES.unavailable));
    await render(loginRequest);
    await fill("operator@example.com", "secret");
    await submit();
    expect(alertText()).toBe("Сервис авторизации сейчас недоступен. Попробуйте позже.");
    expect(field("password").value).toBe("secret");
    expect(button().textContent).toBe("Войти");
  });

  it("requires an explicit demo choice and accepts an authenticated session", async () => {
    await render(vi.fn(), { initialEntries: ["/dashboard"], required: false });
    expect(field("identifier")).not.toBeNull();
    await act(async () => root.unmount());
    root = createRoot(container);
    enterDemo();
    await render(vi.fn(), { initialEntries: ["/dashboard"], required: false });
    expect(container.textContent).toBe("Планировщик");
    await act(async () => root.unmount());
    root = createRoot(container);
    saveSession({ token: "abc", user: { login: "operator@example.com" } });
    await render(vi.fn(), { initialEntries: ["/dashboard"], required: true });
    expect(container.textContent).toBe("Планировщик");
  });
  it("confirms the email from the link and removes the token from the address", async () => {
    const verifyEmail = vi.fn().mockResolvedValue({ ok: true });
    await act(async () => root.render(
      <MemoryRouter initialEntries={["/login?verify=" + "v".repeat(43)]}>
        <Routes><Route path="/login" element={<Login loginRequest={vi.fn()} verifyEmail={verifyEmail} mock={false} />} /></Routes>
      </MemoryRouter>
    ));
    expect(verifyEmail).toHaveBeenCalledWith("v".repeat(43));
    expect(container.querySelector('[role="status"]').textContent).toBe("Почта подтверждена. Теперь можно войти.");
  });

  it("consumes the single-use verify token once even when StrictMode remounts the page", async () => {
    const verifyEmail = vi.fn()
      .mockResolvedValueOnce({ ok: true })
      .mockRejectedValue(new AuthError(AUTH_ERROR_CODES.invalidToken, "", 400));
    await act(async () => root.render(
      <React.StrictMode>
        <MemoryRouter initialEntries={["/login?verify=" + "s".repeat(43)]}>
          <Routes><Route path="/login" element={<Login loginRequest={vi.fn()} verifyEmail={verifyEmail} mock={false} />} /></Routes>
        </MemoryRouter>
      </React.StrictMode>
    ));
    expect(verifyEmail).toHaveBeenCalledTimes(1);
    expect(container.querySelector('[role="status"]').textContent).toBe("Почта подтверждена. Теперь можно войти.");
  });

  it("offers a new confirmation email when the account is not verified", async () => {
    const loginRequest = vi.fn().mockRejectedValue(new AuthError(AUTH_ERROR_CODES.emailNotVerified, "", 403));
    await render(loginRequest);
    await fill("operator", "secret-pass");
    await submit();
    expect(alertText()).toContain("Почта ещё не подтверждена");
    const resend = [...container.querySelectorAll("button")].find(item => item.textContent === "Отправить письмо ещё раз");
    await act(async () => resend.click());
    expect(container.querySelector("h1").textContent).toBe("Подтверждение почты");
    expect(field("email")).not.toBeNull();
  });

  it("explains rate limiting with the waiting time", async () => {
    const loginRequest = vi.fn().mockRejectedValue(new AuthError(AUTH_ERROR_CODES.tooManyRequests, "", 429, { retryAfter: 600 }));
    await render(loginRequest);
    await fill("operator", "secret-pass");
    await submit();
    expect(alertText()).toBe("Слишком много попыток. Попробуйте через 10 мин.");
  });

  it("returns to sign-in when the server rejects a stored session", async () => {
    saveSession({ token: "revoked", user: { login: "operator" } });
    const checkSession = vi.fn().mockRejectedValue(new AuthError(AUTH_ERROR_CODES.invalidCredentials, "", 401));
    await render(vi.fn(), { initialEntries: ["/dashboard"], checkSession });
    expect(checkSession).toHaveBeenCalledOnce();
    expect(field("identifier")).not.toBeNull();
    expect(getSession()).toBeNull();
  });

  it("ignores offline mock tokens when the real server is used", async () => {
    saveSession({ token: "mock-token-1", user: { login: "admin" } });
    await render(vi.fn(), { initialEntries: ["/dashboard"], mock: false });
    expect(field("identifier")).not.toBeNull();
  });
});
