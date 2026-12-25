#!/bin/sh
set -eu
# Official postgres entrypoint drops root via gosu; supplementary host groups
# are not a reliable way for its postgres user to read bind-mounted secrets.
mkdir -p /run/postgres-secrets
for name in db_admin_password db_collector_password db_control_password db_weather_password; do
  # DB-only full restore intentionally mounts only its administrator secret.
  if test -f "/run/secrets/$name"; then
    cp "/run/secrets/$name" "/run/postgres-secrets/$name"
    chown postgres:postgres "/run/postgres-secrets/$name"
    chmod 400 "/run/postgres-secrets/$name"
  fi
done
chown postgres:postgres /run/postgres-secrets
chmod 700 /run/postgres-secrets
exec /usr/local/bin/docker-entrypoint.sh postgres
