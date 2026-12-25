#pragma once
// Local defaults contain no credentials. Override in ignored mqtt_secrets.h.
#if __has_include("mqtt_secrets.h")
#include "mqtt_secrets.h"
#endif
#ifndef MQTT_HOST
// The PC that builds the firmware also runs the broker. A name keeps working
// when the router gives the PC a new address.
#define MQTT_HOST BUILD_PC_NAME ".local"
#endif
#ifndef MQTT_SERVER_PORT
#define MQTT_SERVER_PORT 1883
#endif
#ifndef MQTT_USE_TLS
#define MQTT_USE_TLS 0
#endif
#if MQTT_USE_TLS && (!defined(MQTT_USERNAME) || !defined(MQTT_PASSWORD) || !defined(MQTT_CA_CERT))
#error "TLS requires MQTT_USERNAME, MQTT_PASSWORD and MQTT_CA_CERT; never use setInsecure"
#endif
