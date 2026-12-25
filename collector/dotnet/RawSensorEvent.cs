namespace HomeClimate.Collector;

public sealed record RawSensorEvent(
    string MqttTopic,
    DateTimeOffset ReceivedAt,
    byte[] RawPayload,
    ReadingCheck Reading);
