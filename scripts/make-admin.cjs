// Grants or revokes the global admin role: npm run auth:make-admin -- <username> [--revoke]
const { Pool } = require("pg");
const config = require("../bridge/config/runtime-config.cjs");

async function main() {
  const args = process.argv.slice(2);
  const revoke = args.includes("--revoke");
  const username = args.find(arg => !arg.startsWith("--"));
  if (!username || !/^[a-zA-Z0-9_-]{3,64}$/.test(username)) {
    console.error("Usage: npm run auth:make-admin -- <username> [--revoke]");
    return 2;
  }
  if (!config.DATABASE_URL) {
    console.error("DATABASE_URL is not set in .env");
    return 2;
  }
  const pool = new Pool({ connectionString: config.DATABASE_URL, connectionTimeoutMillis: 5000 });
  try {
    const { rows: [user] } = await pool.query(
      `UPDATE users SET role_id = (SELECT id FROM roles WHERE code = $2)
       WHERE lower(username) = lower($1) RETURNING username`,
      [username, revoke ? "user" : "admin"],
    );
    if (!user) {
      console.error(`User ${username} not found`);
      return 1;
    }
    console.log(`${user.username}: role ${revoke ? "user" : "admin"}`);
    return 0;
  } finally {
    await pool.end();
  }
}

main().then(code => { process.exitCode = code; }, error => {
  console.error(error.message);
  process.exitCode = 1;
});
