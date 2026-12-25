package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.sql.*;
import java.time.*;
import java.util.*;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable;

/** Opt-in live device + PostgreSQL verification. Transport hardwired to dry-run.
 * No HTTP physical-command endpoint or Serial IR command is used.
 */
class DeviceMqttIntegrationTest {
    @Test @EnabledIfEnvironmentVariable(named="RUN_DEVICE_MQTT_TESTS",matches="1")
    void realDeviceValidationAndDurableControlHistoryWithoutInfrared()throws Exception {
        String url=System.getenv("TEST_DB_URL"),user=System.getenv("TEST_DB_USER"),password=System.getenv("TEST_DB_PASSWORD");
        UUID first;
        var store=new JdbcCommandStore(url,user,password);
        var transport=new MqttTransport(store,"tcp://127.0.0.1:1883","","","","livingroom-esp32-01","home/livingroom/ac",true);
        try {
            assertThrows(SQLException.class,()->new JdbcCommandStore(url,user,password));
            transport.start();long deadline=System.nanoTime()+30_000_000_000L;
            while(!Boolean.TRUE.equals(transport.status().get("ready"))&&System.nanoTime()<deadline)Thread.sleep(100);
            assertTrue(Boolean.TRUE.equals(transport.status().get("ready")));
            var service=new CommandService(store,transport);
            first=service.issue("OFF").id();var command=service.execute(first);
            assertTrue(command.validationOnly);assertEquals("DEVICE_VALIDATED_NO_IR",command.status);
            assertEquals("MQTT",command.esp32.transport());assertNull(command.esp32.writeStartedAt());
            assertFalse(command.esp32.matchingCapture());assertTrue(command.observations.isEmpty());
            assertTrue(command.esp32.begin().isEmpty());assertTrue(command.esp32.end().isEmpty());
            assertTrue(command.esp32.deviceResults().stream().anyMatch(r->r.contains("DRY_RUN_ACCEPTED_NO_IR")));
            long resultCount=countResults(url,user,password,first);assertEquals(1,resultCount);
            service.execute(first);Thread.sleep(200);assertEquals(resultCount,countResults(url,user,password,first));
            // No synthetic USER_REPORT: only a clearly sourced, UNKNOWN validation note.
            command.observations.add(new CommandJournal.Observation("UNKNOWN","자동 검증: 실제 IR 송신 및 에어컨 동작 확인 없음",Instant.now(),"LOCAL_VALIDATION"));
            store.save(command);store.save(command);assertEquals(1,countObservations(url,user,password,first));
            // Saving the imported source must not duplicate its existing user report.
            var imported=store.get(UUID.fromString("a9327f29-884a-4234-a8b4-f6a3ad66c71b"));
            if(imported!=null){store.save(imported);assertEquals(1,countObservations(url,user,password,imported.id));}
            Thread.sleep(5100);
            var fan=service.execute(service.issue("FAN_ON").id());assertEquals("DEVICE_VALIDATED_NO_IR",fan.status);assertTrue(fan.validationOnly);
        } finally {transport.close();store.close();}
        var reopened=new JdbcCommandStore(url,user,password);
        try {
            IrTransport failIfSent=new IrTransport(){public Map<String,Object> status(){return Map.of("ready",false);}public Evidence send(String a,Instant e){throw new AssertionError("Must never resend a stored ID");}};
            assertEquals("DEVICE_VALIDATED_NO_IR",new CommandService(reopened,failIfSent).execute(first).status);
        } finally {reopened.close();}
    }
    long countResults(String u,String n,String p,UUID id)throws Exception{return count(u,n,p,"control.device_result",id);}
    long countObservations(String u,String n,String p,UUID id)throws Exception{return count(u,n,p,"control.user_observation",id);}
    long count(String url,String user,String password,String table,UUID id)throws Exception {
        try(var c=DriverManager.getConnection(url,user,password);var q=c.prepareStatement("SELECT count(*) FROM "+table+" WHERE request_id=?")) {
            q.setObject(1,id);try(var r=q.executeQuery()){r.next();return r.getLong(1);}
        }
    }
}
