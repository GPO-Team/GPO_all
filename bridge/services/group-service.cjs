const { serviceError } = require("../protocol/service-contract.cjs");

function requireValue(condition, status, code) {
  if (!condition) throw serviceError(status, code, code);
}

const validId = value => Number.isInteger(value) && value > 0 && value <= 2147483647;

async function getGroup(db, user) {
  if (!user.group_id) return null;
  const { rows: [group] } = await db.query(
    "SELECT id, name, leader_id AS owner_id FROM user_groups WHERE id = $1",
    [user.group_id],
  );
  return group;
}

async function profile(db, user) {
  const group = await getGroup(db, user);
  if (group) {
    const { rows: members } = await db.query(
      `SELECT id, username, CASE WHEN id = $2 THEN 'owner' ELSE group_role END AS role
       FROM users WHERE group_id = $1 ORDER BY username, id`,
      [group.id, group.owner_id],
    );
    return { username: user.username, group, members, invitations: [] };
  }

  const { rows: invitations } = await db.query(
    `SELECT invitation.id, groups.name AS group_name, inviter.username AS inviter
     FROM group_invitations AS invitation
     JOIN user_groups AS groups ON groups.id = invitation.group_id
     JOIN users AS inviter ON inviter.id = invitation.inviter_id
     WHERE invitation.invitee_id = $1 ORDER BY invitation.created_at, invitation.id`,
    [user.id],
  );
  return { username: user.username, group: null, members: [], invitations };
}

async function setMembership(db, user, groupId) {
  await db.query("UPDATE users SET group_id = $1, group_role = 'member' WHERE id = $2", [groupId, user.id]);
  user.group_id = groupId;
}

async function createGroup(db, user, body) {
  requireValue(!user.group_id, 409, "already_in_group");
  const name = typeof body.name === "string" ? body.name.trim() : "";
  requireValue(name && name.length <= 255 && !name.includes("\0"), 400, "invalid_group_name");
  const { rows: [group] } = await db.query(
    "INSERT INTO user_groups (name, leader_id) VALUES ($1, $2) RETURNING id", [name, user.id],
  );
  await setMembership(db, user, group.id);
  await db.query("DELETE FROM group_invitations WHERE invitee_id = $1", [user.id]);
}

async function respondToInvitation(db, user, body, accept) {
  requireValue(validId(body.invitationId), 400, "invalid_invitation");
  if (accept) requireValue(!user.group_id, 409, "already_in_group");
  const { rows: [invitation] } = await db.query(
    "DELETE FROM group_invitations WHERE id = $1 AND invitee_id = $2 RETURNING group_id",
    [body.invitationId, user.id],
  );
  requireValue(invitation, 404, "invitation_not_found");
  if (accept) {
    await setMembership(db, user, invitation.group_id);
    await db.query("DELETE FROM group_invitations WHERE invitee_id = $1", [user.id]);
  }
}

async function invite(db, user, group, body) {
  const username = typeof body.username === "string" ? body.username.trim() : "";
  requireValue(/^[a-zA-Z0-9_-]{3,64}$/.test(username), 400, "invalid_username");
  const { rows: [invitee] } = await db.query(
    "SELECT id, group_id FROM users WHERE lower(username) = lower($1) AND is_active", [username],
  );
  requireValue(invitee, 404, "user_not_found");
  requireValue(!invitee.group_id, 409, "invitee_in_group");
  await db.query(
    `INSERT INTO group_invitations (group_id, invitee_id, inviter_id)
     VALUES ($1, $2, $3) ON CONFLICT (group_id, invitee_id) DO NOTHING`,
    [group.id, invitee.id, user.id],
  );
}

async function manageMember(db, group, action, body) {
  requireValue(validId(body.userId), 400, "invalid_member");
  const { rows: [member] } = await db.query(
    "SELECT id, is_active FROM users WHERE id = $1 AND group_id = $2", [body.userId, group.id],
  );
  requireValue(member, 404, "member_not_found");
  requireValue(member.id !== group.owner_id, 409, "cannot_manage_owner");
  if (action === "remove") return setMembership(db, member, null);
  if (action === "transfer") {
    requireValue(member.is_active, 409, "inactive_member");
    await db.query("UPDATE user_groups SET leader_id = $1 WHERE id = $2", [member.id, group.id]);
    await db.query("UPDATE users SET group_role = 'member' WHERE id IN ($1, $2)", [group.owner_id, member.id]);
    return;
  }
  requireValue(body.role === "member" || body.role === "manager", 400, "invalid_role");
  await db.query("UPDATE users SET group_role = $1 WHERE id = $2", [body.role, member.id]);
}

const ownerActions = new Set(["invite", "remove", "role", "transfer"]);
const groupActions = new Set(["create", "accept", "decline", "leave", ...ownerActions]);

async function mutate(db, user, action, body) {
  if (action === "create") return createGroup(db, user, body);
  if (action === "accept" || action === "decline") {
    return respondToInvitation(db, user, body, action === "accept");
  }
  const group = await getGroup(db, user);
  requireValue(group, 404, "group_not_found");
  if (action === "leave") {
    requireValue(group.owner_id !== user.id, 409, "transfer_required");
    return setMembership(db, user, null);
  }
  requireValue(group.owner_id === user.id, 403, "owner_required");
  if (action === "invite") return invite(db, user, group, body);
  return manageMember(db, group, action, body);
}

function createGroupService(pool, accounts) {
  return async (token, action, body) => {
    if (action) {
      requireValue(groupActions.has(action), 404, "not_found");
      requireValue(body && typeof body === "object" && !Array.isArray(body), 400, "invalid_input");
    }
    const client = await pool.connect();
    try {
      await client.query(action ? "BEGIN" : "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
      // Invites and transfers touch multiple users and groups. Serialize these writes until commit.
      if (action) await client.query("SELECT pg_advisory_xact_lock(71423, 1)");
      const user = await accounts.authenticate(client, token);
      if (action) await mutate(client, user, action, body);
      const result = await profile(client, user);
      await client.query("COMMIT");
      return result;
    } catch (error) {
      await client.query("ROLLBACK");
      throw error;
    } finally {
      client.release();
    }
  };
}

module.exports = { createGroupService };
