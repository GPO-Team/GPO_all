const fs = require("node:fs");
const path = require("node:path");
const readSecret = ({ value = "", file = "", root, name = "GATEWAY_TOKEN" }) => {
  if (value && file) throw new Error(`Configure either ${name} or ${name}_FILE`);
  if (!file) return value;
  let secret;
  try { secret = fs.readFileSync(path.resolve(root, file), "utf8").trim(); }
  catch { throw new Error(`Cannot read ${name}_FILE`); }
  if (!secret) throw new Error(`${name}_FILE is empty`);
  return secret;
};
module.exports = { readSecret };
