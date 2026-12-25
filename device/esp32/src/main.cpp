#include <Arduino.h>
#include <DHT.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRremoteESP8266.h>
#include <IRac.h>
#include <IRutils.h>
#include <ArduinoMqttClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <time.h>
#include <cstring>

#include "secrets.h"
#include "ir_raw_off.h"
#include "ir_raw_fan_on.h"
#include "mqtt_config.h"
#include "boot_log.h"
#include "broker_link.h"
#include "clock_log.h"
#include "command_guard.h"
#include "mqtt_payload.h"
#include "reading_message.h"
#include "reading_store.h"

constexpr uint8_t DHT_PIN = 4;
constexpr uint8_t DHT_TYPE = DHT22;
constexpr uint16_t IR_RECEIVE_PIN = 27;
constexpr uint16_t IR_SEND_PIN = 26;
// Capture 12 was decoded as COOLIX / 24 bits / Power: Off.
constexpr uint64_t IR_TEST_OFF_CODE = 0xB27BE0;
constexpr uint16_t IR_CAPTURE_BUFFER_SIZE = 1024;
constexpr uint8_t IR_RECEIVE_TIMEOUT_MS = 50;
#ifndef SENSOR_SAMPLE_INTERVAL_SECONDS
#define SENSOR_SAMPLE_INTERVAL_SECONDS 10
#endif
constexpr unsigned long SAMPLE_INTERVAL_MS = SENSOR_SAMPLE_INTERVAL_SECONDS * 1000UL;
constexpr unsigned long RECONNECT_INTERVAL_MS = 10000;
// Restart when loop() hangs. Connecting is limited to about 26 s per pass.
constexpr uint32_t LOOP_WATCHDOG_SECONDS = 90;
constexpr char MQTT_BROKER[] = MQTT_HOST;
constexpr uint16_t MQTT_PORT = MQTT_SERVER_PORT;
constexpr char MQTT_TOPIC[] = "home/livingroom/environment";
// Sent by the collector after the database INSERT, not by the broker.
constexpr char ACK_TOPIC[] = "home/livingroom/environment/ack";
constexpr unsigned long ACK_TIMEOUT_MS = 5000;
constexpr unsigned long ACK_TIMEOUT_MAX_MS = 60000;
constexpr char DEVICE_ID[] = "livingroom-esp32-01";
constexpr char COMMAND_TOPIC[] = "home/livingroom/ac/command";
constexpr char STATUS_TOPIC[] = "home/livingroom/ac/status";
constexpr char RESULT_TOPIC[] = "home/livingroom/ac/result";

DHT dht(DHT_PIN, DHT_TYPE);
// Save a copy of each capture so receiving can resume during decoding/output.
IRrecv irReceiver(IR_RECEIVE_PIN, IR_CAPTURE_BUFFER_SIZE, IR_RECEIVE_TIMEOUT_MS, true);
decode_results irResults;
IRsend irSender(IR_SEND_PIN, false, true);
unsigned long irCaptureSequence = 0;
unsigned long irTestSequence = 0;
unsigned long irRawOffSequence = 0;
unsigned long irRawFanOnSequence = 0;
BrokerLink brokerLink(DEVICE_ID);
MqttClient mqttClient(brokerLink);
char bootId[33], connectionId[33];
CommandGuard commandGuard;
volatile bool ntpSynchronized = false, clockSyncPending = false;
bool controlsEnabled = false;
unsigned long lastStatusAt = 0;
char pendingPayload[1025];
bool pendingCommand=false, pendingRetained=false, pendingDup=false;
String activeRequest, activeAction;
unsigned long activeUntil = 0;

int64_t utcMillis() { timeval t{};gettimeofday(&t,nullptr);return int64_t(t.tv_sec)*1000+t.tv_usec/1000; }
bool validClock(){return ntpSynchronized && time(nullptr)>=1700000000;}
void timeSynchronized(timeval *){ntpSynchronized=true;clockSyncPending=true;}  // Runs in another task.
uint32_t uptimeSeconds(){return static_cast<uint32_t>(esp_timer_get_time()/1000000);}  // millis() restarts after 49 days.
void formatId(const uint8_t *bytes,char *buffer){for(unsigned i=0;i<16;i++)sprintf(buffer+2*i,"%02x",bytes[i]);}
void randomId(char *buffer){uint8_t bytes[16];esp_fill_random(bytes,sizeof(bytes));formatId(bytes,buffer);}

// The default partition table already has this 1.4 MB data area; no file system is used.
class PartitionFlash : public FlashRegion {
 public:
  bool open() {
    partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    return partition != nullptr;
  }
  uint32_t size() const override { return partition->size; }
  bool read(uint32_t offset, void *data, size_t length) override {
    return esp_partition_read(partition, offset, data, length) == ESP_OK;
  }
  bool write(uint32_t offset, const void *data, size_t length) override {
    return esp_partition_write(partition, offset, data, length) == ESP_OK;
  }
  bool eraseSector(uint32_t offset) override {
    return esp_partition_erase_range(partition, offset, ReadingStore::SECTOR_SIZE) == ESP_OK;
  }

 private:
  const esp_partition_t *partition = nullptr;
};
PartitionFlash partitionFlash;
ReadingStore readingStore;
uint8_t bootIdBytes[16];
bool awaitingAck = false;
unsigned long readingSentAt = 0;
unsigned long ackTimeout = ACK_TIMEOUT_MS;
uint32_t readingRetries = 0, mqttConnections = 0;

const char *resetReason(uint8_t reason = esp_reset_reason()) {
  switch (reason) {
    case ESP_RST_POWERON: return "POWER_ON";
    case ESP_RST_SW: return "SOFTWARE";
    case ESP_RST_PANIC: return "CRASH";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "WATCHDOG";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    default: return "OTHER";
  }
}

BootLog bootLog;

void recordBoot() {
  Preferences saved;
  if (!saved.begin("boot_log")) {
    Serial.println("BOOT_LOG=FAILED; restart causes are not saved");
    return;
  }
  bootLog.repair(saved.getBytes("log", &bootLog, sizeof(bootLog)) == sizeof(bootLog));
  bootLog.add(bootIdBytes, static_cast<uint8_t>(esp_reset_reason()));
  const bool written = saved.putBytes("log", &bootLog, sizeof(bootLog)) == sizeof(bootLog);
  saved.end();
  Serial.printf("BOOT_LOG=%s total=%lu\n", written ? "SAVED" : "FAILED", static_cast<unsigned long>(bootLog.total));
}

ClockLog clockLog;

void loadClockLog() {
  Preferences saved;
  const bool loaded = saved.begin("clock_log", true) && saved.getBytes("log", &clockLog, sizeof(clockLog)) == sizeof(clockLog);
  saved.end();
  clockLog.repair(loaded);
}

// NTP answers about every 3 hours. If saving fails, only the times of this boot's early
// readings may stay unknown; the readings themselves are already in flash.
void recordClockSync() {
  if (!clockSyncPending) return;
  clockSyncPending = false;
  clockLog.synchronized(bootIdBytes, static_cast<uint32_t>(time(nullptr)), uptimeSeconds());
  Preferences saved;
  const bool written = saved.begin("clock_log") && saved.putBytes("log", &clockLog, sizeof(clockLog)) == sizeof(clockLog);
  saved.end();
  Serial.printf("CLOCK_SYNC=%s uptime_s=%lu\n", written ? "SAVED" : "FAILED", static_cast<unsigned long>(uptimeSeconds()));
}

bool publishText(const char *topic,const char *payload,size_t length) {
  if(!mqttClient.connected()||!mqttClient.beginMessage(topic,static_cast<unsigned long>(length),false,0,false))return false;
  if(mqttClient.write(reinterpret_cast<const uint8_t *>(payload),length)!=length){mqttClient.stop();return false;}
  return mqttClient.endMessage()==1; // QoS0: local write only, not broker/IR acknowledgement.
}
bool publishJson(const char *topic,JsonDocument &doc){String text;serializeJson(doc,text);return publishText(topic,text.c_str(),text.length());}
void statusHeartbeat(){
  JsonDocument d;d["version"]=1;d["device_id"]=DEVICE_ID;d["boot_id"]=bootId;d["connection_id"]=connectionId;
  d["clock_valid"]=validClock();d["online"]=true;d["guard_ready"]=controlsEnabled&&commandGuard.count<128;d["device_time_ms"]=utcMillis();d["command_ids_used"]=commandGuard.count;
  d["firmware"]="3.2";d["uptime_s"]=uptimeSeconds();d["rssi"]=WiFi.RSSI();d["mqtt_connections"]=mqttConnections;
  d["stored_readings"]=readingStore.pending();d["dropped_readings"]=readingStore.dropped();
  d["unreadable_slots"]=readingStore.unreadable();d["storage_capacity"]=readingStore.isReady()?readingStore.capacity():0;d["ack_retries"]=readingRetries;
  if(const ClockLog::Entry *boot=clockLog.find(bootIdBytes))d["clock_synced_at"]=boot->syncedAt;
  d["reset_reason"]=resetReason();
  d["boot_total"]=bootLog.total;JsonArray boots=d["boot_log"].to<JsonArray>();
  for(uint8_t i=0;i<bootLog.count;i++){
    const BootLog::Entry &b=bootLog.entries[i];char text[24];
    snprintf(text,sizeof(text),"%02x%02x%02x%02x %s",b.bootId[0],b.bootId[1],b.bootId[2],b.bootId[3],resetReason(b.reason));boots.add(text);
  }
  publishJson(STATUS_TOPIC,d);
}
bool controlResult(const char *request,const char *action,const char *status,const String &capture="") {
  JsonDocument d;d["version"]=1;d["device_id"]=DEVICE_ID;d["boot_id"]=bootId;d["connection_id"]=connectionId;
  d["request_id"]=request;d["action"]=action;d["status"]=status;d["device_time_ms"]=utcMillis();
  if(capture.length())d["capture"]=capture;
  Serial.printf("MQTT_CONTROL request_id=%s action=%s status=%s\n",request,action,status);
  return publishJson(RESULT_TOPIC,d);
}
// The collector confirmed that this reading is in the database: only now delete it.
void readingAcknowledged(){
  char text[129];
  if(!readMqttPayload(mqttClient,text,sizeof(text))){Serial.println("Connection lost inside a reading ACK; reconnecting");return;}
  JsonDocument d;uint8_t boot[16];
  if(deserializeJson(d,text)||!d["sequence"].is<uint32_t>()||!parseBootId(d["boot_id"]|"",boot)){Serial.println("Reading ACK ignored: invalid format");return;}
  // Only a reading that was sent on this connection can be confirmed.
  if(!awaitingAck||!readingStore.acknowledge(boot,d["sequence"].as<uint32_t>()))return; // Late, repeated or unexpected ACK.
  awaitingAck=false;ackTimeout=ACK_TIMEOUT_MS;
  Serial.printf("Reading confirmed by collector, sequence=%lu stored=%lu\n",static_cast<unsigned long>(d["sequence"].as<uint32_t>()),static_cast<unsigned long>(readingStore.pending()));
}
void handleMqttMessage(int size){
  if(mqttClient.messageTopic()==ACK_TOPIC){readingAcknowledged();return;}
  const bool accept=mqttClient.messageTopic()==COMMAND_TOPIC&&!pendingCommand&&size>0&&size<static_cast<int>(sizeof(pendingPayload));
  const bool retained=mqttClient.messageRetain(),dup=mqttClient.messageDup();
  char ignored[1];
  if(!readMqttPayload(mqttClient,accept?pendingPayload:ignored,accept?sizeof(pendingPayload):sizeof(ignored))){Serial.println("Connection lost inside an MQTT message; not executed, reconnecting");return;}
  if(accept){pendingRetained=retained;pendingDup=dup;pendingCommand=true;}
  else Serial.println("MQTT command ignored: empty, oversized or busy; no transmission");
}
void mqttMessage(int size){
  brokerLink.budget.payloadBegin(millis());
  handleMqttMessage(size);
  brokerLink.budget.payloadEnd();
}
void processMqttCommand(){
  if(!pendingCommand)return;pendingCommand=false;
  JsonDocument d;
  if(deserializeJson(d,pendingPayload)||!d.is<JsonObject>()||!d["version"].is<int>()||!d["issued_at_ms"].is<int64_t>()||!d["expires_at_ms"].is<int64_t>()||!d["dry_run"].is<bool>()){
    controlResult("","","REJECTED_FORMAT");return;
  }
  ControlCommand c{d["version"].as<int>(),d["request_id"]|"",d["device_id"]|"",d["boot_id"]|"",d["connection_id"]|"",d["action"]|"",d["issued_at_ms"].as<int64_t>(),d["expires_at_ms"].as<int64_t>(),d["dry_run"].as<bool>()};
  const char *rejected=controlsEnabled?commandGuard.accept(c,DEVICE_ID,bootId,connectionId,utcMillis(),validClock(),pendingRetained,pendingDup):"REJECTED_SELF_TEST";
  if(rejected){controlResult(c.id,c.action,rejected);return;}
  if(c.dryRun){controlResult(c.id,c.action,"DRY_RUN_ACCEPTED_NO_IR");return;}
  // No side effect if the initial result cannot even be written to MQTT.
  if(!controlResult(c.id,c.action,"IR_BEGIN")){Serial.println("IR skipped: result publish failed; ID consumed");return;}
  if(!validClock()||utcMillis()>=c.expires){controlResult(c.id,c.action,"REJECTED_EXPIRED_BEFORE_IR");return;}
  activeRequest=c.id;activeAction=c.action;
  const unsigned long start=millis();
  Serial.printf("MQTT_IR_BEGIN request_id=%s action=%s GPIO=26 carrier_khz=38 duty_percent=50 calls=1 added_repeat=0\n",c.id,c.action);
  if(!strcmp(c.action,"OFF"))irSender.sendRaw(IR_RAW_OFF_TIMINGS_US,IR_RAW_OFF_LENGTH,38);
  else irSender.sendRaw(IR_RAW_FAN_ON_TIMINGS_US,IR_RAW_FAN_ON_LENGTH,38);
  digitalWrite(IR_SEND_PIN,LOW);
  Serial.printf("MQTT_IR_END request_id=%s api_returned=true elapsed_ms=%lu; optical result not verified\n",c.id,millis()-start);
  controlResult(c.id,c.action,"IR_RETURNED");activeUntil=millis()+1500;
}

unsigned long nextSequence = 1;
unsigned long lastSampleAt = 0;
unsigned long lastWifiAttemptAt = 0;
unsigned long lastMqttAttemptAt = 0;
bool wifiWasConnected = false;

void checkConfiguredWifiIsVisible() {
  Serial.println("Scanning 2.4 GHz Wi-Fi networks");
  const int networkCount = WiFi.scanNetworks();
  bool configuredNetworkFound = false;

  for (int index = 0; index < networkCount; ++index) {
    if (WiFi.SSID(index) == WIFI_SSID) {
      configuredNetworkFound = true;
      break;
    }
  }

  Serial.print("Configured Wi-Fi visible=");
  Serial.println(configuredNetworkFound ? "yes" : "no");
  Serial.print("2.4 GHz networks found=");
  Serial.println(networkCount);
  WiFi.scanDelete();
}

void connectWifi(unsigned long now) {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasConnected) {
      wifiWasConnected = true;
      Serial.print("Wi-Fi connected, IP=");
      Serial.println(WiFi.localIP());
      configTime(0, 0, "pool.ntp.org", "time.nist.gov");
      Serial.println("NTP synchronization requested");
    }
    return;
  }

  if (wifiWasConnected) {
    wifiWasConnected = false;
    Serial.println("Wi-Fi disconnected");
  }

  if (now - lastWifiAttemptAt < RECONNECT_INTERVAL_MS) {
    return;
  }

  lastWifiAttemptAt = now;
  Serial.print("Wi-Fi connecting, previous status=");
  Serial.println(static_cast<int>(WiFi.status()));
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

void connectMqtt(unsigned long now) {
  if (WiFi.status() != WL_CONNECTED || mqttClient.connected()) {
    return;
  }

  if (now - lastMqttAttemptAt < RECONNECT_INTERVAL_MS) {
    return;
  }

  lastMqttAttemptAt = now;
#if MQTT_USE_TLS
  if(!validClock()){Serial.println("MQTT TLS deferred: NTP not synchronized; no insecure fallback");return;}
#endif
  Serial.println("MQTT connecting");
  randomId(connectionId);
  if (mqttClient.connect(MQTT_BROKER, MQTT_PORT)) {
    if(!mqttClient.subscribe(COMMAND_TOPIC,0)||!mqttClient.subscribe(ACK_TOPIC,0)){mqttClient.stop();Serial.println("MQTT command/ACK subscribe failed");return;}
    awaitingAck=false;ackTimeout=ACK_TIMEOUT_MS;++mqttConnections;
    Serial.println("MQTT connected");
    Serial.printf("MQTT session boot_id=%s connection_id=%s\n",bootId,connectionId);
    statusHeartbeat();lastStatusAt=millis();
  } else {
    Serial.print("MQTT connection failed, state=");
    Serial.println(mqttClient.connectError());
  }
}

void receiveInfrared() {
  if (!irReceiver.decode(&irResults)) {
    return;
  }

  Serial.println("IR_CAPTURE_BEGIN");
  Serial.printf("capture_sequence=%lu uptime_ms=%lu\n", ++irCaptureSequence, millis());
  Serial.println("library=" _IRREMOTEESP8266_VERSION_STR);
  Serial.print("protocol=");
  Serial.println(typeToString(irResults.decode_type));
  Serial.printf("bits=%u repeat=%s overflow=%s rawlen=%u\n",
                irResults.bits, irResults.repeat ? "true" : "false",
                irResults.overflow ? "true" : "false", irResults.rawlen);
  Serial.print(resultToHumanReadableBasic(&irResults));
  if (hasACState(irResults.decode_type)) {
    Serial.print("state_hex=");
    Serial.println(resultToHexidecimal(&irResults));
  }
  const String description = IRAcUtils::resultAcToString(&irResults);
  if (description.length()) {
    Serial.print("interpretation=");
    Serial.println(description);
  } else {
    Serial.println("interpretation=unavailable");
  }
  Serial.println(resultToTimingInfo(&irResults));
  yield();
  Serial.println(resultToSourceCode(&irResults));
  Serial.println("IR_CAPTURE_END");
  if(activeRequest.length()&&static_cast<int32_t>(activeUntil-millis())>0) {
    String capture="IR_CAPTURE_BEGIN\nprotocol="+typeToString(irResults.decode_type)+"\n";
    capture+="bits="+String(irResults.bits)+" repeat="+(irResults.repeat?"true":"false")+" overflow="+(irResults.overflow?"true":"false")+" rawlen="+String(irResults.rawlen)+"\n";
    capture+=resultToHumanReadableBasic(&irResults);capture+="interpretation="+description+"\n";
    capture+=resultToTimingInfo(&irResults);capture+=resultToSourceCode(&irResults);capture+="IR_CAPTURE_END\n";
    controlResult(activeRequest.c_str(),activeAction.c_str(),"IR_CAPTURE",capture);
  }
  yield();
}

void handleSerialCommand() {
  static char command[32];
  static size_t length = 0;
  static bool tooLong = false;
  // Bounded input handling; no readStringUntil() timeout in the sensor loop.
  for (uint8_t consumed = 0; consumed < sizeof(command) && Serial.available(); ++consumed) {
    const char character = static_cast<char>(Serial.read());
    if (character == '\r' || character == '\n') {
      if (tooLong) {
        Serial.println("Serial command rejected: too long");
      } else if (length) {
        command[length] = '\0';
        if(std::strcmp(command,"MQTT_DIAGNOSTIC_RECONNECT")==0){
          mqttClient.stop();lastMqttAttemptAt=millis()-RECONNECT_INTERVAL_MS;
          Serial.println("MQTT diagnostic reconnect requested; no IR transmission");
        } else if (std::strcmp(command, "IR_TEST") == 0) {
          const unsigned long startedAt = millis();
          Serial.printf("IR_TEST_BEGIN test_sequence=%lu GPIO=%u protocol=COOLIX bits=%u code=0xB27BE0 repeat=%u uptime_ms=%lu\n",
                        ++irTestSequence, IR_SEND_PIN, kCoolixBits, kCoolixDefaultRepeat, startedAt);
          // Keep GPIO27 reception enabled for the manual optical loopback test.
          // One API call per command; default repeat includes two protocol frames.
          irSender.sendCOOLIX(IR_TEST_OFF_CODE, kCoolixBits, kCoolixDefaultRepeat);
          digitalWrite(IR_SEND_PIN, LOW);
          Serial.printf("IR_TEST_END test_sequence=%lu api_returned=true elapsed_ms=%lu; optical result not verified\n",
                        irTestSequence, millis() - startedAt);
        } else if (std::strcmp(command, "IR_RAW_OFF") == 0) {
          const unsigned long startedAt = millis();
          Serial.printf("IR_RAW_OFF_BEGIN test_sequence=%lu GPIO=%u timings=%u carrier_khz=38 duty_percent=%u inverted=false modulation=true calls=1 added_repeat=0 uptime_ms=%lu\n",
                        ++irRawOffSequence, IR_SEND_PIN, IR_RAW_OFF_LENGTH, kDutyDefault, startedAt);
          // sendRaw uses microseconds and the same default 50% duty as sendCOOLIX.
          // Both frames are already in the array. One call, no repeat/retry loop.
          irSender.sendRaw(IR_RAW_OFF_TIMINGS_US, IR_RAW_OFF_LENGTH, 38);
          digitalWrite(IR_SEND_PIN, LOW);
          Serial.printf("IR_RAW_OFF_END test_sequence=%lu api_returned=true elapsed_ms=%lu; optical result not verified\n",
                        irRawOffSequence, millis() - startedAt);
        } else if (std::strcmp(command, "IR_RAW_FAN_ON") == 0) {
          const unsigned long startedAt = millis();
          Serial.printf("IR_RAW_FAN_ON_BEGIN test_sequence=%lu GPIO=%u timings=%u source_code=0xB23FE4 carrier_khz=38 duty_percent=%u inverted=false modulation=true calls=1 added_repeat=0 uptime_ms=%lu\n",
                        ++irRawFanOnSequence, IR_SEND_PIN, IR_RAW_FAN_ON_LENGTH, kDutyDefault, startedAt);
          // Full microsecond capture, including both frames; no added repeats.
          // 38 kHz and the default duty are existing settings, not measured carrier.
          irSender.sendRaw(IR_RAW_FAN_ON_TIMINGS_US, IR_RAW_FAN_ON_LENGTH, 38);
          digitalWrite(IR_SEND_PIN, LOW);
          Serial.printf("IR_RAW_FAN_ON_END test_sequence=%lu api_returned=true elapsed_ms=%lu; optical result not verified\n",
                        irRawFanOnSequence, millis() - startedAt);
        } else {
          Serial.println("Serial command rejected: expected IR_TEST, IR_RAW_OFF or IR_RAW_FAN_ON");
        }
      }
      length = 0;
      tooLong = false;
    } else if (character >= ' ' && character <= '~' && !tooLong) {
      if (length < sizeof(command) - 1) {
        command[length++] = character;
      } else {
        tooLong = true;
      }
    } else {
      // Reject unexpected bytes instead of converting malformed input to IR_TEST.
      tooLong = true;
    }
  }
}

bool publishReading(const StoredReading &reading) {
  uint32_t eventTime = reading.eventTime;
  const char *clock = clockLog.date(reading.bootId, eventTime);
  char payload[256];
  const size_t payloadLength = formatReading(payload, sizeof(payload), DEVICE_ID, reading, eventTime, clock);
  if (!payloadLength) {
    Serial.println("MQTT publish failed: payload buffer too small");
    return false;
  }

  if (publishText(MQTT_TOPIC, payload, payloadLength)) {
    Serial.print("MQTT publish success, sequence=");
    Serial.println(reading.sequence);
    return true;
  }
  Serial.print("MQTT publish failure, state=");
  Serial.println(mqttClient.connectError());
  return false;
}

// Oldest first, one at a time. The same reading is repeated until the collector
// confirms it, so the database may hold duplicates (boot_id + sequence) but no gaps.
void sendStoredReading() {
  if (awaitingAck && millis() - readingSentAt < ackTimeout) {
    return;
  }
  StoredReading reading;
  if (!readingStore.peek(reading)) {
    return;
  }
  // This boot may still learn the time; an earlier boot that never did cannot.
  if (memcmp(reading.bootId, bootIdBytes, sizeof(bootIdBytes)) == 0 && !clockLog.find(bootIdBytes)) {
    return;
  }
  if (awaitingAck) {
    ackTimeout = min(ackTimeout * 2, ACK_TIMEOUT_MAX_MS);
    ++readingRetries;
    Serial.printf("No collector confirmation; retrying, stored=%lu next_wait_ms=%lu\n",
                  static_cast<unsigned long>(readingStore.pending()), ackTimeout);
  }
  publishReading(reading);
  awaitingAck = true;  // Also after a failed publish, so a failure cannot spin the loop.
  readingSentAt = millis();
}

void readAndStore() {
  const float humidity = dht.readHumidity();
  const float temperature = dht.readTemperature();

  if (isnan(temperature) || isnan(humidity)) {
    Serial.println("read failure: DHT22 returned NaN; reading skipped");
    return;
  }

  StoredReading reading{};
  memcpy(reading.bootId, bootIdBytes, sizeof(reading.bootId));
  reading.sequence = nextSequence++;
  reading.temperatureTenths = static_cast<int16_t>(lroundf(temperature * 10));
  reading.humidityTenths = static_cast<int16_t>(lroundf(humidity * 10));

  Serial.print("temperature=");
  Serial.print(temperature, 1);
  Serial.println(" C");
  Serial.print("humidity=");
  Serial.print(humidity, 1);
  Serial.println(" %");
  Serial.print("sequence=");
  Serial.println(reading.sequence);

  // Always to flash at once. A clock not confirmed by NTP in this boot does not count.
  reading.eventTime = validClock() ? static_cast<uint32_t>(time(nullptr)) : uptimeSeconds();
  if (readingStore.append(reading)) {
    Serial.printf("Reading stored in flash, stored=%lu dropped=%lu\n",
                  static_cast<unsigned long>(readingStore.pending()), static_cast<unsigned long>(readingStore.dropped()));
    return;
  }
  // Without working flash storage, keep the old behavior: one unconfirmed publish.
  Serial.println("Flash storage failed; publishing without storage");
  if (mqttClient.connected()) {
    publishReading(reading);
  }
}

void setup() {
  digitalWrite(IR_SEND_PIN, LOW);
  pinMode(IR_SEND_PIN, OUTPUT);
  irSender.begin();  // Non-inverted output: begin() only sets the LED off.
  Serial.begin(115200);
  dht.begin();
  irReceiver.enableIRIn();
  Serial.printf("IR receive ready: GPIO%u buffer=%u timeout_ms=%u baud=115200\n",
                IR_RECEIVE_PIN, IR_CAPTURE_BUFFER_SIZE, IR_RECEIVE_TIMEOUT_MS);
  Serial.println("IR manual test ready: GPIO26 LOW; enter IR_TEST, IR_RAW_OFF or IR_RAW_FAN_ON with newline; no automatic transmission");
  WiFi.mode(WIFI_STA);
  randomId(bootId);connectionId[0]='\0';
  parseBootId(bootId,bootIdBytes);
  const bool storageReady=partitionFlash.open()&&readingStore.begin(partitionFlash);
  Serial.printf("RESET_REASON=%s\n",resetReason());
  recordBoot();
  loadClockLog();
  Serial.printf("READING_STORE=%s stored=%lu dropped=%lu unreadable=%lu capacity=%lu\n",storageReady?"READY":"FAILED",static_cast<unsigned long>(readingStore.pending()),static_cast<unsigned long>(readingStore.dropped()),static_cast<unsigned long>(readingStore.unreadable()),storageReady?static_cast<unsigned long>(readingStore.capacity()):0UL);
  controlsEnabled=commandGuardSelfTest();
  Serial.printf("COMMAND_GUARD_SELF_TEST=%s boot_id=%s\n",controlsEnabled?"PASS":"FAIL",bootId);
  sntp_set_time_sync_notification_cb(timeSynchronized);
  checkConfiguredWifiIsVisible();
  mqttClient.setId(DEVICE_ID);mqttClient.setCleanSession(true);mqttClient.setKeepAliveInterval(15000);mqttClient.setConnectionTimeout(3000);
  mqttClient.onMessage(mqttMessage);
#if MQTT_USE_TLS
  mqttClient.setUsernamePassword(MQTT_USERNAME,MQTT_PASSWORD);
#endif
  lastWifiAttemptAt = millis() - RECONNECT_INTERVAL_MS;
  lastMqttAttemptAt = millis() - RECONNECT_INTERVAL_MS;
  esp_task_wdt_init(LOOP_WATCHDOG_SECONDS, true);
  enableLoopWDT();
}

void loop() {
  const unsigned long now = millis();
  connectWifi(now);
  recordClockSync();
  connectMqtt(now);

  if (mqttClient.connected()) {
    mqttClient.poll();
    processMqttCommand();
    // Not "now": connecting may have taken seconds since it was read.
    if(millis()-lastStatusAt>=5000){lastStatusAt=millis();statusHeartbeat();}
    sendStoredReading();
  }

  if (now - lastSampleAt >= SAMPLE_INTERVAL_MS) {
    // Adding the interval keeps the schedule while connection attempts to a
    // switched-off PC block the loop for up to 3 seconds each.
    lastSampleAt += SAMPLE_INTERVAL_MS;
    readAndStore();
    Serial.println();
  }

  receiveInfrared();
  handleSerialCommand();

  delay(10);
}
