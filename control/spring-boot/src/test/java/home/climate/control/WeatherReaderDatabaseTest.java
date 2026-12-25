package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.util.Map;
import java.nio.file.*;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable;
import tools.jackson.databind.json.JsonMapper;

/** Opt-in production SELECTs only. No Spring context, command store, MQTT or provider HTTP. */
@EnabledIfEnvironmentVariable(named="HC_READ_DB_TEST",matches="true")
class WeatherReaderDatabaseTest {
    @Test void readStoredIndoorAndOutdoorWithCurrentApiCredentials() throws Exception {
        String url=System.getenv("HC_READ_DB_URL"),user=System.getenv("HC_READ_DB_USER"),password=System.getenv("HC_READ_DB_PASSWORD");
        var weather=new WeatherReader(url,user,password,"KMA_ULTRA_SRT_NCST","우리 동네 대표 격자",60,127,15).latest();
        var sensor=new SensorReader(url,user,password,"livingroom-esp32-01").latest();
        assertNotEquals("UNAVAILABLE",weather.get("status"),"Weather SELECT failed (check read grants)");
        assertNotEquals("UNAVAILABLE",sensor.get("status"),"Indoor SELECT failed");
        assertNotNull(weather.get("observation")); assertNotNull(weather.get("lastFetch"));
        assertNotNull(sensor.get("event_time")); assertNotNull(sensor.get("received_at"));
        Path evidence=Path.of(System.getenv("HC_READ_DB_OUTPUT"));
        Files.createDirectories(evidence.getParent());
        Files.writeString(evidence,JsonMapper.builder().findAndAddModules().build().writeValueAsString(Map.of("sensor",sensor,"weather",weather)));
    }
}
