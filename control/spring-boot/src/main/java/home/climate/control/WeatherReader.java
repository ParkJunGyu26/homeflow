package home.climate.control;

import java.sql.*;
import java.time.*;
import java.time.temporal.ChronoUnit;
import java.util.*;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Component;

/** Reads stored observations only. Never holds an API key or calls a weather provider. */
@Component
class WeatherReader {
    private final String url, user, password, source, region;
    private final int nx, ny, delayMinutes;

    WeatherReader(@Value("${control.db.url}") String url, @Value("${control.db.user}") String user,
                  @Value("${control.db.password}") String password,
                  @Value("${control.weather.source}") String source,
                  @Value("${control.weather.region}") String region,
                  @Value("${control.weather.nx}") int nx, @Value("${control.weather.ny}") int ny,
                  @Value("${control.weather.availability-delay-minutes}") int delayMinutes) {
        if (nx < 1 || nx > 149 || ny < 1 || ny > 253 || delayMinutes < 10 || delayMinutes > 59)
            throw new IllegalArgumentException("날씨 격자 또는 자료 제공 지연 설정을 확인하세요");
        this.url=url; this.user=user; this.password=password; this.source=source; this.region=region;
        this.nx=nx; this.ny=ny; this.delayMinutes=delayMinutes;
    }

    Map<String,Object> latest() {
        Instant checkedAt=Instant.now();
        Map<String,Object> result=new LinkedHashMap<>();
        result.put("source", source); result.put("region", region); result.put("nx", nx); result.put("ny", ny);
        result.put("checkedAt", checkedAt.toString());
        result.put("availabilityDelayMinutes", delayMinutes);
        // The scheduled collector accepts one hourly base after its configured availability delay.
        Instant expectedBase=checkedAt.minus(delayMinutes, ChronoUnit.MINUTES).truncatedTo(ChronoUnit.HOURS);
        result.put("expectedBaseAt", expectedBase.toString());
        Properties properties=new Properties();
        properties.setProperty("user",user); properties.setProperty("password",password);
        properties.setProperty("connectTimeout","3"); properties.setProperty("socketTimeout","3");
        try (Connection connection=DriverManager.getConnection(url,properties)) {
            connection.setReadOnly(true);
            connection.setTransactionIsolation(Connection.TRANSACTION_REPEATABLE_READ);
            connection.setAutoCommit(false);
            Map<String,Object> observation=null, fetch=null;
            try (PreparedStatement query=connection.prepareStatement("""
                SELECT o.observation_id,o.observed_at,o.temperature,o.humidity,o.quality_status,
                       f.received_at AS fetched_at
                FROM weather.observation o JOIN weather.api_fetch f ON f.fetch_id=o.first_fetch_id
                WHERE o.source=? AND o.nx=? AND o.ny=?
                ORDER BY o.observed_at DESC LIMIT 1
                """)) {
                bind(query);
                try (ResultSet row=query.executeQuery()) {
                    if (row.next()) {
                        observation=new LinkedHashMap<>();
                        observation.put("observationId",row.getLong("observation_id"));
                        observation.put("temperature",row.getObject("temperature"));
                        observation.put("humidity",row.getObject("humidity"));
                        observation.put("qualityStatus",row.getString("quality_status"));
                        observation.put("observedAt",time(row,"observed_at"));
                        observation.put("fetchedAt",time(row,"fetched_at"));
                    }
                }
            }
            try (PreparedStatement query=connection.prepareStatement("""
                SELECT fetch_id,requested_base_at,requested_at,received_at,status,http_status,result_code
                FROM weather.api_fetch WHERE source=? AND nx=? AND ny=?
                ORDER BY fetch_id DESC LIMIT 1
                """)) {
                bind(query);
                try (ResultSet row=query.executeQuery()) {
                    if (row.next()) {
                        fetch=new LinkedHashMap<>();
                        fetch.put("fetchId",row.getLong("fetch_id"));
                        fetch.put("requestedBaseAt",time(row,"requested_base_at"));
                        fetch.put("requestedAt",time(row,"requested_at"));
                        fetch.put("receivedAt",time(row,"received_at"));
                        fetch.put("status",row.getString("status"));
                        fetch.put("httpStatus",row.getObject("http_status"));
                        // Do not expose raw responses, endpoints, local paths or arbitrary error text.
                        String code=row.getString("result_code");
                        fetch.put("resultCode",code!=null && code.matches("[A-Za-z0-9_-]{1,32}") ? code : null);
                    }
                }
            }
            result.putAll(summarize(observation,fetch,checkedAt,expectedBase));
        } catch (SQLException error) {
            result.put("status","UNAVAILABLE"); result.put("collectionStatus","UNKNOWN");
            result.put("observation",null); result.put("lastFetch",null);
        }
        return result;
    }

    private void bind(PreparedStatement query) throws SQLException {
        query.setString(1,source); query.setInt(2,nx); query.setInt(3,ny); query.setQueryTimeout(3);
    }
    private static String time(ResultSet row,String column) throws SQLException {
        OffsetDateTime value=row.getObject(column,OffsetDateTime.class);
        return value==null ? null : value.toInstant().toString();
    }
    static Map<String,Object> summarize(Map<String,Object> observation,Map<String,Object> fetch,
                                        Instant checkedAt,Instant expectedBase) {
        Map<String,Object> result=new LinkedHashMap<>();
        if (observation!=null) {
            observation=new LinkedHashMap<>(observation);
            Instant base=Instant.parse((String)observation.get("observedAt"));
            observation.put("baseAgeSeconds",Duration.between(base,checkedAt).getSeconds());
            observation.put("fetchAgeSeconds",Duration.between(Instant.parse((String)observation.get("fetchedAt")),checkedAt).getSeconds());
            result.put("status",base.isAfter(checkedAt) ? "CLOCK_SUSPECT" : base.isBefore(expectedBase) ? "STALE" : "RECENT");
        } else result.put("status","NO_DATA");
        if (fetch!=null) {
            fetch=new LinkedHashMap<>(fetch);
            fetch.put("ageSeconds",Duration.between(Instant.parse((String)fetch.get("receivedAt")),checkedAt).getSeconds());
        }
        result.put("observation",observation); result.put("lastFetch",fetch);
        result.put("collectionStatus",fetch==null ? "NO_FETCH" : "FETCHED".equals(fetch.get("status")) ? "LAST_FETCH_SUCCEEDED" : "LAST_FETCH_FAILED");
        return result;
    }
}
