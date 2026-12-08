// Sets up accounts on a locally installed PostgreSQL (no Docker): npm run db:setup-local
// Creates the database, applies docker/postgres migrations, configures the gpo_app role and
// writes DATABASE_URL to .env. Admin connection: PGHOST, PGPORT, PGUSER (default postgres),
// PGPASSWORD (asked interactively when not set). Database name: POSTGRES_DB (default gpo).
const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const readline = require("node:readline");
const { Client } = require("pg");

const root = path.resolve(__dirname, "..");
const envPath = path.join(root, ".env");
const sqlDir = path.join(root, "docker", "postgres");
require("dotenv").config({ path: envPath, quiet: true });

function askHidden(question) {
  return new Promise((resolve, reject) => {
    const rl = readline.createInterface({ input: process.stdin, output: process.stdout, terminal: true });
    rl._writeToOutput = text => {
      if (text.includes(question)) rl.output.write(question);
      else if (/[\r\n]/.test(text)) rl.output.write("\n");
    };
    rl.on("SIGINT", () => { rl.close(); reject(new Error("Cancelled")); });
    rl.question(question, answer => { rl.close(); resolve(answer); });
  });
}

function readEnvFile() {
  return fs.existsSync(envPath) ? fs.readFileSync(envPath, "utf8") : "";
}

function envValue(text, key) {
  const match = text.match(new RegExp(`^\\s*${key}\\s*=\\s*(.*)$`, "m"));
  return match ? match[1].trim().replace(/^(["'])(.*)\1$/, "$2") : "";
}

function upsertEnv(text, values) {
  let result = text;
  for (const [key, value] of Object.entries(values)) {
    const line = `${key}=${value}`;
    const pattern = new RegExp(`^\\s*#?\\s*${key}\\s*=.*$`, "m");
    result = pattern.test(result) ? result.replace(pattern, line) : `${result}${result && !result.endsWith("\n") ? "\n" : ""}${line}\n`;
  }
  return result;
}

async function connect(config) {
  const client = new Client({ ...config, connectionTimeoutMillis: 5000 });
  await client.connect();
  return client;
}

async function main() {
  const database = process.env.POSTGRES_DB || "gpo";
  if (!/^[a-z_][a-z0-9_]{0,62}$/.test(database)) throw new Error(`Invalid POSTGRES_DB: ${database}`);
  const admin = {
    host: process.env.PGHOST || "127.0.0.1",
    port: Number(process.env.PGPORT) || 5432,
    user: process.env.PGUSER || "postgres",
    password: process.env.PGPASSWORD,
  };
  if (!admin.password) {
    if (!process.stdin.isTTY) throw new Error("Set PGPASSWORD or run the command in a terminal.");
    admin.password = await askHidden(`Password of PostgreSQL user ${admin.user}@${admin.host}:${admin.port}: `);
  }

  const server = await connect({ ...admin, database: "postgres" });
  try {
    const { rowCount } = await server.query("SELECT 1 FROM pg_database WHERE datname = $1", [database]);
    if (!rowCount) {
      await server.query(`CREATE DATABASE "${database}"`);
      console.log(`Created database ${database}`);
    }
  } finally {
    await server.end();
  }

  const envText = readEnvFile();
  const appPassword = envValue(envText, "GPO_APP_DB_PASSWORD") || crypto.randomBytes(24).toString("base64url");
  const db = await connect({ ...admin, database });
  try {
    const { rows: [schema] } = await db.query("SELECT to_regclass('public.roles') IS NOT NULL AS ready");
    if (!schema.ready) {
      console.log("Applying 001-schema.sql");
      await db.query(fs.readFileSync(path.join(sqlDir, "init", "001-schema.sql"), "utf8"));
    }
    const migrations = fs.readdirSync(path.join(sqlDir, "migrations")).filter(name => name.endsWith(".sql")).sort();
    for (const name of migrations) {
      console.log(`Applying ${name}`);
      await db.query(fs.readFileSync(path.join(sqlDir, "migrations", name), "utf8"));
    }
    console.log("Configuring application role gpo_app");
    await db.query("SELECT set_config('gpo.app_password', $1, false)", [appPassword]);
    await db.query(fs.readFileSync(path.join(sqlDir, "app-role.sql"), "utf8"));
  } finally {
    await db.end();
  }

  const appUrl = `postgresql://gpo_app:${encodeURIComponent(appPassword)}@${admin.host}:${admin.port}/${database}`;
  const check = await connect({ connectionString: appUrl });
  try {
    await check.query("SELECT count(*) FROM users");
  } finally {
    await check.end();
  }

  const currentUrl = envValue(envText, "DATABASE_URL");
  const updates = { GPO_APP_DB_PASSWORD: appPassword };
  if (!currentUrl || currentUrl === appUrl || new URL(currentUrl).username === "gpo_app") updates.DATABASE_URL = appUrl;
  else console.warn("DATABASE_URL in .env points to another login and was left unchanged.");
  fs.writeFileSync(envPath, upsertEnv(envText, updates));
  console.log(`Done: .env now has DATABASE_URL for gpo_app on ${admin.host}:${admin.port}/${database}. Restart the bridge.`);
}

main().catch(error => {
  console.error(`db:setup-local failed: ${error.message}`);
  process.exitCode = 1;
});
