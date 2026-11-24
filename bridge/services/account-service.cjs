const { createHash, randomBytes, scrypt, timingSafeEqual } = require("node:crypto");
const { promisify } = require("node:util");
const { serviceError } = require("../protocol/service-contract.cjs");

const deriveKey = promisify(scrypt);
const sessionDurationMs = 24 * 60 * 60 * 1000;
const tokenHash = token => createHash("sha256").update(token).digest();
const invalidCredentials = () => serviceError(401, "invalid_credentials", "Invalid credentials.");

async function passwordHash(password) {
  const salt = randomBytes(16).toString("hex");
  const key = await deriveKey(password, salt, 64);
  return `scrypt:${salt}:${key.toString("hex")}`;
}

async function matchesPassword(password, hash) {
  const stored = /^scrypt:([a-f0-9]{32}):([a-f0-9]{128})$/.exec(hash || "");
  const key = await deriveKey(password, stored?.[1] || "0".repeat(32), 64);
  return Boolean(stored && timingSafeEqual(key, Buffer.from(stored[2], "hex")));
}

function createAccountService(pool) {
  async function register({ displayName, email, password }) {
    const { rowCount } = await pool.query(
      `INSERT INTO users (username, email, password_hash, role_id)
       VALUES ($1, $2, $3, (SELECT id FROM roles WHERE code = 'user'))
       ON CONFLICT DO NOTHING`,
      [displayName, email, await passwordHash(password)],
    );
    if (!rowCount) throw serviceError(409, "account_exists", "Username or email is already in use.");
  }

  async function login({ identifier, password }) {
    const { rows: [user] } = await pool.query(
      `SELECT id, username, password_hash, is_active FROM users
       WHERE lower(username) = lower($1) OR lower(email) = lower($1)`,
      [identifier],
    );
    if (!await matchesPassword(password, user?.password_hash) || !user?.is_active) throw invalidCredentials();

    const token = randomBytes(32).toString("base64url");
    const expiresAt = new Date(Date.now() + sessionDurationMs);
    await pool.query("DELETE FROM auth_sessions WHERE expires_at <= now()");
    await pool.query("INSERT INTO auth_sessions (token_hash, user_id, expires_at) VALUES ($1, $2, $3)",
      [tokenHash(token), user.id, expiresAt]);
    return { token, expiresAt, user: { login: user.username } };
  }

  async function authenticate(database, token) {
    if (!/^[A-Za-z0-9_-]{43}$/.test(token || "")) throw invalidCredentials();
    const { rows: [user] } = await database.query(
      `SELECT users.id, users.username, users.group_id
       FROM auth_sessions JOIN users ON users.id = auth_sessions.user_id
       WHERE token_hash = $1 AND expires_at > now() AND users.is_active`,
      [tokenHash(token)],
    );
    if (!user) throw invalidCredentials();
    return user;
  }

  async function logout(token) {
    if (/^[A-Za-z0-9_-]{43}$/.test(token || "")) {
      await pool.query("DELETE FROM auth_sessions WHERE token_hash = $1", [tokenHash(token)]);
    }
  }

  return { register, login, authenticate, logout };
}

module.exports = { createAccountService };
