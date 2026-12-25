package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.sql.*;
import java.time.*;
import java.util.*;
import org.junit.jupiter.api.*;
import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable;

/** Opt-in. Runs only against an empty temporary database on 127.0.0.1 that has database/001, 004 and 005. */
@EnabledIfEnvironmentVariable(named="HC_TEMP_DB_URL",matches="jdbc:postgresql://127\\.0\\.0\\.1:.*")
class SensorReaderDatabaseTest {
    static final String DEVICE="test-device", URL=System.getenv("HC_TEMP_DB_URL");
    final SensorReader reader=new SensorReader(URL,"postgres","",DEVICE);
    final UUID boot=UUID.randomUUID();
    Connection db;
    long sequence;

    @BeforeEach void empty() throws Exception {
        db=DriverManager.getConnection(URL,"postgres","");
        try (var rs=db.createStatement().executeQuery("SELECT count(*) FROM iot.raw_sensor_event WHERE device_id <> '"+DEVICE+"'")) {
            rs.next(); assertEquals(0,rs.getInt(1),"This database has other data. Use an empty temporary one.");
        }
        db.createStatement().execute("TRUNCATE iot.raw_sensor_event, iot.device_status_log");
    }
    @AfterEach void close() throws Exception { db.close(); }

    void store(UUID boot,long sequence,Instant measured,Instant received,double temperature,String clock) throws Exception {
        try (var insert=db.prepareStatement("""
            INSERT INTO iot.raw_sensor_event (mqtt_topic,received_at,raw_payload,quality_status,device_id,boot_id,sequence,event_time,temperature,humidity,clock_state)
            VALUES ('t',?,'\\x7b7d','VALID',?,?,?,?,?,50,?)""")) {
            insert.setObject(1,received.atOffset(ZoneOffset.UTC)); insert.setString(2,DEVICE); insert.setObject(3,boot);
            insert.setLong(4,sequence); insert.setObject(5,measured.atOffset(ZoneOffset.UTC)); insert.setDouble(6,temperature); insert.setString(7,clock);
            insert.executeUpdate();
        }
    }
    void live(Instant measured,double temperature) throws Exception { store(boot,++sequence,measured,measured.plusMillis(300),temperature,"SYNCED"); }
    static Map<?,?> day(Map<String,Object> health) { return (Map<?,?>)health.get("lastDay"); }

    @Test void emptyDatabaseIsNotZeroDegrees() {
        var latest=reader.latest();
        assertEquals("NO_DATA",latest.get("status")); assertFalse(latest.containsKey("temperature"));
        assertEquals("OK",reader.health().get("status")); assertNull(reader.health().get("device"));
    }
    @Test void oldReadingsArrivingNowAreABacklogNotTheCurrentValue() throws Exception {
        Instant now=Instant.now();
        for (int i=0;i<1200;i++) store(boot,++sequence,now.minusSeconds(60L*(1300-i)),now.minusMillis(1200-i),10+i/100.0,"SYNCED");
        var latest=reader.latest();
        assertEquals("BACKLOG",latest.get("status")); assertTrue((long)latest.get("eventAgeSeconds")>6000);
        assertTrue((long)latest.get("ageSeconds")<10);
        live(now,21.5); latest=reader.latest();
        assertEquals("RECENT",latest.get("status")); assertEquals("SYNCED",latest.get("timeQuality"));
        // A late copy of an old reading is the newest row, but not the newest measurement.
        store(boot,3,now.minusSeconds(60*1298),now,10.02,"SYNCED");
        assertEquals("21.5",reader.latest().get("temperature").toString().replaceAll("0+$",""));
        assertEquals(1200L,day(reader.health()).get("recovered_readings"),"The copy is a duplicate, not another recovered reading."); assertEquals(1L,day(reader.health()).get("duplicates"));
    }
    @Test void silenceIsStale() throws Exception {
        live(Instant.now().minusSeconds(181),20);
        assertEquals("STALE",reader.latest().get("status"));
    }
    @Test void unknownAndFutureTimesAreNeverTheLatestValue() throws Exception {
        Instant now=Instant.now();
        live(now.minusSeconds(60),20);
        store(UUID.randomUUID(),1,Instant.ofEpochSecond(4500),now,30,"UNKNOWN");
        store(boot,99,now.plusSeconds(3600),now,40,"SYNCED");
        var latest=reader.latest();
        assertEquals(20,((Number)latest.get("temperature")).intValue()); assertEquals("RECENT",latest.get("status"));
        assertEquals(1L,day(reader.health()).get("without_time"));
        store(boot,100,Instant.ofEpochSecond(60),now,30,"UNKNOWN");
        assertEquals(true,reader.latest().get("latestWithoutTime"));
    }
    @Test void healthCountsGapsRestartsDuplicatesAndQuarantine() throws Exception {
        Instant start=Instant.now().minusSeconds(3600);
        for (int i=0;i<20;i++) live(start.plusSeconds(60L*i),20);
        UUID second=UUID.randomUUID();
        for (int i=0;i<20;i++) store(second,i+1,start.plusSeconds(60L*(i+25)),start.plusSeconds(60L*(i+25)+1),20,"SYNCED");
        store(second,5,start.plusSeconds(60L*29),start.plusSeconds(60L*29+9),20,"SYNCED");   // a repeated copy
        store(second,6,start.plusSeconds(60L*30),start.plusSeconds(60L*30+9),25,"SYNCED");   // same identity, other value
        store(second,7,Instant.ofEpochSecond(4000),start.plusSeconds(60L*31+9),20,"UNKNOWN"); // the same value, sent without its time
        try (var bad=db.createStatement()) {
            bad.execute("INSERT INTO iot.raw_sensor_event (mqtt_topic,received_at,raw_payload,quality_status,parse_error) VALUES ('t',now(),'\\x00','INVALID_JSON','x'),('t',now(),'\\x00','INVALID_DATA','x')");
            bad.execute("INSERT INTO iot.device_status_log (device_id,received_at,payload) VALUES ('"+DEVICE+"',now(),'{\"boot_total\":3,\"stored_readings\":7,\"storage_capacity\":44577,\"wifi_password\":\"never\"}')");
        }
        var health=reader.health(); var day=day(health);
        assertEquals("OK",health.get("status")); assertEquals(true,health.get("deviceConnected"));
        assertEquals(40L,day.get("readings")); assertEquals(3L,day.get("duplicates")); assertEquals(1L,day.get("conflicts"));
        assertEquals(1L,day.get("restarts")); assertEquals(1L,day.get("gaps")); assertEquals(360L,day.get("longest_gap_seconds"));
        assertEquals(2L,day.get("quarantined"));
        assertTrue((long)day.get("since_last_seconds")>=950 && (long)day.get("since_last_seconds")<1000); // silent since then, not "no gap"
        try (var view=db.createStatement(); var rs=view.executeQuery("SELECT identity, count(*) FROM iot.reading GROUP BY 1 ORDER BY 1")) {
            rs.next(); assertEquals("CONFLICT",rs.getString(1)); assertEquals(1,rs.getInt(2)); rs.next(); assertEquals(39,rs.getInt(2));
        }
        assertEquals(Set.of("boot_total","stored_readings","storage_capacity"),((Map<?,?>)health.get("device")).keySet());
    }
}
