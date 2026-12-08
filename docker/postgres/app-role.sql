-- Least-privilege login used by the route service (DATABASE_URL).
-- The password comes from the session setting gpo.app_password, set by the caller first:
--   SELECT set_config('gpo.app_password', '<password>', false);
-- (migrate.sh does this through psql, scripts/db-setup-local.cjs through a bound parameter.)
DO $$
DECLARE
  app_password text := current_setting('gpo.app_password', true);
BEGIN
  IF app_password IS NULL OR app_password = '' THEN
    RAISE EXCEPTION 'gpo.app_password is not set';
  END IF;
  IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'gpo_app') THEN
    EXECUTE format('CREATE ROLE gpo_app LOGIN PASSWORD %L', app_password);
  END IF;
  EXECUTE format('ALTER ROLE gpo_app WITH LOGIN NOSUPERUSER NOCREATEDB NOCREATEROLE NOINHERIT PASSWORD %L', app_password);
  EXECUTE format('GRANT CONNECT ON DATABASE %I TO gpo_app', current_database());
END $$;
SELECT set_config('gpo.app_password', '', false);
GRANT USAGE ON SCHEMA public TO gpo_app;
REVOKE CREATE ON SCHEMA public FROM gpo_app;
GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA public TO gpo_app;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA public TO gpo_app;
REVOKE INSERT, UPDATE, DELETE ON schema_migrations, roles, permissions, role_permissions FROM gpo_app;
