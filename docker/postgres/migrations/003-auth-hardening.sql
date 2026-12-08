-- Idempotent: every statement can be re-applied by db:migrate.
BEGIN;

CREATE TABLE IF NOT EXISTS schema_migrations (
  version varchar PRIMARY KEY,
  applied_at timestamptz NOT NULL DEFAULT CURRENT_TIMESTAMP
);

-- Store absolute instants; the original DBML used timestamp without time zone.
DO $$
DECLARE col record;
BEGIN
  FOR col IN
    SELECT table_name, column_name FROM information_schema.columns
    WHERE table_schema = current_schema() AND data_type = 'timestamp without time zone'
  LOOP
    EXECUTE format('ALTER TABLE %I ALTER COLUMN %I TYPE timestamptz USING %I AT TIME ZONE ''UTC''',
      col.table_name, col.column_name, col.column_name);
  END LOOP;
END $$;

-- Global roles grant application-wide permissions. Group leadership is per group
-- (user_groups.leader_id) and group staff is users.group_role, so group_leader is removed.
INSERT INTO roles (code, label, description) VALUES
  ('admin', 'Administrator', 'Manages accounts and global roles'),
  ('user', 'User', 'Regular account')
ON CONFLICT (code) DO NOTHING;

INSERT INTO permissions (code, label, description) VALUES
  ('users.view', 'View accounts', 'List accounts, their roles and status'),
  ('users.manage', 'Manage accounts', 'Block accounts and change global roles')
ON CONFLICT (code) DO NOTHING;

INSERT INTO role_permissions (role_id, permission_id)
  SELECT roles.id, permissions.id FROM roles CROSS JOIN permissions WHERE roles.code = 'admin'
ON CONFLICT ON CONSTRAINT unique_role_permission DO NOTHING;

UPDATE users SET role_id = (SELECT id FROM roles WHERE code = 'user')
  WHERE role_id IN (SELECT id FROM roles WHERE code = 'group_leader');
DELETE FROM role_permissions WHERE role_id IN (SELECT id FROM roles WHERE code = 'group_leader');
DELETE FROM roles WHERE code = 'group_leader';

DO $$
BEGIN
  IF NOT EXISTS (
    SELECT 1 FROM information_schema.columns
    WHERE table_schema = current_schema() AND table_name = 'users' AND column_name = 'email_verified_at'
  ) THEN
    ALTER TABLE users ADD COLUMN email_verified_at timestamptz;
    -- Accounts created before email confirmation existed must keep working.
    UPDATE users SET email_verified_at = created_at;
  END IF;
  IF NOT EXISTS (
    SELECT 1 FROM pg_constraint WHERE conname = 'users_username_max_length' AND conrelid = 'users'::regclass
  ) THEN
    ALTER TABLE users ADD CONSTRAINT users_username_max_length CHECK (length(username) <= 64);
  END IF;
END $$;

CREATE TABLE IF NOT EXISTS auth_tokens (
  token_hash bytea PRIMARY KEY,
  user_id integer NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  purpose varchar(20) NOT NULL CHECK (purpose IN ('verify_email', 'reset_password')),
  expires_at timestamptz NOT NULL,
  created_at timestamptz NOT NULL DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS auth_tokens_user_purpose_idx ON auth_tokens (user_id, purpose);
CREATE INDEX IF NOT EXISTS auth_tokens_expires_idx ON auth_tokens (expires_at);

ALTER TABLE auth_sessions ADD COLUMN IF NOT EXISTS created_at timestamptz NOT NULL DEFAULT CURRENT_TIMESTAMP;
CREATE INDEX IF NOT EXISTS auth_sessions_user_idx ON auth_sessions (user_id, created_at);

-- A group leader must belong to the group. Checked at commit so that a group and
-- its leader's membership can be written in either order inside one transaction.
CREATE OR REPLACE FUNCTION check_group_leader_membership() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE checked_group integer;
BEGIN
  -- NEW and OLD have different row types per table, so branch instead of using CASE.
  IF TG_TABLE_NAME = 'user_groups' THEN
    checked_group := NEW.id;
  ELSE
    checked_group := OLD.group_id;
  END IF;
  IF EXISTS (
    SELECT 1 FROM user_groups AS g
    LEFT JOIN users AS leader ON leader.id = g.leader_id
    WHERE g.id = checked_group AND leader.group_id IS DISTINCT FROM g.id
  ) THEN
    RAISE EXCEPTION 'Leader of group % must be a member of it', checked_group USING ERRCODE = 'check_violation';
  END IF;
  RETURN NULL;
END $$;

DROP TRIGGER IF EXISTS user_groups_leader_membership ON user_groups;
CREATE CONSTRAINT TRIGGER user_groups_leader_membership
  AFTER INSERT OR UPDATE OF leader_id ON user_groups
  DEFERRABLE INITIALLY DEFERRED FOR EACH ROW EXECUTE FUNCTION check_group_leader_membership();

DROP TRIGGER IF EXISTS users_leader_membership ON users;
CREATE CONSTRAINT TRIGGER users_leader_membership
  AFTER UPDATE OF group_id ON users
  DEFERRABLE INITIALLY DEFERRED FOR EACH ROW
  WHEN (OLD.group_id IS NOT NULL AND OLD.group_id IS DISTINCT FROM NEW.group_id)
  EXECUTE FUNCTION check_group_leader_membership();

INSERT INTO schema_migrations (version) VALUES ('003-auth-hardening') ON CONFLICT DO NOTHING;

COMMIT;
