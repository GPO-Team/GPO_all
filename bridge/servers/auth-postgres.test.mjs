import { randomBytes } from "node:crypto";
import { readFile } from "node:fs/promises";
import { createServer } from "node:http";
import { once } from "node:events";
import { Pool } from "pg";
import { expect, it } from "vitest";
import accountService from "../services/account-service.cjs";
import adminService from "../services/admin-service.cjs";
import groupService from "../services/group-service.cjs";
import authHandler from "./auth-http-handler.cjs";

const connectionString = process.env.GPO_TEST_DATABASE_URL;
const postgresFile = path => readFile(new URL(`../../docker/postgres/${path}`, import.meta.url), "utf8");
const silentLogger = { warn() {}, error() {} };

it.skipIf(!connectionString)("imports legacy members and sessions once and checks owners against all memberships", async () => {
  const schema = `migration_test_${randomBytes(8).toString("hex")}`;
  const admin = new Pool({ connectionString });
  const pool = new Pool({ connectionString, max: 1, onConnect: client => client.query(`SET search_path TO ${schema}`) });
  try {
    await admin.query(`CREATE SCHEMA ${schema}`);
    for (const file of ["init/001-schema.sql", "migrations/002-accounts.sql", "migrations/003-auth-hardening.sql"]) {
      await pool.query(await postgresFile(file));
    }
    await pool.query(`
      BEGIN;
      INSERT INTO users (username,email,password_hash,role_id) VALUES
        ('legacy_owner','owner@example.org','unused',(SELECT id FROM roles WHERE code='user')),
        ('legacy_member','member@example.org','unused',(SELECT id FROM roles WHERE code='user'));
      INSERT INTO user_groups (name,leader_id) SELECT 'Legacy group',id FROM users WHERE username='legacy_owner';
      UPDATE users SET group_id=(SELECT id FROM user_groups),group_role='manager';
      INSERT INTO auth_sessions (token_hash,user_id,expires_at) SELECT decode('01','hex'),id,now()+interval '1 day' FROM users WHERE username='legacy_member';
      COMMIT;
    `);
    const migration = await postgresFile("migrations/004-multiple-groups.sql");
    await pool.query(migration);
    expect((await pool.query("SELECT role FROM group_memberships ORDER BY user_id")).rows).toEqual([{ role: "manager" }, { role: "manager" }]);
    expect((await pool.query("SELECT active_group_id FROM auth_sessions")).rows[0].active_group_id).toBeTruthy();
    await pool.query("DELETE FROM group_memberships WHERE user_id = (SELECT id FROM users WHERE username='legacy_member')");
    await pool.query(migration);
    expect((await pool.query("SELECT count(*)::int AS count FROM group_memberships")).rows[0].count).toBe(1);
    await expect(pool.query("DELETE FROM group_memberships WHERE user_id=(SELECT id FROM users WHERE username='legacy_owner')")).rejects.toMatchObject({ code:"23514" });
  } finally {
    await pool.end();
    try { await admin.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); } finally { await admin.end(); }
  }
}, 30000);

it.skipIf(!connectionString)("persists accounts, confirms email, resets passwords and enforces group and admin rights", async () => {
  const schema = `account_test_${randomBytes(8).toString("hex")}`;
  const admin = new Pool({ connectionString });
  const pool = new Pool({
    connectionString,
    max: 1,
    onConnect: client => client.query(`SET search_path TO ${schema}`),
  });
  const mail = [];
  const mailer = { sendTokenLink: async message => { mail.push(message); } };
  const accounts = accountService.createAccountService(pool, { mailer, logger: silentLogger });
  const groups = groupService.createGroupService(pool, accounts);
  const admins = adminService.createAdminService(pool, accounts);
  const server = createServer(authHandler.createAuthHttpHandler({
    accounts, groups, admin: admins, logger: silentLogger, limits: { requests: 1000 },
  }));

  try {
    await admin.query(`CREATE SCHEMA ${schema}`);
    const [initial, accountsMigration, hardening, multipleGroups] = await Promise.all([
      postgresFile("init/001-schema.sql"),
      postgresFile("migrations/002-accounts.sql"),
      postgresFile("migrations/003-auth-hardening.sql"),
      postgresFile("migrations/004-multiple-groups.sql"),
    ]);
    await pool.query(initial);
    for (const migration of [accountsMigration, hardening, multipleGroups, accountsMigration, hardening, multipleGroups]) await pool.query(migration);
    await accounts.ready();
    server.listen(0, "127.0.0.1");
    await once(server, "listening");
    const base = `http://127.0.0.1:${server.address().port}/api/auth`;

    const request = async (path, status, { token, body } = {}) => {
      const response = await fetch(`${base}${path}`, {
        method: body === undefined ? "GET" : "POST",
        headers: {
          "Content-Type": "application/json",
          ...(token ? { Authorization: `Bearer ${token}` } : {}),
        },
        body: JSON.stringify(body),
      });
      const data = await response.json();
      expect(response.status, `${path}: ${JSON.stringify(data)}`).toBe(status);
      return data;
    };
    const action = (token, name, body = {}, status = 200) => request(`/group/${name}`, status, { token, body });
    const password = "unique-password-42";
    const nextMail = async (to, purpose) => {
      await expect.poll(() => mail.some(item => item.to === to && item.purpose === purpose)).toBe(true);
      const index = mail.findIndex(item => item.to === to && item.purpose === purpose);
      return mail.splice(index, 1)[0].token;
    };
    const register = (displayName, status = 201, candidate = password) => request("/register", status, {
      body: { displayName, email: `${displayName}@example.org`, password: candidate },
    });
    const login = (identifier, candidate = password, status = 200) => request("/login", status, {
      body: { identifier, password: candidate },
    });
    const signUp = async name => {
      await register(name);
      await request("/verify-email", 200, { body: { token: await nextMail(`${name}@example.org`, "verify_email") } });
    };

    // Registration, validation and email confirmation.
    await register("weakling", 400, "12345678");
    await register("samepass", 400, "samepass");
    await register("owner");
    expect((await login("owner", password, 403)).code).toBe("email_not_verified");
    const firstLink = await nextMail("owner@example.org", "verify_email");
    await request("/resend-verification", 200, { body: { email: "owner@example.org" } });
    const verification = await nextMail("owner@example.org", "verify_email");
    await request("/verify-email", 400, { body: { token: firstLink } });
    await request("/verify-email", 200, { body: { token: verification } });
    await request("/verify-email", 400, { body: { token: verification } });
    await Promise.all([
      request("/forgot-password", 200, { body: { email: "owner@example.org" } }),
      request("/forgot-password", 200, { body: { email: "owner@example.org" } }),
    ]);
    const { rows: [resetState] } = await pool.query(
      "SELECT count(*)::int AS count FROM auth_tokens JOIN users ON users.id = user_id WHERE username = 'owner' AND purpose = 'reset_password'",
    );
    expect(resetState.count).toBe(1);
    await signUp("member");
    await signUp("helper");
    await signUp("outsider");
    await register("OWNER", 409);
    await login("owner", "incorrect", 401);
    const { token: owner, user: ownerAccount } = await login("OWNER@example.org");
    expect(ownerAccount).toMatchObject({ login: "owner", role: "user", permissions: [] });
    const { token: member } = await login("member");
    const { token: helper } = await login("helper");
    const { token: outsider } = await login("outsider");
    expect(await request("/me", 200, { token: member })).toMatchObject({ login: "member", role: "user" });
    const { rows: stored } = await pool.query(
      "SELECT roles.code, users.password_hash FROM users JOIN roles ON roles.id = users.role_id",
    );
    expect(stored).toHaveLength(4);
    expect(stored.every(user => user.code === "user" && user.password_hash.startsWith("scrypt:"))).toBe(true);

    // Password reset revokes existing sessions and the link works once.
    await request("/forgot-password", 200, { body: { email: "nobody@example.org" } });
    await request("/forgot-password", 200, { body: { email: "outsider@example.org" } });
    const resetToken = await nextMail("outsider@example.org", "reset_password");
    await request("/reset-password", 400, { body: { token: resetToken, password: "outsider" } });
    await request("/reset-password", 200, { body: { token: resetToken, password: "brand-new-secret-7" } });
    await request("/reset-password", 400, { body: { token: resetToken, password: "another-secret-8" } });
    await request("/me", 401, { token: outsider });
    await login("outsider", password, 401);
    const { token: outsiderAgain } = await login("outsider", "brand-new-secret-7");

    // Groups: ownership, manager rights and deletion.
    expect((await request("/group", 200, { token: owner })).group).toBeNull();
    const firstGroup = await action(owner, "create", { name: "First group" });
    const extraGroup = await action(owner, "create", { name: "Another group" });
    expect(extraGroup.groups).toHaveLength(2);
    await action(owner, "select", { groupId: firstGroup.group.id });
    await action(outsiderAgain, "create", { name: "bad\nname" }, 400);
    const secondGroup = await action(outsiderAgain, "create", { name: "Other group" });
    await action(owner, "leave", {}, 409);
    await action(owner, "invite", { username: "member" });
    const { invitations } = await request("/group", 200, { token: member });
    const invitationId = invitations[0].id;
    await action(outsiderAgain, "decline", { invitationId }, 404);
    const joined = await action(member, "accept", { invitationId });
    expect(joined.group.name).toBe("First group");
    await action(outsiderAgain, "invite", { username: "member" });
    await action(outsiderAgain, "invite", { username: "member" }, 409);
    const memberProfile = await request("/group", 200, { token: member });
    const memberSecondGroup = await action(member, "accept", { invitationId: memberProfile.invitations[0].id });
    expect(memberSecondGroup.groups).toHaveLength(2);
    expect(memberSecondGroup.group.id).toBe(secondGroup.group.id);
    const { token: otherSession } = await login("member");
    await action(otherSession, "select", { groupId: secondGroup.group.id });
    await action(member, "select", { groupId: firstGroup.group.id });
    expect((await request("/me", 200, { token: otherSession })).activeGroupId).toBe(secondGroup.group.id);
    expect((await request("/me", 200, { token: member })).activeGroupId).toBe(firstGroup.group.id);
    await action(helper, "select", { groupId: firstGroup.group.id }, 403);
    const found = await action(helper, "search", { query: "Other" });
    expect(found.searchResults.map(group => group.id)).toContain(secondGroup.group.id);
    await action(helper, "request", { groupId: secondGroup.group.id });
    await action(helper, "request", { groupId: secondGroup.group.id }, 409);
    const pendingJoin = (await request("/group", 200, { token: outsiderAgain })).requests[0];
    await action(member, "approve", { requestId: pendingJoin.id }, 403);
    await action(outsiderAgain, "approve", { requestId: pendingJoin.id });
    expect((await request("/group", 200, { token: helper })).groups).toHaveLength(1);
    const memberId = joined.members.find(user => user.username === "member").id;
    await action(member, "invite", { username: "helper" }, 403);
    const promoted = await action(owner, "role", { userId: memberId, role: "manager" });
    expect(promoted.members.find(user => user.id === memberId).role).toBe("manager");
    await action(member, "role", { userId: memberId, role: "member" }, 403);
    await action(member, "invite", { username: "helper" });
    const { invitations: helperInvites } = await request("/group", 200, { token: helper });
    const withHelper = await action(helper, "accept", { invitationId: helperInvites[0].id });
    const helperId = withHelper.members.find(user => user.username === "helper").id;
    await action(helper, "remove", { userId: memberId }, 403);
    await action(owner, "role", { userId: helperId, role: "manager" });
    await action(member, "remove", { userId: helperId }, 403);
    await action(owner, "role", { userId: helperId, role: "member" });
    await action(member, "remove", { userId: helperId });
    await action(member, "remove", { userId: joined.group.owner_id }, 409);
    await action(owner, "remove", { userId: secondGroup.group.owner_id }, 404);
    await action(owner, "role", { userId: memberId, role: "member" });
    await action(owner, "transfer", { userId: memberId });
    await action(owner, "invite", { username: "outsider" }, 403);
    await action(owner, "leave");
    await action(member, "invite", { username: "owner" });
    const { invitations: pending } = await request("/group", 200, { token: owner });
    await action(owner, "decline", { invitationId: pending[0].id });
    expect((await request("/group", 200, { token: owner })).invitations).toEqual([]);
    await action(member, "invite", { username: "owner" });
    const { invitations: reinvited } = await request("/group", 200, { token: owner });
    const rejoined = await action(owner, "accept", { invitationId: reinvited[0].id });
    const formerOwnerId = rejoined.members.find(user => user.username === "owner").id;
    await action(member, "remove", { userId: formerOwnerId });
    expect((await request("/group", 200, { token: owner })).group).toBeNull();
    await action(owner, "delete", {}, 404);
    await action(member, "invite", { username: "owner" });
    expect((await action(member, "delete")).group).toBeNull();
    expect((await request("/group", 200, { token: owner })).invitations).toEqual([]);

    // Global admin role and permissions.
    await request("/admin/users", 403, { token: owner });
    await pool.query("UPDATE users SET role_id = (SELECT id FROM roles WHERE code = 'admin') WHERE username = 'owner'");
    expect(await request("/me", 200, { token: owner })).toMatchObject({
      login: "owner", role: "admin", permissions: ["users.manage", "users.view"],
    });
    const { users } = await request("/admin/users", 200, { token: owner });
    const userId = name => users.find(user => user.username === name).id;
    await request(`/admin/users/${userId("owner")}`, 409, { token: owner, body: { isActive: false } });
    await request(`/admin/users/${userId("outsider")}`, 409, { token: owner, body: { isActive: false } });
    await request(`/admin/users/${userId("helper")}`, 400, { token: owner, body: { role: "group_leader" } });
    await request(`/admin/users/${userId("helper")}`, 403, { token: helper, body: { isActive: false } });
    const blocked = await request(`/admin/users/${userId("helper")}`, 200, { token: owner, body: { isActive: false } });
    expect(blocked.users.find(user => user.username === "helper").is_active).toBe(false);
    await request("/me", 401, { token: helper });
    await login("helper", password, 401);
    await request(`/admin/users/${userId("member")}`, 200, { token: owner, body: { role: "admin" } });
    expect((await request("/me", 200, { token: member })).role).toBe("admin");
    await pool.query(`
      INSERT INTO users (username, email, password_hash, role_id)
      SELECT 'page_user_' || n, 'page_user_' || n || '@example.org', sample.password_hash, sample.role_id
      FROM generate_series(1, 1001) AS n CROSS JOIN users AS sample WHERE sample.username = 'outsider'
    `);
    const firstPage = await request("/admin/users", 200, { token: owner });
    expect(firstPage.users).toHaveLength(50);
    expect(firstPage.nextCursor).toBe(firstPage.users.at(-1).id);
    const secondPage = await request(`/admin/users?after=${firstPage.nextCursor}`, 200, { token: owner });
    expect(secondPage.users[0].id).toBeGreaterThan(firstPage.nextCursor);
    const lastPage = await request("/admin/users?after=1000", 200, { token: owner });
    expect(lastPage.users.some(user => user.username === "page_user_1001")).toBe(true);
    expect(lastPage.nextCursor).toBeNull();

    // Sign-out from every device.
    const { token: secondDevice } = await login("member");
    await request("/logout-all", 200, { token: member, body: {} });
    await request("/me", 401, { token: secondDevice });
    await request("/group", 401, { token: member });
    await request("/logout", 200, { token: owner, body: {} });
    await request("/group", 401, { token: owner });
  } finally {
    if (server.listening) await new Promise(resolve => server.close(resolve));
    await pool.end();
    try { await admin.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); }
    finally { await admin.end(); }
  }
}, 30000);
