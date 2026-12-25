-- Phase 1, step 3c: run only while the new Collector is in use, because the earlier one does
-- not fill boot_id and every reading would be refused.
-- Undo: ALTER TABLE iot.raw_sensor_event DROP CONSTRAINT raw_valid_is_complete, DROP CONSTRAINT raw_invalid_has_reason;
\set ON_ERROR_STOP on
BEGIN;
SET LOCAL lock_timeout = '5s';

-- Readings stored by the earlier Collector have the boot_id only in the original message.
UPDATE iot.raw_sensor_event
SET boot_id = (convert_from(raw_payload, 'UTF8')::jsonb ->> 'boot_id')::uuid
WHERE quality_status = 'VALID' AND boot_id IS NULL
  AND received_at >= timestamptz '2026-12-01 00:00:00+00'
  AND convert_from(raw_payload, 'UTF8')::jsonb ->> 'boot_id' ~ '^[0-9a-f]{32}$';

ALTER TABLE iot.raw_sensor_event
    ADD CONSTRAINT raw_valid_is_complete CHECK (
        quality_status <> 'VALID'
        OR (device_id IS NOT NULL AND event_time IS NOT NULL AND temperature IS NOT NULL
            AND humidity IS NOT NULL AND sequence IS NOT NULL
            AND (boot_id IS NOT NULL OR received_at < timestamptz '2026-12-01 00:00:00+00'))),
    ADD CONSTRAINT raw_invalid_has_reason CHECK (quality_status = 'VALID' OR parse_error IS NOT NULL);

COMMIT;
