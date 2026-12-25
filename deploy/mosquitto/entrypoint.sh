#!/bin/sh
set -eu
# Root only for copying Compose secrets to files readable by the broker UID.
# Mosquitto then drops to the user specified in its configuration.
mkdir -p /run/mqtt
cp /run/secrets/mqtt_ca /run/mqtt/ca.crt
cp /run/secrets/mqtt_server_cert /run/mqtt/server.crt
cp /run/secrets/mqtt_server_key /run/mqtt/server.key
cp /run/secrets/mqtt_passwords /run/mqtt/passwords
chown -R 1883:1883 /run/mqtt /mosquitto/data
chmod 750 /run/mqtt
chmod 640 /run/mqtt/*
exec mosquitto -c /mosquitto/config/mosquitto.conf
