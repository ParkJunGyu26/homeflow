\set ON_ERROR_STOP on
\set collector_password `cat /run/postgres-secrets/db_collector_password`
\set control_password `cat /run/postgres-secrets/db_control_password`
\set weather_password `cat /run/postgres-secrets/db_weather_password`
CREATE ROLE climate_collector LOGIN PASSWORD :'collector_password';
CREATE ROLE climate_control LOGIN PASSWORD :'control_password';
CREATE ROLE climate_weather LOGIN PASSWORD :'weather_password';
REVOKE ALL ON DATABASE home_climate FROM PUBLIC;
GRANT CONNECT ON DATABASE home_climate TO climate_collector, climate_control, climate_weather;
