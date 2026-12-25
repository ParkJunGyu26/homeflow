package home.climate.control;

import java.sql.*;
import java.time.*;
import java.util.*;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Component;
import tools.jackson.databind.json.JsonMapper;

@Component
class SensorReader {
    private static final int FRESH_SECONDS = 180;
    private static final JsonMapper JSON = JsonMapper.builder().build();
    // Only these fields of the device report leave the server.
    private static final List<String> REPORTED = List.of("firmware", "uptime_s", "rssi", "boot_total", "boot_log",
        "reset_reason", "stored_readings", "storage_capacity", "dropped_readings", "unreadable_slots", "ack_retries",
        "mqtt_connections", "clock_valid", "clock_synced_at");
    private final String url, user, password, device;
    SensorReader(@Value("${control.db.url}") String url, @Value("${control.db.user}") String user,
                 @Value("${control.db.password}") String password, @Value("${control.device-id}") String device) {
        this.url = url; this.user = user; this.password = password; this.device = device;
    }
    // Seconds since boot are stored as 1970; such a reading has no known time and is never "latest".
    private static final String LATEST = """
        SELECT ingest_id, sequence, event_time, received_at, created_at, temperature, humidity,
               coalesce(clock_state, 'UNVERIFIED') AS time_quality
        FROM iot.raw_sensor_event
        WHERE device_id = ? AND quality_status = 'VALID'
          AND event_time >= to_timestamp(1700000000) AND event_time <= received_at + interval '5 seconds'
        ORDER BY event_time DESC, ingest_id LIMIT 1
        """;

    // One scan of what arrived in 24 hours. Measured while the server was off, but received since, counts too.
    private static final String LAST_DAY = """
        WITH day AS (
            SELECT ingest_id, boot_id, sequence, event_time, received_at, temperature, humidity,
                   event_time >= to_timestamp(1700000000) AS dated
            FROM iot.raw_sensor_event
            WHERE device_id = ? AND quality_status = 'VALID' AND received_at >= now() - interval '24 hours'
        ), identity AS (
            SELECT count(*) AS copies,
                   min(event_time) FILTER (WHERE dated) <> max(event_time) FILTER (WHERE dated) OR min(temperature) <> max(temperature)
                       OR min(humidity) <> max(humidity) AS conflict
            FROM day WHERE boot_id IS NOT NULL GROUP BY boot_id, sequence
        ), step AS (
            SELECT extract(epoch FROM event_time - lag(event_time) OVER (ORDER BY event_time)) AS seconds
            FROM (SELECT DISTINCT event_time FROM day
                  WHERE dated AND event_time >= now() - interval '24 hours' AND event_time <= received_at + interval '5 seconds') t
        ), late AS (
            SELECT boot_id, sequence, received_at, sum(new_group) OVER (ORDER BY ingest_id) AS recovery
            FROM (SELECT ingest_id, boot_id, sequence, received_at,
                         CASE WHEN received_at - lag(received_at) OVER (ORDER BY ingest_id) < interval '10 minutes'
                              THEN 0 ELSE 1 END AS new_group
                  FROM day WHERE NOT dated OR received_at - event_time > interval '180 seconds') t
        ), last_recovery AS (
            SELECT count(DISTINCT (boot_id, sequence)) AS readings, extract(epoch FROM max(received_at) - min(received_at)) AS seconds,
                   max(received_at) AS finished_at
            FROM late GROUP BY recovery ORDER BY recovery DESC LIMIT 1
        )
        SELECT (SELECT count(*) FROM identity) AS readings,
               (SELECT coalesce(sum(copies - 1), 0) FROM identity) AS duplicates,
               (SELECT count(*) FILTER (WHERE conflict) FROM identity) AS conflicts,
               (SELECT count(*) FILTER (WHERE NOT dated) FROM day) AS without_time,
               (SELECT greatest(count(DISTINCT boot_id) - 1, 0) FROM day) AS restarts,
               (SELECT count(*) FILTER (WHERE seconds > 90) FROM step) AS gaps,
               (SELECT coalesce(max(seconds) FILTER (WHERE seconds > 90), 0) FROM step) AS longest_gap_seconds,
               (SELECT extract(epoch FROM now() - max(event_time)) FROM day
                WHERE dated AND event_time <= received_at + interval '5 seconds') AS since_last_seconds,
               (SELECT count(*) FROM iot.raw_sensor_event
                WHERE quality_status <> 'VALID' AND received_at >= now() - interval '24 hours') AS quarantined,
               r.readings AS recovered_readings, r.seconds AS recovery_seconds, r.finished_at AS recovery_finished_at
        FROM (SELECT 1) one LEFT JOIN last_recovery r ON true
        """;

    private Connection open() throws SQLException {
        Properties properties = new Properties();
        properties.setProperty("user", user); properties.setProperty("password", password);
        properties.setProperty("connectTimeout", "3"); properties.setProperty("socketTimeout", "3");
        Connection connection = DriverManager.getConnection(url, properties);
        try {
            // This connection has no write responsibility. No SQL migrations or schema creation.
            connection.setReadOnly(true);
            connection.setTransactionIsolation(Connection.TRANSACTION_REPEATABLE_READ);
            connection.setAutoCommit(false);
            return connection;
        } catch (SQLException ex) { connection.close(); throw ex; }
    }

    /** RECENT, BACKLOG (old readings are still arriving) or STALE. Decided by the time of measurement, not of arrival. */
    static String freshness(Instant measured, Instant lastReceived, Instant now) {
        if (!measured.isBefore(now.minusSeconds(FRESH_SECONDS))) return "RECENT";
        return lastReceived.isBefore(now.minusSeconds(FRESH_SECONDS)) ? "STALE" : "BACKLOG";
    }

    Map<String, Object> latest() {
        Map<String, Object> result = new LinkedHashMap<>();
        result.put("deviceId", device);
        Instant checkedAt = Instant.now();
        result.put("checkedAt", checkedAt.toString());
        try (Connection connection = open()) {
            Instant lastReceived = null;
            try (PreparedStatement query = connection.prepareStatement("""
                SELECT received_at, quality_status, event_time < to_timestamp(1700000000) AS without_time
                FROM iot.raw_sensor_event WHERE device_id = ? ORDER BY ingest_id DESC LIMIT 1
                """)) {
                query.setString(1, device); query.setQueryTimeout(3);
                try (ResultSet rs = query.executeQuery()) {
                    if (rs.next()) {
                        String quality = rs.getString("quality_status");
                        lastReceived = instant(rs, "received_at");
                        result.put("latestQualityStatus", quality);
                        result.put("latestReceivedAt", lastReceived.toString());
                        result.put("latestWithoutTime", rs.getBoolean("without_time"));
                        result.put("collectionStatus", "VALID".equals(quality) ? "LATEST_VALID" : "LATEST_INVALID");
                    } else result.put("collectionStatus", "NO_DATA");
                }
            }
            try (PreparedStatement query = connection.prepareStatement(LATEST)) {
                query.setString(1, device); query.setQueryTimeout(3);
                try (ResultSet rs = query.executeQuery()) {
                    if (!rs.next()) { result.put("status", "NO_DATA"); return result; }
                    Instant received = instant(rs, "received_at"), event = instant(rs, "event_time");
                    result.put("ingestId", rs.getLong("ingest_id")); result.put("sequence", rs.getObject("sequence"));
                    result.put("temperature", rs.getBigDecimal("temperature")); result.put("humidity", rs.getBigDecimal("humidity"));
                    result.put("event_time", event.toString()); result.put("received_at", received.toString());
                    result.put("created_at", instant(rs, "created_at").toString());
                    result.put("timeQuality", rs.getString("time_quality"));
                    result.put("ageSeconds", Duration.between(received, checkedAt).getSeconds());
                    result.put("eventAgeSeconds", Duration.between(event, checkedAt).getSeconds());
                    result.put("status", freshness(event, lastReceived, checkedAt));
                }
            }
        } catch (SQLException ex) {
            result.clear(); result.put("deviceId", device); result.put("checkedAt", checkedAt.toString());
            result.put("status", "UNAVAILABLE"); // No credentials/connection string in HTTP errors.
            result.put("collectionStatus", "UNKNOWN");
        }
        return result;
    }

    /** What the device last reported about itself, and what the stored readings show for 24 hours. */
    Map<String, Object> health() {
        Map<String, Object> result = new LinkedHashMap<>();
        Instant checkedAt = Instant.now();
        result.put("checkedAt", checkedAt.toString());
        try (Connection connection = open()) {
            try (PreparedStatement query = connection.prepareStatement("""
                SELECT received_at, payload::text AS payload FROM iot.device_status_log
                WHERE device_id = ? ORDER BY received_at DESC LIMIT 1
                """)) {
                query.setString(1, device); query.setQueryTimeout(3);
                try (ResultSet rs = query.executeQuery()) {
                    if (rs.next()) {
                        Instant received = instant(rs, "received_at");
                        result.put("deviceReportedAt", received.toString());
                        result.put("deviceConnected", !received.isBefore(checkedAt.minusSeconds(FRESH_SECONDS)));
                        Map<?, ?> payload = JSON.readValue(rs.getString("payload"), Map.class);
                        Map<String, Object> report = new LinkedHashMap<>();
                        for (String key : REPORTED) if (payload.get(key) != null) report.put(key, payload.get(key));
                        result.put("device", report);
                    }
                }
            }
            try (PreparedStatement query = connection.prepareStatement(LAST_DAY)) {
                query.setString(1, device); query.setQueryTimeout(3);
                try (ResultSet rs = query.executeQuery()) {
                    rs.next();
                    Map<String, Object> day = new LinkedHashMap<>();
                    for (String column : List.of("readings", "duplicates", "conflicts", "without_time", "restarts", "gaps",
                            "longest_gap_seconds", "quarantined"))
                        day.put(column, rs.getLong(column));
                    if (rs.getObject("since_last_seconds") != null) day.put("since_last_seconds", rs.getLong("since_last_seconds"));
                    if (rs.getObject("recovered_readings") != null) {
                        day.put("recovered_readings", rs.getLong("recovered_readings"));
                        day.put("recovery_seconds", rs.getLong("recovery_seconds"));
                        day.put("recovery_finished_at", instant(rs, "recovery_finished_at").toString());
                    }
                    result.put("lastDay", day);
                }
            }
            result.put("status", "OK");
        } catch (SQLException | RuntimeException ex) {
            result.clear(); result.put("checkedAt", checkedAt.toString()); result.put("status", "UNAVAILABLE");
        }
        return result;
    }

    private static Instant instant(ResultSet rs, String column) throws SQLException {
        return rs.getObject(column, OffsetDateTime.class).toInstant();
    }
}
