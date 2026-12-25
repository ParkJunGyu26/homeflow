#pragma once
// Copy to mqtt_secrets.h (ignored). Cloud preparation only; no deployed endpoint.
#define MQTT_USE_TLS 1
#define MQTT_HOST "mqtt.example.invalid"
#define MQTT_SERVER_PORT 8883
#define MQTT_USERNAME "device-livingroom"
#define MQTT_PASSWORD "REPLACE_LOCALLY"
#define MQTT_CA_CERT "-----BEGIN CERTIFICATE-----\nREPLACE_WITH_TRUSTED_CA\n-----END CERTIFICATE-----\n"
