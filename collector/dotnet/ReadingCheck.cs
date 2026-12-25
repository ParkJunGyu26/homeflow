using System.Text.Json;

namespace HomeClimate.Collector;

/// <summary>
/// Decides whether a message can be stored as a measurement, before the database sees it.
/// Only what storing and identifying need is checked. A strange but well-formed value, such as
/// 200 °C, stays VALID: the raw table keeps what the device said.
/// </summary>
public sealed record ReadingCheck(
    string QualityStatus,
    string? Problem,
    string? DeviceId = null,
    Guid? BootId = null,
    long? Sequence = null,
    DateTimeOffset? EventTime = null,
    decimal? Temperature = null,
    decimal? Humidity = null,
    string? ClockState = null)
{
    // Below this the device sent the seconds since its start, because it did not know the time.
    private static readonly DateTimeOffset FirstRealTime = DateTimeOffset.FromUnixTimeSeconds(1_700_000_000);
    private static readonly DateTimeOffset LastRealTime = new(2100, 1, 1, 0, 0, 0, TimeSpan.Zero);
    private static readonly string[] ClockStates = ["SYNCED", "HOLDOVER", "ESTIMATED", "UNVERIFIED", "UNKNOWN"];

    public bool IsValid => QualityStatus == "VALID";

    /// <summary>The device deletes its copy after a confirmation, so it must name exactly one reading.</summary>
    public bool CanConfirm => DeviceId is not null && BootId is not null && Sequence is not null;

    public static ReadingCheck Of(ReadOnlyMemory<byte> payload)
    {
        JsonDocument document;
        try
        {
            document = JsonDocument.Parse(payload);
        }
        catch (JsonException exception)
        {
            return new("INVALID_JSON", Printable(exception.Message));
        }

        using (document)
        {
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return new("INVALID_JSON", "The message is not a JSON object.");

            var deviceId = Text(root, "device_id") is { Length: > 0 and <= 64 } device && device.All(c => c is > ' ' and <= '~') ? device : null;
            Guid? bootId = Guid.TryParseExact(Text(root, "boot_id"), "N", out var boot) ? boot : null;
            long? sequence = Number(root, "sequence") is { } n && n.TryGetInt64(out var s) && s is >= 1 and <= uint.MaxValue ? s : null;
            var eventTime = Time(root);
            var temperature = Decimal(root, "temperature");
            var humidity = Decimal(root, "humidity");

            var bad = new List<string>();
            if (deviceId is null) bad.Add("device_id");
            if (bootId is null) bad.Add("boot_id");
            if (sequence is null) bad.Add("sequence");
            if (eventTime is null) bad.Add("event_time");
            if (temperature is null) bad.Add("temperature");
            if (humidity is null) bad.Add("humidity");
            if (bad.Count > 0)
            {
                // The measurement columns stay empty; the original message has everything.
                return new("INVALID_DATA", "Missing or invalid: " + string.Join(", ", bad), deviceId, bootId, sequence);
            }

            var clock = Text(root, "clock");
            var clockState = eventTime < FirstRealTime ? "UNKNOWN" : ClockStates.Contains(clock) ? clock : null;
            return new("VALID", null, deviceId, bootId, sequence, eventTime, temperature, humidity, clockState);
        }
    }

    private static string? Text(JsonElement root, string name)
    {
        if (!root.TryGetProperty(name, out var value) || value.ValueKind != JsonValueKind.String) return null;
        try
        {
            return value.GetString();
        }
        catch (InvalidOperationException) // For example half of a surrogate pair.
        {
            return null;
        }
    }

    private static JsonElement? Number(JsonElement root, string name) =>
        root.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.Number ? value : null;

    private static decimal? Decimal(JsonElement root, string name) =>
        Number(root, name) is { } value && value.TryGetDecimal(out var number) ? number : null;

    private static DateTimeOffset? Time(JsonElement root) =>
        Text(root, "event_time") is not null && root.GetProperty("event_time").TryGetDateTimeOffset(out var time)
        && time >= DateTimeOffset.UnixEpoch && time < LastRealTime
            ? time
            : null;

    // PostgreSQL text cannot hold NUL, and the reason must never be why the original is not stored.
    private static string Printable(string text)
    {
        var clean = new string(text.Select(c => char.IsControl(c) || char.IsSurrogate(c) ? ' ' : c).ToArray());
        return clean.Length > 300 ? clean[..300] : clean;
    }
}
