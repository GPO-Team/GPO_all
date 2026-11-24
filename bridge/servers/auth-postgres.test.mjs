import { randomBytes } from "node:crypto";
import { readFile } from "node:fs/promises";
import { createServer } from "node:http";
import { once } from "node:events";
import { Pool } from "pg";
import { expect, it } from "vitest";
import accountService from "../services/account-service.cjs";
import groupService from "../services/group-service.cjs";
import authHandler from "./auth-http-handler.cjs";

const connectionString = process.env.GPO_TEST_DATABASE_URL;
const postgresFile = path => readFile(new URL(`../../docker/postgres/${path}`, import.meta.url), "utf8");

it.skipIf(!connectionString)("persists accounts and confines group ownership to the current group", async () => {
  const schema = `account_test_${randomBytes(8).toString("hex")}`;
  const admin = new Pool({ connectionString });
  const pool = new Pool({
    connectionString,
    max: 1,
    onConnect: client => client.query(`SET search_path TO ${schema}`),
  });
  const accounts = accountService.createAccountService(pool);
  const groups = groupService.createGroupService(pool, accounts);
  const server = createServer(authHandler.createAuthHttpHandler({ accounts, groups }));

  try {
    await admin.query(`CREATE SCHEMA ${schema}`);
    const [initial, migration] = await Promise.all([
      postgresFile("init/001-schema.sql"),
      postgresFile("migrations/002-accounts.sql"),
    ]);
    await pool.query(initial);
    await pool.query(migration);
    await pool.query(migration);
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
    const register = (displayName, status = 201) => request("/register", status, {
      body: { displayName, email: `${displayName}@example.org`, password },
    });
    const login = (identifier, candidate = password, status = 200) => request("/login", status, {
      body: { identifier, password: candidate },
    });

    await register("owner");
    await register("member");
    await register("outsider");
    await register("OWNER", 409);
    await login("owner", "incorrect", 401);
    const { token: owner } = await login("OWNER@example.org");
    const { token: member } = await login("member");
    const { token: outsider } = await login("outsider");
    const { rows: stored } = await pool.query(
      "SELECT roles.code, users.password_hash FROM users JOIN roles ON roles.id = users.role_id",
    );
    expect(stored).toHaveLength(3);
    expect(stored.every(user => user.code === "user" && user.password_hash.startsWith("scrypt:"))).toBe(true);

    expect((await request("/group", 200, { token: owner })).group).toBeNull();
    await action(owner, "create", { name: "First group" });
    await action(owner, "create", { name: "Duplicate membership" }, 409);
    const secondGroup = await action(outsider, "create", { name: "Other group" });
    await action(owner, "leave", {}, 409);
    await action(owner, "invite", { username: "member" });
    const { invitations } = await request("/group", 200, { token: member });
    const invitationId = invitations[0].id;
    await action(outsider, "decline", { invitationId }, 404);
    const joined = await action(member, "accept", { invitationId });
    expect(joined.group.name).toBe("First group");
    await action(outsider, "invite", { username: "member" }, 409);
    const memberId = joined.members.find(user => user.username === "member").id;
    const promoted = await action(owner, "role", { userId: memberId, role: "manager" });
    expect(promoted.members.find(user => user.id === memberId).role).toBe("manager");
    await action(member, "role", { userId: memberId, role: "owner" }, 403);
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
    await request("/logout", 200, { token: member, body: {} });
    await request("/group", 401, { token: member });
  } finally {
    if (server.listening) await new Promise(resolve => server.close(resolve));
    await pool.end();
    try { await admin.query(`DROP SCHEMA IF EXISTS ${schema} CASCADE`); }
    finally { await admin.end(); }
  }
}, 20000);
