const { createHash, randomBytes, scrypt, timingSafeEqual } = require("node:crypto");
const { promisify } = require("node:util");
const { serviceError } = require("../protocol/service-contract.cjs");

const deriveKey = promisify(scrypt);
const sessionDurationMs = 24 * 60 * 60 * 1000;
const maxSessionsPerUser = 10;
const tokenLifetimeMs = { verify_email: 24 * 60 * 60 * 1000, reset_password: 60 * 60 * 1000 };
const tokenPattern = /^[A-Za-z0-9_-]{43}$/;
const requiredMigration = "004-multiple-groups";
const tokenHash = token => createHash("sha256").update(token).digest();
const newToken = () => randomBytes(32).toString("base64url");
const invalidCredentials = () => serviceError(401, "invalid_credentials", "Invalid credentials.");
const invalidToken = () => serviceError(400, "invalid_token", "The link is invalid or expired.");

// scrypt needs ~16 MiB per call; cap parallel derivations so request floods cannot exhaust memory.
function createConcurrencyLimit(maxActive, maxQueued) {
  let active = 0;
  const queue = [];
  return async task => {
    if (active < maxActive) active += 1;
    else {
      if (queue.length >= maxQueued) throw serviceError(503, "auth_busy", "Too many concurrent sign-in requests.");
      await new Promise(resolve => queue.push(resolve));
    }
    try { return await task(); }
    finally {
      const next = queue.shift();
      if (next) next();
      else active -= 1;
    }
  };
}

const userColumns = `users.id, users.username, users.email, users.group_id, users.group_role, roles.code AS role,
  COALESCE(array_agg(permissions.code ORDER BY permissions.code)
    FILTER (WHERE permissions.code IS NOT NULL), '{}') AS permissions`;
const userJoins = `JOIN roles ON roles.id = users.role_id
  LEFT JOIN role_permissions ON role_permissions.role_id = roles.id
  LEFT JOIN permissions ON permissions.id = role_permissions.permission_id`;

function createAccountService(pool, { mailer, logger = console, hashConcurrency = 4, requireEmailVerification = true } = {}) {
  const hashSlot = createConcurrencyLimit(hashConcurrency, 64);

  async function passwordHash(password) {
    const salt = randomBytes(16).toString("hex");
    const key = await hashSlot(() => deriveKey(password, salt, 64));
    return `scrypt:${salt}:${key.toString("hex")}`;
  }

  async function matchesPassword(password, hash) {
    const stored = /^scrypt:([a-f0-9]{32}):([a-f0-9]{128})$/.exec(hash || "");
    // Derive a key even for unknown users so response time does not reveal which accounts exist.
    const key = await hashSlot(() => deriveKey(password, stored?.[1] || "0".repeat(32), 64));
    return Boolean(stored && timingSafeEqual(key, Buffer.from(stored[2], "hex")));
  }

  async function issueToken(userId, purpose) {
    const token = newToken();
    const db = await pool.connect();
    try {
      await db.query("BEGIN");
      await db.query("SELECT pg_advisory_xact_lock(1196445505, $1::integer)", [userId]);
      await db.query("DELETE FROM auth_tokens WHERE user_id = $1 AND (purpose = $2 OR expires_at <= now())", [userId, purpose]);
      await db.query("INSERT INTO auth_tokens (token_hash, user_id, purpose, expires_at) VALUES ($1, $2, $3, $4)",
        [tokenHash(token), userId, purpose, new Date(Date.now() + tokenLifetimeMs[purpose])]);
      await db.query("COMMIT");
      return token;
    } catch (error) {
      await db.query("ROLLBACK").catch(() => {});
      throw error;
    } finally {
      db.release();
    }
  }

  // Mail is sent after the response so its latency does not reveal whether an address is registered.
  function deliver(to, purpose, token) {
    if (!mailer) return;
    Promise.resolve()
      .then(() => mailer.sendTokenLink({ to, purpose, token }))
      .catch(error => logger.error(JSON.stringify({ service: "mail", code: "send_failed", purpose, error: error.message })));
  }

  async function register({ displayName, email, password }) {
    const hash = await passwordHash(password);
    const { rows: [user] } = await pool.query(
      `INSERT INTO users (username, email, password_hash, role_id)
       VALUES ($1, $2, $3, (SELECT id FROM roles WHERE code = 'user'))
       ON CONFLICT DO NOTHING RETURNING id`,
      [displayName, email, hash],
    );
    if (!user) throw serviceError(409, "account_exists", "Username or email is already in use.");
    if (requireEmailVerification) deliver(email, "verify_email", await issueToken(user.id, "verify_email"));
    return { emailVerificationRequired: requireEmailVerification };
  }

  async function findUser(db, condition, value) {
    const { rows: [user] } = await db.query(
      `SELECT ${userColumns}, users.password_hash, users.is_active, users.email_verified_at
       FROM users ${userJoins} WHERE ${condition} GROUP BY users.id, roles.code`,
      [value],
    );
    return user;
  }

  const publicAccount = user => ({ login: user.username, email: user.email, role: user.role, permissions: user.permissions, activeGroupId: user.group_id });

  async function login({ identifier, password }, beforePasswordCheck) {
    const user = await findUser(pool, "lower(users.username) = lower($1) OR lower(users.email) = lower($1)", identifier);
    beforePasswordCheck?.(user?.id);
    if (!await matchesPassword(password, user?.password_hash) || !user?.is_active) throw invalidCredentials();
    if (requireEmailVerification && !user.email_verified_at) throw serviceError(403, "email_not_verified", "Confirm the email address first.");

    const token = newToken();
    const expiresAt = new Date(Date.now() + sessionDurationMs);
    await pool.query("DELETE FROM auth_sessions WHERE expires_at <= now()");
    await pool.query(`INSERT INTO auth_sessions (token_hash, user_id, expires_at, active_group_id)
      VALUES ($1, $2, $3, (SELECT group_id FROM group_memberships WHERE user_id = $2 ORDER BY joined_at, group_id LIMIT 1))`,
      [tokenHash(token), user.id, expiresAt]);
    await pool.query(
      `DELETE FROM auth_sessions WHERE token_hash IN (
         SELECT token_hash FROM auth_sessions WHERE user_id = $1 ORDER BY created_at DESC, token_hash OFFSET $2)`,
      [user.id, maxSessionsPerUser],
    );
    return { token, expiresAt, user: await me(token) };
  }

  async function authenticate(database, token) {
    if (!tokenPattern.test(token || "")) throw invalidCredentials();
    const { rows: [user] } = await database.query(
      `SELECT users.id, users.username, users.email, membership.group_id, membership.role AS group_role, roles.code AS role,
              COALESCE(array_agg(permissions.code ORDER BY permissions.code)
                FILTER (WHERE permissions.code IS NOT NULL), '{}') AS permissions
       FROM auth_sessions JOIN users ON users.id = auth_sessions.user_id ${userJoins}
       LEFT JOIN group_memberships membership ON membership.user_id = users.id AND membership.group_id = auth_sessions.active_group_id
       WHERE auth_sessions.token_hash = $1 AND auth_sessions.expires_at > now() AND users.is_active
       GROUP BY users.id, roles.code, membership.user_id, membership.group_id`,
      [tokenHash(token)],
    );
    if (!user) throw invalidCredentials();
    return user;
  }

  const verifySession = token => authenticate(pool, token);

  async function me(token) {
    return publicAccount(await verifySession(token));
  }

  async function logout(token) {
    if (tokenPattern.test(token || "")) {
      await pool.query("DELETE FROM auth_sessions WHERE token_hash = $1", [tokenHash(token)]);
    }
  }

  async function logoutAll(token) {
    const user = await verifySession(token);
    await pool.query("DELETE FROM auth_sessions WHERE user_id = $1", [user.id]);
  }

  async function verifyEmail(token) {
    const { rows } = await pool.query(
      `WITH consumed AS (
         DELETE FROM auth_tokens WHERE token_hash = $1 AND purpose = 'verify_email' RETURNING user_id, expires_at)
       UPDATE users SET email_verified_at = COALESCE(email_verified_at, now())
       FROM consumed WHERE users.id = consumed.user_id AND consumed.expires_at > now() AND users.is_active
       RETURNING users.id`,
      [tokenHash(token)],
    );
    if (!rows.length) throw invalidToken();
  }

  async function resendVerification(email) {
    if (!requireEmailVerification) return;
    const { rows: [user] } = await pool.query(
      "SELECT id, email FROM users WHERE lower(email) = lower($1) AND is_active AND email_verified_at IS NULL", [email],
    );
    if (user) deliver(user.email, "verify_email", await issueToken(user.id, "verify_email"));
  }

  async function requestPasswordReset(email) {
    const { rows: [user] } = await pool.query(
      "SELECT id, email FROM users WHERE lower(email) = lower($1) AND is_active", [email],
    );
    if (user) deliver(user.email, "reset_password", await issueToken(user.id, "reset_password"));
  }

  async function resetPassword(token, password) {
    const hashOfToken = tokenHash(token);
    // Check the token before spending a password derivation on it.
    const { rows: [owner] } = await pool.query(
      `SELECT users.username, users.email FROM auth_tokens JOIN users ON users.id = auth_tokens.user_id
       WHERE token_hash = $1 AND purpose = 'reset_password' AND expires_at > now()`,
      [hashOfToken],
    );
    if (!owner) throw invalidToken();
    // The reset form does not know the login, so the personal-data rule is applied here.
    const { passwordProblem } = await import("../../shared/auth-validation.js");
    const problem = passwordProblem(password, { displayName: owner.username, email: owner.email });
    if (problem) throw Object.assign(serviceError(400, "invalid_input", problem), { errors: { password: problem } });
    const hash = await passwordHash(password);
    const client = await pool.connect();
    try {
      await client.query("BEGIN");
      const { rows: [consumed] } = await client.query(
        `DELETE FROM auth_tokens WHERE token_hash = $1 AND purpose = 'reset_password' AND expires_at > now()
         RETURNING user_id`,
        [hashOfToken],
      );
      if (!consumed) throw invalidToken();
      // Following the emailed link also proves ownership of the address.
      const { rowCount: updated } = await client.query(
        `UPDATE users SET password_hash = $1, email_verified_at = COALESCE(email_verified_at, now())
         WHERE id = $2 AND is_active`,
        [hash, consumed.user_id],
      );
      if (!updated) throw invalidToken();
      await client.query("DELETE FROM auth_sessions WHERE user_id = $1", [consumed.user_id]);
      await client.query("DELETE FROM auth_tokens WHERE user_id = $1 AND purpose = 'reset_password'", [consumed.user_id]);
      await client.query("COMMIT");
    } catch (error) {
      await client.query("ROLLBACK").catch(() => {});
      throw error;
    } finally {
      client.release();
    }
  }

  // Throws when the database is unreachable or not migrated; used by readiness checks.
  async function ready() {
    const { rows: [state] } = await pool.query(
      `SELECT to_regclass('schema_migrations') IS NOT NULL AS tracked,
              EXISTS (SELECT 1 FROM roles WHERE code = 'user') AS has_user_role`,
    );
    const migrated = state.tracked && (await pool.query(
      "SELECT 1 FROM schema_migrations WHERE version = $1", [requiredMigration],
    )).rowCount > 0;
    if (!migrated) throw new Error(`Database migration ${requiredMigration} is missing; run npm run db:migrate`);
    if (!state.has_user_role) throw new Error("Role 'user' is missing in table roles");
  }

  async function checkDatabase() {
    try {
      await ready();
      const { rows: [role] } = await pool.query("SELECT rolsuper FROM pg_roles WHERE rolname = current_user");
      if (role?.rolsuper) {
        logger.warn(JSON.stringify({ service: "accounts", code: "superuser_connection",
          error: "DATABASE_URL uses a PostgreSQL superuser; use the gpo_app role (GPO_APP_DB_PASSWORD)." }));
      }
      return true;
    } catch (error) {
      logger.error(JSON.stringify({ service: "accounts", code: "database_unavailable", error: error.message }));
      return false;
    }
  }

  return {
    register, login, authenticate, verifySession, me, logout, logoutAll,
    verifyEmail, resendVerification, requestPasswordReset, resetPassword, ready, checkDatabase,
  };
}

module.exports = { createAccountService };
