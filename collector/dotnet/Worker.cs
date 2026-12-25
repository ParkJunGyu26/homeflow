using System.Buffers;
using System.Text.Json;
using System.Security.Cryptography.X509Certificates;
using MQTTnet;
using Npgsql;

namespace HomeClimate.Collector;

public sealed class Worker(ILogger<Worker> logger, RawEventStore store, IConfiguration configuration) : BackgroundService
{
    private readonly string Topic = configuration["Mqtt:Topic"] ?? "home/livingroom/environment";
    private readonly string StatusTopic = configuration["Mqtt:StatusTopic"] ?? "home/livingroom/ac/status";
    private static readonly TimeSpan RetryDelay = TimeSpan.FromSeconds(5);
    private static readonly TimeSpan StatusInterval = TimeSpan.FromMinutes(1);

    // MQTTnet calls the handler for one message at a time, so these need no lock.
    private byte[]? lastUnidentified;
    private long unidentifiedRepeats;
    private readonly Dictionary<string, (DateTimeOffset At, Guid? Boot)> lastStatus = [];

    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        var factory = new MqttClientFactory();
        var brokerHost = configuration["Mqtt:Host"] ?? "127.0.0.1";
        var brokerPort = configuration.GetValue("Mqtt:Port", 1883);
        var tls = configuration.GetValue("Mqtt:Tls", false);
        var username = configuration["Mqtt:Username"];
        var passwordFile = configuration["Mqtt:PasswordFile"];
        var password = string.IsNullOrEmpty(passwordFile) ? configuration["Mqtt:Password"] : File.ReadAllText(passwordFile).TrimEnd('\r','\n');
        if (!tls && brokerHost is not ("127.0.0.1" or "localhost"))
            throw new InvalidOperationException("Non-loopback MQTT requires TLS.");
        if (tls && (string.IsNullOrEmpty(username) || string.IsNullOrEmpty(password)))
            throw new InvalidOperationException("TLS MQTT requires credentials.");
        var optionsBuilder = new MqttClientOptionsBuilder()
            .WithClientId("home-climate-collector")
            .WithTcpServer(brokerHost, brokerPort)
            .WithCleanSession(false)
            .WithTimeout(TimeSpan.FromSeconds(5));
        if (!string.IsNullOrEmpty(username)) optionsBuilder.WithCredentials(username, password);
        if (tls) optionsBuilder.WithTlsOptions(options => {
            options.UseTls().WithTargetHost(brokerHost);
            var caFile = configuration["Mqtt:CaFile"];
            if (!string.IsNullOrEmpty(caFile)) {
                var roots = new X509Certificate2Collection();
                roots.ImportFromPemFile(caFile);
                options.WithTrustChain(roots);
            }
        }); // Default chain and hostname verification remain enabled.
        var connectionOptions = optionsBuilder.Build();
        var subscribeOptions = factory.CreateSubscribeOptionsBuilder()
            .WithTopicFilter(filter => filter.WithTopic(Topic).WithAtLeastOnceQoS())
            .WithTopicFilter(filter => filter.WithTopic(StatusTopic).WithAtMostOnceQoS())
            .Build();

        while (!stoppingToken.IsCancellationRequested)
        {
            using var client = factory.CreateMqttClient();
            var reconnectRequested = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
            client.ApplicationMessageReceivedAsync += args => HandleMessageAsync(client, args, reconnectRequested, stoppingToken);

            try
            {
                await client.ConnectAsync(connectionOptions, stoppingToken);
                await client.SubscribeAsync(subscribeOptions, stoppingToken);
                logger.LogInformation("Subscribed to {Topic} on {BrokerHost}:{BrokerPort} TLS={Tls}", Topic, brokerHost, brokerPort,tls);

                while (client.IsConnected && !reconnectRequested.Task.IsCompleted && !stoppingToken.IsCancellationRequested)
                {
                    await Task.Delay(TimeSpan.FromSeconds(1), stoppingToken);
                }

                if (!stoppingToken.IsCancellationRequested)
                {
                    logger.LogWarning("MQTT connection or raw event write failed. Reconnecting in {DelaySeconds} seconds", RetryDelay.TotalSeconds);
                }
            }
            catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
            {
                break;
            }
            catch (Exception exception)
            {
                logger.LogWarning(exception, "MQTT connection failed. Reconnecting in {DelaySeconds} seconds", RetryDelay.TotalSeconds);
            }
            finally
            {
                if (client.IsConnected)
                {
                    try
                    {
                        await client.DisconnectAsync();
                    }
                    catch (Exception exception)
                    {
                        logger.LogWarning(exception, "MQTT disconnect failed");
                    }
                }
            }

            try
            {
                await Task.Delay(RetryDelay, stoppingToken);
            }
            catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
            {
                break;
            }
        }
    }

    private async Task HandleMessageAsync(
        IMqttClient client,
        MqttApplicationMessageReceivedEventArgs args,
        TaskCompletionSource<bool> reconnectRequested,
        CancellationToken stoppingToken)
    {
        args.AutoAcknowledge = false;
        var topic = args.ApplicationMessage.Topic;
        var receivedAt = DateTimeOffset.UtcNow;
        var rawPayload = args.ApplicationMessage.Payload.ToArray();

        if (topic == StatusTopic)
        {
            await StoreStatusAsync(rawPayload, receivedAt, stoppingToken);
            await args.AcknowledgeAsync(stoppingToken);
            return;
        }

        var reading = ReadingCheck.Of(rawPayload);
        if (!reading.CanConfirm && lastUnidentified is not null && rawPayload.AsSpan().SequenceEqual(lastUnidentified))
        {
            // The device keeps what is never confirmed and sends it again: count it, store it once.
            if (++unidentifiedRepeats is 10 or 100 or 1000 || unidentifiedRepeats % 10000 == 0)
            {
                logger.LogError("The same unidentifiable message arrived {Count} more times; readings behind it are waiting on the device", unidentifiedRepeats);
            }
            await args.AcknowledgeAsync(stoppingToken);
            return;
        }

        try
        {
            var ingestId = await store.InsertAsync(new RawSensorEvent(topic, receivedAt, rawPayload, reading), stoppingToken);
            if (reading.CanConfirm)
            {
                await ConfirmStoredAsync(client, topic, reading, stoppingToken);
            }
            else
            {
                lastUnidentified = rawPayload;
                unidentifiedRepeats = 0;
            }
            await args.AcknowledgeAsync(stoppingToken);

            if (!reading.IsValid)
            {
                logger.LogWarning(
                    "Raw event {IngestId} stored as {QualityStatus}, {Confirmation}: {Problem}",
                    ingestId, reading.QualityStatus, reading.CanConfirm ? "confirmed to the device" : "NOT confirmed, the device keeps it", reading.Problem);
                return;
            }

            logger.LogInformation(
                "Raw event {IngestId} stored:\n  device_id={DeviceId}\n  sequence={Sequence}\n  event_time={EventTime:O}\n  received_at={ReceivedAt:O}\n  temperature={Temperature:F1}\n  humidity={Humidity:F1}",
                ingestId,
                reading.DeviceId,
                reading.Sequence,
                reading.EventTime,
                receivedAt,
                reading.Temperature,
                reading.Humidity);
        }
        catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
        {
            // Leave the message unacknowledged while the worker is stopping.
        }
        catch (Exception exception)
        {
            // Whatever the database error is, nothing is confirmed: the device sends the reading again.
            logger.LogError(
                exception, "Raw event write or acknowledgement failed on {Topic}, SQLSTATE {SqlState}; not confirmed",
                topic, (exception as PostgresException)?.SqlState ?? "none");
            reconnectRequested.TrySetResult(true);
        }
    }

    // Once a minute and after every start of the device. A failure here must not touch the readings.
    private async Task StoreStatusAsync(byte[] payload, DateTimeOffset receivedAt, CancellationToken stoppingToken)
    {
        try
        {
            using var document = JsonDocument.Parse(payload);
            var deviceId = document.RootElement.GetProperty("device_id").GetString() ?? throw new JsonException("device_id is null.");
            Guid? bootId = Guid.TryParseExact(document.RootElement.GetProperty("boot_id").GetString(), "N", out var id) ? id : null;
            if (lastStatus.TryGetValue(deviceId, out var last) && last.Boot == bootId && receivedAt - last.At < StatusInterval) return;
            lastStatus[deviceId] = (receivedAt, bootId); // Also after a failure, so that it is tried once a minute.
            await store.InsertStatusAsync(deviceId, receivedAt, bootId, document.RootElement.GetRawText(), stoppingToken);
        }
        catch (OperationCanceledException) when (stoppingToken.IsCancellationRequested)
        {
        }
        catch (Exception exception)
        {
            logger.LogWarning("Device status not stored: {Problem}", exception.Message);
        }
    }

    // The device deletes its copy only after this message, so it must follow the INSERT.
    // If it is lost, the device sends the reading again and the raw table keeps both rows.
    private static Task ConfirmStoredAsync(
        IMqttClient client, string topic, ReadingCheck reading, CancellationToken stoppingToken) =>
        client.PublishAsync(
            new MqttApplicationMessageBuilder()
                .WithTopic(topic + "/ack")
                .WithPayload(JsonSerializer.SerializeToUtf8Bytes(new { boot_id = reading.BootId!.Value.ToString("N"), sequence = reading.Sequence }))
                .Build(),
            stoppingToken);
}
