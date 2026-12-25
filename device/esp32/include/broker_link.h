#pragma once
#include <ESPmDNS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include "mqtt_config.h"
#include "receive_budget.h"
#include "utc_time.h"

// The network connection used by the MQTT library. It finds the PC by name, bounds every
// step of connecting (2 s name + 5 s TCP + 10 s TLS, below the 90 s watchdog) and bounds receiving.
#if MQTT_USE_TLS
typedef WiFiClientSecure BrokerSocket;

// mbedTLS in this Arduino core is built without date checks: it accepts expired certificates.
inline bool certificateIsCurrent(const mbedtls_x509_crt *certificate, int64_t now) {
  if (!certificate) return false;
  const mbedtls_x509_time &from = certificate->valid_from, &to = certificate->valid_to;
  return utcSeconds(from.year, from.mon, from.day, from.hour, from.min, from.sec) <= now &&
         now <= utcSeconds(to.year, to.mon, to.day, to.hour, to.min, to.sec);
}
#else
typedef WiFiClient BrokerSocket;
#endif

class BrokerLink : public BudgetedSocket<BrokerSocket> {
 public:
  explicit BrokerLink(const char *deviceName) : deviceName(deviceName) {}

  int connect(const char *host, uint16_t port) override {
    budget.reset();
    IPAddress address;
    if (!find(host, address)) {
      Serial.println("Broker name not found; the PC may be off");
      return 0;
    }
#if MQTT_USE_TLS
    setTimeout(5);
    setHandshakeTimeout(10);
    // The certificate must name the host and be signed by our own CA.
    if (!BrokerSocket::connect(address, port, host, MQTT_CA_CERT, nullptr, nullptr)) return 0;
    if (!certificateIsCurrent(getPeerCertificate(), time(nullptr))) {
      Serial.println("Broker certificate is expired or not valid yet; password not sent");
      stop();
      return 0;
    }
    return 1;
#else
    return BrokerSocket::connect(address, port, 5000);
#endif
  }

 private:
  const char *deviceName;

  // Asked again before every attempt: the router may have given the PC a new address.
  bool find(const char *host, IPAddress &address) {
    const String name(host);
    if (!name.endsWith(".local")) return WiFi.hostByName(host, address) == 1;
    static bool started = false;
    if (!started) started = MDNS.begin(deviceName);
    address = MDNS.queryHost(name.substring(0, name.length() - 6), 2000);
    return static_cast<uint32_t>(address) != 0;
  }
};
