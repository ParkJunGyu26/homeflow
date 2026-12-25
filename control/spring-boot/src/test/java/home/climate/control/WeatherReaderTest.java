package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.time.Instant;
import java.util.*;
import org.junit.jupiter.api.Test;

class WeatherReaderTest {
    final Instant now=Instant.parse("2026-10-11T08:20:00Z");
    final Instant expected=Instant.parse("2026-10-11T08:00:00Z");
    Map<String,Object> observation(String base) {
        Map<String,Object> value=new LinkedHashMap<>();
        value.put("observedAt",base); value.put("fetchedAt","2026-10-11T08:15:00Z");
        value.put("temperature",0.0); value.put("humidity",null); value.put("qualityStatus","MISSING_VALUES");
        return value;
    }
    Map<String,Object> fetch(String status) {
        return Map.of("status",status,"receivedAt","2026-10-11T08:16:00Z");
    }
    @Test void latestFailureKeepsPriorObservationAndMissingRemainsNull() {
        var original=observation("2026-10-11T08:00:00Z");
        var result=WeatherReader.summarize(original,fetch("HTTP_ERROR"),now,expected);
        assertEquals("RECENT",result.get("status"));
        assertEquals("LAST_FETCH_FAILED",result.get("collectionStatus"));
        var stored=(Map<?,?>)result.get("observation");
        assertEquals(0.0,stored.get("temperature")); assertNull(stored.get("humidity"));
        assertEquals(1200L,stored.get("baseAgeSeconds")); assertEquals(300L,stored.get("fetchAgeSeconds"));
        assertFalse(original.containsKey("baseAgeSeconds"));
    }
    @Test void successfulLatestFetchDoesNotReportHistoricalFailureAndOldBaseIsSeparate() {
        var result=WeatherReader.summarize(observation("2026-10-11T07:00:00Z"),fetch("FETCHED"),now,expected);
        assertEquals("STALE",result.get("status"));
        assertEquals("LAST_FETCH_SUCCEEDED",result.get("collectionStatus"));
        assertEquals("CLOCK_SUSPECT",WeatherReader.summarize(observation("2026-10-11T09:00:00Z"),fetch("FETCHED"),now,expected).get("status"));
    }
    @Test void noObservationOrFetchIsNotZeroOrSuccess() {
        var result=WeatherReader.summarize(null,null,now,expected);
        assertEquals("NO_DATA",result.get("status")); assertEquals("NO_FETCH",result.get("collectionStatus"));
        assertNull(result.get("observation")); assertNull(result.get("lastFetch"));
    }
    @Test void databaseErrorReturnsNoCredentialsAndDoesNotPreventOtherStatusReaders() {
        var reader=new WeatherReader("jdbc:unsupported:never-connect","private-user","private-password",
                "KMA_ULTRA_SRT_NCST","test-region",60,127,15);
        var result=reader.latest();
        assertEquals("UNAVAILABLE",result.get("status")); assertEquals("UNKNOWN",result.get("collectionStatus"));
        assertFalse(result.toString().contains("private-password"));
        assertFalse(result.toString().contains("jdbc:"));
    }
}
