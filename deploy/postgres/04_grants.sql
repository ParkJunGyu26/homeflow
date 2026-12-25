GRANT USAGE ON SCHEMA iot TO climate_collector, climate_control;
GRANT INSERT ON iot.raw_sensor_event TO climate_collector;
GRANT SELECT(ingest_id) ON iot.raw_sensor_event TO climate_collector;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA iot TO climate_collector;
GRANT SELECT ON iot.raw_sensor_event TO climate_control;
GRANT USAGE ON SCHEMA control TO climate_control;
GRANT SELECT, INSERT, UPDATE ON control.command_request TO climate_control;
GRANT SELECT, INSERT ON control.device_result, control.user_observation TO climate_control;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA control TO climate_control;
GRANT USAGE ON SCHEMA weather TO climate_weather, climate_control;
GRANT SELECT, INSERT ON weather.api_fetch, weather.observation TO climate_weather;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA weather TO climate_weather;
-- Read-only indoor/outdoor comparison, never sensor Raw UPDATE/DELETE.
GRANT USAGE ON SCHEMA iot TO climate_weather;
GRANT SELECT ON iot.raw_sensor_event TO climate_weather;
GRANT SELECT ON weather.api_fetch, weather.observation TO climate_control;
