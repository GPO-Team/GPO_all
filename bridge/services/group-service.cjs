const { createHash } = require("node:crypto");
const { serviceError } = require("../protocol/service-contract.cjs");

const validId = value => Number.isInteger(value) && value > 0 && value <= 2147483647;
const requireValue = (condition, status, code) => {
  if (!condition) throw serviceError(status, code, code);
};
const retryableCodes = new Set(["40P01", "40001"]);
const ownerActions = new Set(["role", "transfer", "delete"]);
const staffActions = new Set(["invite", "remove", "approve", "reject"]);
const actions = new Set(["create", "select", "search", "request", "cancel-request", "accept", "decline", "leave", ...ownerActions, ...staffActions]);

async function getMembership(db, userId, groupId) {
  const { rows: [member] } = await db.query(
    "SELECT role FROM group_memberships WHERE user_id = $1 AND group_id = $2", [userId, groupId],
  );
  return member;
}

async function selectGroup(db, user, token, groupId) {
  if (groupId !== null) {
    requireValue(validId(groupId), 400, "invalid_group");
    requireValue(await getMembership(db, user.id, groupId), 403, "group_not_found");
  }
  await db.query("UPDATE auth_sessions SET active_group_id = $1 WHERE token_hash = $2",
    [groupId, createHash("sha256").update(token).digest()]);
  user.group_id = groupId;
}

async function addMember(db, userId, groupId) {
  const { rowCount } = await db.query(
    "INSERT INTO group_memberships (user_id, group_id) VALUES ($1, $2) ON CONFLICT DO NOTHING", [userId, groupId],
  );
  requireValue(rowCount, 409, "already_in_group");
  await db.query("DELETE FROM group_invitations WHERE invitee_id = $1 AND group_id = $2", [userId, groupId]);
  await db.query("DELETE FROM group_join_requests WHERE user_id = $1 AND group_id = $2", [userId, groupId]);
}

async function removeMember(db, userId, groupId) {
  await db.query("UPDATE auth_sessions SET active_group_id = NULL WHERE user_id = $1 AND active_group_id = $2", [userId, groupId]);
  await db.query("UPDATE users SET group_id = NULL, group_role = 'member' WHERE id = $1 AND group_id = $2", [userId, groupId]);
  await db.query("DELETE FROM group_memberships WHERE user_id = $1 AND group_id = $2", [userId, groupId]);
}

async function profile(db, user) {
  const { rows: groups } = await db.query(
    `SELECT g.id, g.name, g.leader_id AS owner_id,
       CASE WHEN g.leader_id = $1 THEN 'owner' ELSE m.role END AS role
     FROM group_memberships m JOIN user_groups g ON g.id = m.group_id
     WHERE m.user_id = $1 ORDER BY lower(g.name), g.id`, [user.id],
  );
  const group = groups.find(item => item.id === user.group_id) || null;
  const { rows: invitations } = await db.query(
    `SELECT i.id, i.group_id, g.name AS group_name, u.username AS inviter
     FROM group_invitations i JOIN user_groups g ON g.id = i.group_id JOIN users u ON u.id = i.inviter_id
     WHERE i.invitee_id = $1 ORDER BY i.created_at, i.id`, [user.id],
  );
  const { rows: sentRequests } = await db.query(
    `SELECT r.id, g.id AS group_id, g.name AS group_name FROM group_join_requests r
     JOIN user_groups g ON g.id = r.group_id WHERE r.user_id = $1 ORDER BY r.created_at, r.id`, [user.id],
  );
  let members = [], requests = [];
  if (group) {
    ({ rows: members } = await db.query(
      `SELECT u.id, u.username, u.is_active, CASE WHEN u.id = $2 THEN 'owner' ELSE m.role END AS role
       FROM group_memberships m JOIN users u ON u.id = m.user_id WHERE m.group_id = $1 ORDER BY lower(u.username), u.id`,
      [group.id, group.owner_id],
    ));
    if (group.role === "owner" || group.role === "manager") {
      ({ rows: requests } = await db.query(
        `SELECT r.id, u.username FROM group_join_requests r JOIN users u ON u.id = r.user_id
         WHERE r.group_id = $1 AND u.is_active ORDER BY r.created_at, r.id`, [group.id],
      ));
    }
  }
  return { username: user.username, email: user.email,
    account: { role: user.role, permissions: user.permissions },
    groups, group, members, invitations, requests, sentRequests };
}

async function createGroup(db, user, token, body) {
  const name = typeof body.name === "string" ? body.name.trim() : "";
  requireValue(name && [...name].length <= 255 && !/\p{Cc}/u.test(name), 400, "invalid_group_name");
  const { rows: [group] } = await db.query(
    "INSERT INTO user_groups (name, leader_id) VALUES ($1, $2) RETURNING id", [name, user.id],
  );
  await addMember(db, user.id, group.id);
  await selectGroup(db, user, token, group.id);
}

async function respondToInvitation(db, user, token, body, accept) {
  requireValue(validId(body.invitationId), 400, "invalid_invitation");
  const { rows: [invitation] } = await db.query(
    `SELECT i.group_id FROM group_invitations i JOIN user_groups g ON g.id = i.group_id
     WHERE i.id = $1 AND i.invitee_id = $2 FOR UPDATE OF g`, [body.invitationId, user.id],
  );
  requireValue(invitation, 404, "invitation_not_found");
  if (accept) {
    await addMember(db, user.id, invitation.group_id);
    await selectGroup(db, user, token, invitation.group_id);
  } else {
    await db.query("DELETE FROM group_invitations WHERE id = $1 AND invitee_id = $2", [body.invitationId, user.id]);
  }
}

async function searchGroups(db, user, body) {
  const query = typeof body.query === "string" ? body.query.trim() : "";
  requireValue(query.length >= 2 && query.length <= 255, 400, "invalid_search");
  const { rows: searchResults } = await db.query(
    `SELECT g.id, g.name, EXISTS (SELECT 1 FROM group_memberships m WHERE m.group_id = g.id AND m.user_id = $2) AS joined,
      EXISTS (SELECT 1 FROM group_join_requests r WHERE r.group_id = g.id AND r.user_id = $2) AS requested
     FROM user_groups g WHERE position(lower($1) in lower(g.name)) > 0
     ORDER BY lower(g.name), g.id LIMIT 30`, [query, user.id],
  );
  return { searchResults };
}

async function requestToJoin(db, user, body) {
  requireValue(validId(body.groupId), 400, "invalid_group");
  const { rowCount } = await db.query("SELECT id FROM user_groups WHERE id = $1 FOR UPDATE", [body.groupId]);
  requireValue(rowCount, 404, "group_not_found");
  requireValue(!await getMembership(db, user.id, body.groupId), 409, "already_in_group");
  const result = await db.query(
    "INSERT INTO group_join_requests (group_id, user_id) VALUES ($1, $2) ON CONFLICT DO NOTHING", [body.groupId, user.id],
  );
  requireValue(result.rowCount, 409, "request_exists");
}

async function invite(db, user, group, body) {
  const username = typeof body.username === "string" ? body.username.trim() : "";
  requireValue(username.length >= 3, 400, "username_too_short");
  requireValue(/^[a-zA-Z0-9_-]{3,64}$/.test(username), 400, "invalid_username");
  const { rows: [invitee] } = await db.query(
    "SELECT id FROM users WHERE lower(username) = lower($1) AND is_active FOR SHARE", [username],
  );
  requireValue(invitee, 404, "user_not_found");
  requireValue(!await getMembership(db, invitee.id, group.id), 409, "invitee_in_group");
  const { rowCount } = await db.query(
    `INSERT INTO group_invitations (group_id, invitee_id, inviter_id)
     VALUES ($1, $2, $3) ON CONFLICT (group_id, invitee_id) DO NOTHING`, [group.id, invitee.id, user.id],
  );
  requireValue(rowCount, 409, "invitation_exists");
}

async function manageMember(db, user, group, action, body) {
  requireValue(validId(body.userId), 400, "invalid_member");
  const { rows: [member] } = await db.query(
    `SELECT m.role, u.is_active FROM group_memberships m JOIN users u ON u.id = m.user_id
     WHERE m.user_id = $1 AND m.group_id = $2 FOR UPDATE OF m`, [body.userId, group.id],
  );
  requireValue(member, 404, "member_not_found");
  requireValue(body.userId !== group.owner_id, 409, "cannot_manage_owner");
  if (action === "remove") {
    requireValue(user.id === group.owner_id || member.role === "member", 403, "owner_required");
    return removeMember(db, body.userId, group.id);
  }
  if (action === "transfer") {
    requireValue(member.is_active, 409, "inactive_member");
    await db.query("UPDATE user_groups SET leader_id = $1 WHERE id = $2", [body.userId, group.id]);
    await db.query("UPDATE group_memberships SET role = 'member' WHERE group_id = $1 AND user_id IN ($2, $3)",
      [group.id, group.owner_id, body.userId]);
    return;
  }
  requireValue(body.role === "member" || body.role === "manager", 400, "invalid_role");
  await db.query("UPDATE group_memberships SET role = $1 WHERE user_id = $2 AND group_id = $3", [body.role, body.userId, group.id]);
}

async function mutate(db, user, token, action, body) {
  if (action === "create") return createGroup(db, user, token, body);
  if (action === "select") return selectGroup(db, user, token, body.groupId);
  if (action === "search") return searchGroups(db, user, body);
  if (action === "request") return requestToJoin(db, user, body);
  if (action === "cancel-request") {
    requireValue(validId(body.requestId), 400, "invalid_request");
    await db.query("DELETE FROM group_join_requests WHERE id = $1 AND user_id = $2", [body.requestId, user.id]);
    return;
  }
  if (action === "accept" || action === "decline") return respondToInvitation(db, user, token, body, action === "accept");
  const { rows: [group] } = await db.query(
    "SELECT id, leader_id AS owner_id FROM user_groups WHERE id = $1 FOR UPDATE", [user.group_id],
  );
  requireValue(group, 404, "group_not_found");
  const member = await getMembership(db, user.id, group.id);
  requireValue(member, 403, "group_not_found");
  const owner = group.owner_id === user.id;
  if (action === "leave") {
    requireValue(!owner, 409, "transfer_required");
    await removeMember(db, user.id, group.id);
    user.group_id = null;
    return;
  }
  if (staffActions.has(action)) requireValue(owner || member.role === "manager", 403, "manager_required");
  else requireValue(owner, 403, "owner_required");
  if (action === "invite") return invite(db, user, group, body);
  if (action === "approve" || action === "reject") {
    requireValue(validId(body.requestId), 400, "invalid_request");
    const { rows: [request] } = await db.query(
      "DELETE FROM group_join_requests WHERE id = $1 AND group_id = $2 RETURNING user_id", [body.requestId, group.id],
    );
    requireValue(request, 404, "request_not_found");
    if (action === "approve") {
      const { rowCount } = await db.query("SELECT id FROM users WHERE id = $1 AND is_active FOR SHARE", [request.user_id]);
      requireValue(rowCount, 409, "inactive_member");
      await addMember(db, request.user_id, group.id);
    }
    return;
  }
  if (action === "delete") {
    await db.query("UPDATE scenarios SET group_id = NULL WHERE group_id = $1", [group.id]);
    await db.query("UPDATE users SET group_id = NULL, group_role = 'member' WHERE group_id = $1", [group.id]);
    await db.query("DELETE FROM user_groups WHERE id = $1", [group.id]);
    user.group_id = null;
    return;
  }
  return manageMember(db, user, group, action, body);
}

function createGroupService(pool, accounts) {
  return async (token, action, body) => {
    if (action) {
      requireValue(actions.has(action), 404, "not_found");
      requireValue(body && typeof body === "object" && !Array.isArray(body), 400, "invalid_input");
    }
    for (let attempt = 1; ; attempt += 1) {
      const client = await pool.connect();
      try {
        await client.query(action ? "BEGIN" : "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
        const user = await accounts.authenticate(client, token);
        const extra = action ? await mutate(client, user, token, action, body) : null;
        const result = { ...await profile(client, user), ...extra };
        await client.query("COMMIT");
        return result;
      } catch (error) {
        await client.query("ROLLBACK").catch(() => {});
        if (retryableCodes.has(error.code) && attempt < 3) continue;
        if (retryableCodes.has(error.code)) throw serviceError(409, "conflict", "Group changed concurrently.");
        throw error;
      } finally { client.release(); }
    }
  };
}

module.exports = { createGroupService };
