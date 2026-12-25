CREATE SCHEMA IF NOT EXISTS iot;

CREATE TABLE IF NOT EXISTS iot.raw_sensor_event (
    ingest_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    mqtt_topic text NOT NULL,
    received_at timestamptz NOT NULL,
    raw_payload bytea NOT NULL,
    quality_status text NOT NULL CHECK (quality_status IN ('VALID', 'INVALID_JSON')),
    parse_error text,
    device_id text,
    event_time timestamptz,
    temperature numeric,
    humidity numeric,
    sequence bigint,
    created_at timestamptz NOT NULL DEFAULT now()
);
