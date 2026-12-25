-- Phase 1, step 3a: new columns, indexes, device status and the cleaned views.
-- The Collector before phase 1 keeps working after this script; 005 must wait for the new one.
-- Undo: DROP VIEW iot.reading, iot.reading_legacy;  (columns and status rows may stay)
\set ON_ERROR_STOP on
BEGIN;
SET LOCAL lock_timeout = '5s';

ALTER TABLE iot.raw_sensor_event
    ADD COLUMN IF NOT EXISTS boot_id uuid,
    ADD COLUMN IF NOT EXISTS clock_state text;

ALTER TABLE iot.raw_sensor_event
    DROP CONSTRAINT IF EXISTS raw_sensor_event_quality_status_check,
    ADD CONSTRAINT raw_sensor_event_quality_status_check
        CHECK (quality_status IN ('VALID', 'INVALID_JSON', 'INVALID_DATA')),
    DROP CONSTRAINT IF EXISTS raw_sensor_event_clock_state_check,
    ADD CONSTRAINT raw_sensor_event_clock_state_check
        CHECK (clock_state IN ('SYNCED', 'HOLDOVER', 'ESTIMATED', 'UNVERIFIED', 'UNKNOWN'));

COMMENT ON COLUMN iot.raw_sensor_event.event_time IS
    'As received. Before 2023-11-14T22:13:20Z it is 1970-01-01 plus the seconds since boot: the time is unknown. Use iot.reading.';

CREATE INDEX IF NOT EXISTS raw_sensor_event_identity
    ON iot.raw_sensor_event (device_id, boot_id, sequence) WHERE boot_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS raw_sensor_event_time
    ON iot.raw_sensor_event (device_id, event_time DESC) WHERE quality_status = 'VALID';

-- One row per minute and one per start of the device, so that restarts, signal strength
-- and storage use can be read later. Readings never depend on this table.
CREATE TABLE IF NOT EXISTS iot.device_status_log (
    status_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    device_id text NOT NULL,
    received_at timestamptz NOT NULL,
    boot_id uuid,
    payload jsonb NOT NULL
);
CREATE INDEX IF NOT EXISTS device_status_log_time ON iot.device_status_log (device_id, received_at DESC);

-- One row per measurement. The raw table keeps every copy.
CREATE OR REPLACE VIEW iot.reading AS
WITH event AS (
    SELECT DISTINCT ON (device_id, boot_id, sequence)
        ingest_id, device_id, boot_id, sequence, event_time, received_at, temperature, humidity, clock_state,
        count(*) OVER same AS copies,
        -- A copy sent before the time was known is no conflict, so only known times are compared.
        min(event_time) FILTER (WHERE event_time >= to_timestamp(1700000000)) OVER same
                <> max(event_time) FILTER (WHERE event_time >= to_timestamp(1700000000)) OVER same
            OR min(temperature) OVER same <> max(temperature) OVER same
            OR min(humidity) OVER same <> max(humidity) OVER same AS conflict
    FROM iot.raw_sensor_event
    WHERE quality_status = 'VALID' AND boot_id IS NOT NULL
    WINDOW same AS (PARTITION BY device_id, boot_id, sequence)
    ORDER BY device_id, boot_id, sequence, ingest_id
), ordered AS (
    -- The device sends oldest first, so time must not go back. Values from the future do not count.
    SELECT *, max(event_time) FILTER (WHERE event_time <= received_at + interval '5 seconds')
        OVER (PARTITION BY device_id ORDER BY ingest_id
              ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING) AS latest_before
    FROM event
)
SELECT ingest_id, device_id, boot_id, sequence,
    CASE WHEN event_time >= to_timestamp(1700000000) THEN event_time END AS event_time,
    CASE WHEN event_time < to_timestamp(1700000000) THEN extract(epoch FROM event_time)::bigint END AS seconds_since_boot,
    received_at, temperature, humidity, copies,
    CASE WHEN conflict THEN 'CONFLICT' ELSE 'EVENT' END AS identity,
    CASE
        WHEN event_time < to_timestamp(1700000000) OR clock_state = 'UNKNOWN' THEN 'UNKNOWN'
        WHEN event_time > received_at + interval '5 seconds' OR event_time <= latest_before THEN 'SUSPECT'
        ELSE coalesce(clock_state, 'UNVERIFIED')
    END AS time_quality
FROM ordered;

-- Firmware before December 2026 sent no boot_id. Its sequence numbers repeat, so duplicates
-- cannot be told apart. The date, not the missing boot_id, decides what is legacy.
CREATE OR REPLACE VIEW iot.reading_legacy AS
SELECT ingest_id, device_id, sequence, event_time, received_at, temperature, humidity
FROM iot.raw_sensor_event
WHERE quality_status = 'VALID' AND boot_id IS NULL AND received_at < timestamptz '2026-12-01 00:00:00+00';

COMMIT;
