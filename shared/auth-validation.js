const asciiDomain = (domain) => {
  if (!domain || !/^[\p{L}\p{N}.-]+$/u.test(domain)) return null;
  try {
    const hostname = new URL(`http://${domain}`).hostname.toLowerCase();
    const labels = hostname.split(".");
    const tld = labels.at(-1);
    if (labels.length < 2 || !labels.every(label => label.length <= 63 && /^[a-z0-9](?:[a-z0-9-]*[a-z0-9])?$/.test(label))) return null;
    if (!/^(?:[a-z]{2,63}|xn--[a-z0-9-]{2,59})$/.test(tld)) return null;
    return hostname;
  } catch { return null; }
};
export const normalizeEmail = (value) => {
  if (typeof value !== "string") return "";
  const email = value.trim();
  const parts = email.split("@");
  if (parts.length !== 2) return email;
  const domain = asciiDomain(parts[1]);
  return domain ? `${parts[0]}@${domain}` : email;
};
export const validEmail = (value) => {
  const email = normalizeEmail(value);
  if (!email || email.length > 254) return false;
  const parts = email.split("@");
  if (parts.length !== 2) return false;
  const [local, domain] = parts;
  if (!local || local.length > 64 || local.startsWith(".") || local.endsWith(".") || local.includes("..") || !/^[a-z0-9.!#$%&'*+/=?^_\x60{|}~-]+$/i.test(local)) return false;
  return asciiDomain(domain) !== null;
};
export const normalizeIdentifier = (value) => {
  if (typeof value !== "string") return "";
  const trimmed = value.trim();
  return trimmed.includes("@") ? normalizeEmail(trimmed) : trimmed;
};
export const validDisplayName = (value) => typeof value === "string" && /^(?=.*[a-zA-Z0-9])[a-zA-Z0-9_-]{3,64}$/.test(value.trim());
export const validIdentifier = (value) => {
  const identifier = normalizeIdentifier(value);
  return identifier.includes("@") ? validEmail(identifier) : validDisplayName(identifier);
};
const commonPasswords = new Set([
  "12345678", "123456789", "1234567890", "12341234", "11223344", "87654321", "123123123", "11111111", "00000000",
  "password", "password1", "password123", "passw0rd", "qwerty123", "qwertyui", "qwerty12", "1q2w3e4r", "q1w2e3r4",
  "1qaz2wsx", "qazwsxed", "123qweasd", "asdfghjk", "zxcvbnm1", "abcd1234", "admin123", "iloveyou", "letmein1",
  "welcome1", "йцукенгш", "пароль123",
]);
const tokenPattern = /^[A-Za-z0-9_-]{43}$/;
export const validToken = (value) => typeof value === "string" && tokenPattern.test(value);
// Returns an error message or "" when the password is acceptable.
export const passwordProblem = (value, { displayName = "", email = "" } = {}) => {
  if (typeof value !== "string" || [...value].length < 8) return "Пароль должен содержать не менее 8 символов.";
  if (new TextEncoder().encode(value).length > 1024) return "Пароль должен быть не длиннее 1024 байт.";
  if (!/\S/u.test(value) || /^(.)\1*$/su.test(value)) return "Пароль не может состоять из пробелов или одного повторяющегося символа.";
  const lower = value.toLowerCase();
  if (commonPasswords.has(lower)) return "Этот пароль слишком распространён, выберите другой.";
  const personal = [displayName, email, email.split("@")[0]]
    .map(item => (typeof item === "string" ? item.trim().toLowerCase() : ""))
    .filter(item => item.length >= 3);
  if (personal.includes(lower)) return "Пароль не должен совпадать с логином или почтой.";
  return "";
};
export const validPassword = (value, context) => passwordProblem(value, context) === "";
export const validateAuth = (kind, body) => {
  if (!body || typeof body !== "object" || Array.isArray(body)) return { form: "Некорректные данные." };
  const errors = {};
  if (kind === "login" && !validIdentifier(body.identifier)) errors.identifier = "Введите почту или логин: от 3 до 64 латинских букв и цифр, можно использовать _ и -";
  if ((kind === "register" || kind === "forgot" || kind === "resend") && !validEmail(body.email)) errors.email = "Введите корректную электронную почту.";
  if (kind === "register" && !validDisplayName(body.displayName)) errors.displayName = "Логин: от 3 до 64 латинских букв и цифр, можно использовать _ и -";
  if (kind === "login" && (typeof body.password !== "string" || !body.password || new TextEncoder().encode(body.password).length > 1024)) errors.password = "Введите пароль.";
  if (kind === "register" || kind === "reset") {
    const context = kind === "register" ? { displayName: body.displayName, email: normalizeEmail(body.email) } : {};
    const problem = passwordProblem(body.password, context);
    if (problem) errors.password = problem;
  }
  if (kind === "reset" && !validToken(body.token)) errors.token = "Ссылка восстановления недействительна.";
  if (kind === "verify" && !validToken(body.token)) errors.token = "Ссылка подтверждения недействительна.";
  return errors;
};
