using Npgsql;
using NpgsqlTypes;

namespace HomeClimate.Collector;

public sealed class RawEventStore(NpgsqlDataSource dataSource)
{
    private const string InsertSql = """
        INSERT INTO iot.raw_sensor_event (
            mqtt_topic, received_at, raw_payload, quality_status, parse_error,
            device_id, event_time, temperature, humidity, sequence, boot_id, clock_state
        )
        VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12)
        RETURNING ingest_id;
        """;

    private const string InsertStatusSql = """
        INSERT INTO iot.device_status_log (device_id, received_at, boot_id, payload) VALUES ($1, $2, $3, $4);
        """;

    /// <summary>One INSERT is one transaction: when this returns, the row is committed; when it throws, there is none.</summary>
    public async Task<long> InsertAsync(RawSensorEvent rawEvent, CancellationToken cancellationToken)
    {
        await using var command = dataSource.CreateCommand(InsertSql);
        var reading = rawEvent.Reading;
        AddParameter(command, NpgsqlDbType.Text, rawEvent.MqttTopic);
        AddParameter(command, NpgsqlDbType.TimestampTz, rawEvent.ReceivedAt);
        AddParameter(command, NpgsqlDbType.Bytea, rawEvent.RawPayload);
        AddParameter(command, NpgsqlDbType.Text, reading.QualityStatus);
        AddParameter(command, NpgsqlDbType.Text, reading.Problem);
        AddParameter(command, NpgsqlDbType.Text, reading.DeviceId);
        AddParameter(command, NpgsqlDbType.TimestampTz, reading.EventTime?.ToUniversalTime());
        AddParameter(command, NpgsqlDbType.Numeric, reading.Temperature);
        AddParameter(command, NpgsqlDbType.Numeric, reading.Humidity);
        AddParameter(command, NpgsqlDbType.Bigint, reading.Sequence);
        AddParameter(command, NpgsqlDbType.Uuid, reading.BootId);
        AddParameter(command, NpgsqlDbType.Text, reading.ClockState);

        var ingestId = await command.ExecuteScalarAsync(cancellationToken);
        return (long)(ingestId ?? throw new InvalidOperationException("INSERT returned no ingest_id."));
    }

    public async Task InsertStatusAsync(
        string deviceId, DateTimeOffset receivedAt, Guid? bootId, string payload, CancellationToken cancellationToken)
    {
        await using var command = dataSource.CreateCommand(InsertStatusSql);
        AddParameter(command, NpgsqlDbType.Text, deviceId);
        AddParameter(command, NpgsqlDbType.TimestampTz, receivedAt);
        AddParameter(command, NpgsqlDbType.Uuid, bootId);
        AddParameter(command, NpgsqlDbType.Jsonb, payload);
        await command.ExecuteNonQueryAsync(cancellationToken);
    }

    private static void AddParameter(NpgsqlCommand command, NpgsqlDbType type, object? value)
    {
        command.Parameters.Add(new NpgsqlParameter { NpgsqlDbType = type, Value = value ?? DBNull.Value });
    }
}
