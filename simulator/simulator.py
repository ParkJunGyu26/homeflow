"""Publish simulated living-room temperature and humidity to local MQTT."""

import argparse
import json
import random
import time
import uuid
from datetime import datetime, timezone

import paho.mqtt.client as mqtt


TOPIC = "home/livingroom/environment"
DEVICE_ID = "livingroom-simulator-01"
INTERVAL_SECONDS = 10


def clamp(value: float, lower: float, upper: float) -> float:
    return min(max(value, lower), upper)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--count", type=int, default=0, help="number of messages; 0 runs until stopped"
    )
    args = parser.parse_args()
    if args.count < 0:
        parser.error("--count must be zero or greater")

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=DEVICE_ID)
    client.connect("127.0.0.1", 1883, keepalive=60)
    client.loop_start()

    boot_id = uuid.uuid4().hex  # The Collector identifies a reading by boot_id and sequence.
    temperature = 27.0
    humidity = 60.0

    try:
        sequence = 0
        while args.count == 0 or sequence < args.count:
            sequence += 1
            temperature = clamp(temperature + random.uniform(-0.3, 0.3), 18.0, 32.0)
            humidity = clamp(humidity + random.uniform(-1.0, 1.0), 30.0, 70.0)
            payload = {
                "device_id": DEVICE_ID,
                "boot_id": boot_id,
                "event_time": datetime.now(timezone.utc).isoformat(timespec="seconds"),
                "temperature": round(temperature, 1),
                "humidity": round(humidity, 1),
                "sequence": sequence,
                "clock": "SYNCED",
            }

            message = client.publish(TOPIC, json.dumps(payload), qos=1)
            message.wait_for_publish(timeout=5)
            if not message.is_published():
                raise RuntimeError("MQTT publish was not acknowledged within 5 seconds")
            print(f"{TOPIC} {json.dumps(payload)}", flush=True)

            if args.count == 0 or sequence < args.count:
                time.sleep(INTERVAL_SECONDS)
    except KeyboardInterrupt:
        pass
    finally:
        client.disconnect()
        client.loop_stop()


if __name__ == "__main__":
    main()
