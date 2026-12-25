-- Phase 1, step 3d: the Collector may add rows and nothing else.
-- Create the login first and let psql ask for the password, so that it is in no file or history:
--   CREATE ROLE climate_collector LOGIN;
--   \password climate_collector
-- Undo: point the Collector back to its earlier connection. The role may stay.
\set ON_ERROR_STOP on
BEGIN;
GRANT CONNECT ON DATABASE :"DBNAME" TO climate_collector;
GRANT USAGE ON SCHEMA iot TO climate_collector;
GRANT INSERT ON iot.raw_sensor_event, iot.device_status_log TO climate_collector;
GRANT SELECT (ingest_id) ON iot.raw_sensor_event TO climate_collector;
COMMIT;
