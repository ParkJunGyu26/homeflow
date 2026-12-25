-- Additive weather storage only. Does not change iot or control.
BEGIN;
SET LOCAL lock_timeout = '5s';
SET LOCAL statement_timeout = '30s';
CREATE SCHEMA IF NOT EXISTS weather;
CREATE TABLE IF NOT EXISTS weather.api_fetch (
    fetch_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    source text NOT NULL,
    endpoint text NOT NULL,
    nx smallint NOT NULL CHECK (nx BETWEEN 1 AND 149),
    ny smallint NOT NULL CHECK (ny BETWEEN 1 AND 253),
    requested_base_at timestamptz NOT NULL,
    requested_at timestamptz NOT NULL,
    received_at timestamptz NOT NULL,
    http_status smallint,
    raw_response bytea,
    response_sha256 text,
    result_code text,
    status text NOT NULL CHECK (status IN
      ('FETCHED','API_ERROR','HTTP_ERROR','TRANSPORT_ERROR','INVALID_RESPONSE')),
    error_code text,
    created_at timestamptz NOT NULL DEFAULT clock_timestamp()
);
CREATE INDEX IF NOT EXISTS weather_fetch_base_idx
    ON weather.api_fetch(source,nx,ny,requested_base_at,requested_at DESC);
CREATE TABLE IF NOT EXISTS weather.observation (
    observation_id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    source text NOT NULL,
    nx smallint NOT NULL CHECK (nx BETWEEN 1 AND 149),
    ny smallint NOT NULL CHECK (ny BETWEEN 1 AND 253),
    observed_at timestamptz NOT NULL,
    temperature double precision,
    humidity double precision CHECK (humidity BETWEEN 0 AND 100),
    quality_status text NOT NULL CHECK (quality_status IN ('VALID','MISSING_VALUES')),
    first_fetch_id bigint NOT NULL REFERENCES weather.api_fetch(fetch_id),
    created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    UNIQUE(source,nx,ny,observed_at)
);
COMMIT;
