const { serviceError } = require("../protocol/service-contract.cjs");

const validId = value => Number.isInteger(value) && value > 0 && value <= 2147483647;
const globalRoles = new Set(["admin", "user"]);
const pageSize = 50;

function readCursor(after) {
  if (after === null || after === undefined) return 0;
  if (!/^\d{1,10}$/.test(after) || !validId(Number(after))) throw serviceError(400, "invalid_input", "invalid_input");
  return Number(after);
}

function requirePermission(user, permission) {
  if (!user.permissions.includes(permission)) throw serviceError(403, "permission_denied", "permission_denied");
}

function createAdminService(pool, accounts) {
  async function listUsers(token, after) {
    const cursor = readCursor(after);
    requirePermission(await accounts.verifySession(token), "users.view");
    const { rows: users } = await pool.query(
      `SELECT users.id, users.username, users.email, roles.code AS role, users.is_active,
              users.email_verified_at IS NOT NULL AS email_verified, users.created_at,
              (SELECT string_agg(g.name, ', ' ORDER BY g.name) FROM group_memberships m
                JOIN user_groups g ON g.id = m.group_id WHERE m.user_id = users.id) AS group_name,
              EXISTS (SELECT 1 FROM user_groups g WHERE g.leader_id = users.id) AS group_owner
       FROM users JOIN roles ON roles.id = users.role_id
       WHERE users.id > $1 ORDER BY users.id LIMIT $2`,
      [cursor, pageSize + 1],
    );
    const hasMore = users.length > pageSize;
    if (hasMore) users.pop();
    return { users, nextCursor: hasMore ? users.at(-1).id : null };
  }

  async function updateUser(token, userId, body, after) {
    readCursor(after);
    const hasActive = typeof body?.isActive === "boolean";
    const hasRole = body?.role !== undefined;
    if (!validId(userId) || (!hasActive && !hasRole) || (hasRole && !globalRoles.has(body.role))) {
      throw serviceError(400, "invalid_input", "invalid_input");
    }
    const client = await pool.connect();
    try {
      await client.query("BEGIN");
      const actor = await accounts.authenticate(client, token);
      requirePermission(actor, "users.manage");
      // Admins cannot demote or block themselves, so at least one active admin always remains.
      if (actor.id === userId) throw serviceError(409, "cannot_modify_self", "cannot_modify_self");
      const { rows: [target] } = await client.query(
        `SELECT users.id, EXISTS (SELECT 1 FROM user_groups WHERE leader_id = users.id) AS owns_group
         FROM users WHERE id = $1 FOR UPDATE`,
        [userId],
      );
      if (!target) throw serviceError(404, "user_not_found", "user_not_found");
      if (hasActive && !body.isActive && target.owns_group) {
        throw serviceError(409, "user_owns_group", "user_owns_group");
      }
      if (hasRole) {
        await client.query("UPDATE users SET role_id = (SELECT id FROM roles WHERE code = $1) WHERE id = $2", [body.role, userId]);
      }
      if (hasActive) {
        await client.query("UPDATE users SET is_active = $1 WHERE id = $2", [body.isActive, userId]);
        if (!body.isActive) {
          await client.query("DELETE FROM auth_sessions WHERE user_id = $1", [userId]);
          await client.query("DELETE FROM auth_tokens WHERE user_id = $1", [userId]);
          await client.query("DELETE FROM group_invitations WHERE invitee_id = $1", [userId]);
        }
      }
      await client.query("COMMIT");
    } catch (error) {
      await client.query("ROLLBACK").catch(() => {});
      throw error;
    } finally {
      client.release();
    }
    return listUsers(token, after);
  }

  return { listUsers, updateUser };
}

module.exports = { createAdminService };
