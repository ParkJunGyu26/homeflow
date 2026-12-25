-- Read-only. Latest values are not simultaneous measurements.
WITH indoor AS (
    SELECT ingest_id,sequence,event_time,received_at,created_at,temperature,humidity
    FROM iot.raw_sensor_event
    WHERE device_id=%(device_id)s AND quality_status='VALID'
    ORDER BY ingest_id DESC LIMIT 1
), outdoor AS (
    SELECT o.*,f.requested_at,f.received_at AS fetched_at,f.endpoint
    FROM weather.observation o JOIN weather.api_fetch f ON f.fetch_id=o.first_fetch_id
    WHERE o.source=%(source)s AND o.nx=%(nx)s AND o.ny=%(ny)s
    ORDER BY o.observed_at DESC LIMIT 1
)
SELECT jsonb_build_object(
    'compared_at',clock_timestamp(),
    'indoor',(SELECT to_jsonb(i) || jsonb_build_object(
        'event_age_seconds',extract(epoch FROM clock_timestamp()-event_time),
        'received_age_seconds',extract(epoch FROM clock_timestamp()-received_at),
        'observed_offset_seconds',extract(epoch FROM received_at-event_time)) FROM indoor i),
    'outdoor',(SELECT to_jsonb(o) || jsonb_build_object(
        'base_age_seconds',extract(epoch FROM clock_timestamp()-observed_at),
        'fetch_age_seconds',extract(epoch FROM clock_timestamp()-fetched_at)) FROM outdoor o),
    'temperature_difference',(SELECT i.temperature-o.temperature FROM indoor i CROSS JOIN outdoor o),
    'humidity_difference',(SELECT i.humidity-o.humidity FROM indoor i CROSS JOIN outdoor o)
);
