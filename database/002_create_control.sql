-- Separate from iot.raw_sensor_event. No sensor Raw migration or modification.
BEGIN;
CREATE SCHEMA IF NOT EXISTS control;
CREATE TABLE IF NOT EXISTS control.command_request (
    request_id uuid PRIMARY KEY,
    device_id text NOT NULL,
    action text NOT NULL CHECK (action IN ('OFF','FAN_ON')),
    accepted_at timestamptz NOT NULL,
    expires_at timestamptz NOT NULL,
    boot_id text,
    connection_id text,
    status text NOT NULL,
    document jsonb NOT NULL,
    origin text NOT NULL DEFAULT 'MQTT_WEB',
    created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    updated_at timestamptz NOT NULL DEFAULT clock_timestamp()
);
CREATE TABLE IF NOT EXISTS control.device_result (
    result_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    request_id uuid REFERENCES control.command_request(request_id),
    device_id text NOT NULL,
    received_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    mqtt_topic text NOT NULL,
    payload jsonb NOT NULL
);
CREATE INDEX IF NOT EXISTS control_result_request_idx ON control.device_result(request_id, result_id);
CREATE TABLE IF NOT EXISTS control.user_observation (
    observation_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    request_id uuid NOT NULL REFERENCES control.command_request(request_id),
    result text NOT NULL CHECK (result IN ('OFF','FAN_ON','NO_CHANGE','UNKNOWN')),
    note text NOT NULL,
    reported_at timestamptz NOT NULL,
    source text NOT NULL,
    source_key text NOT NULL UNIQUE,
    created_at timestamptz NOT NULL DEFAULT clock_timestamp()
);
COMMIT;
