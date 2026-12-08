#!/bin/sh
# Applies every migration in order (each file is idempotent), then the application role.
set -eu
for file in /opt/gpo/migrations/*.sql; do
  echo "Applying $(basename "$file")"
  psql -v ON_ERROR_STOP=1 -q -f "$file"
done
if [ -n "${GPO_APP_DB_PASSWORD:-}" ]; then
  echo "Configuring application role gpo_app"
  # One psql session: stdin sets gpo.app_password, then app-role.sql reads it.
  echo "SELECT set_config('gpo.app_password', :'app_password', false) \\g /dev/null" \
    | psql -v ON_ERROR_STOP=1 -q -v app_password="$GPO_APP_DB_PASSWORD" -f - -f /opt/gpo/app-role.sql
else
  echo "GPO_APP_DB_PASSWORD is not set: role gpo_app was not configured" >&2
fi
