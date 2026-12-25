package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.nio.file.Path;
import java.time.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import org.eclipse.paho.client.mqttv3.*;
import org.eclipse.paho.client.mqttv3.persist.MemoryPersistence;
import org.junit.jupiter.api.*;
import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable;
import org.junit.jupiter.api.io.TempDir;
import tools.jackson.databind.json.JsonMapper;

class MqttTransportTest {
    @TempDir Path temp;
    @Test void nonLocalPlaintextBrokerIsRefused()throws Exception {
        try(var journalHandle=new JournalHandle(temp)) {
            assertThrows(IllegalStateException.class,()->new MqttTransport(journalHandle.journal,"tcp://192.168.1.2:1883","","","","d","validation/ac"));
        }
    }
    @Test void lateResultMergeDoesNotInventUserConfirmation() {
        var before=new IrTransport.Evidence("PUBLISHED_RESULT_UNKNOWN",null,0,List.of(),List.of(),List.of(),false,"test","MQTT",Instant.now(),List.of());
        var merged=MqttTransport.merge(before,List.of("{\"status\":\"IR_RETURNED\"}"));
        assertEquals("FUNCTION_RETURNED",merged.outcome());assertFalse(merged.matchingCapture());
        assertEquals(1,merged.deviceResults().size());
        assertEquals(1,MqttTransport.merge(merged,List.of("{ \"status\" : \"IR_RETURNED\" }")).deviceResults().size());
    }
    @Test @EnabledIfEnvironmentVariable(named="RUN_MQTT_TESTS",matches="1")
    void realBrokerWithIsolatedFakeDeviceNeverTouchesPhysicalCommandTopic()throws Exception {
        String prefix="validation/"+UUID.randomUUID()+"/ac",device="validation-only";
        String boot="11111111111111111111111111111111",connection="22222222222222222222222222222222";
        var json=JsonMapper.builder().build();var count=new AtomicInteger();var retain=new AtomicBoolean();
        var wire=new AtomicReference<tools.jackson.databind.JsonNode>();
        var responses=Executors.newSingleThreadExecutor();
        var fake=new MqttClient("tcp://127.0.0.1:1883","fake-"+UUID.randomUUID(),new MemoryPersistence());
        try(var handle=new JournalHandle(temp)) {
            var transport=new MqttTransport(handle.journal,"tcp://127.0.0.1:1883","","","",device,prefix);
            try {
                fake.setCallback(new MqttCallback(){public void connectionLost(Throwable t){}public void deliveryComplete(IMqttDeliveryToken t){}
                    public void messageArrived(String topic,MqttMessage message)throws Exception {
                        assertEquals(prefix+"/command",topic);assertEquals(0,message.getQos());retain.set(message.isRetained());count.incrementAndGet();
                        var n=json.readTree(message.getPayload());wire.set(n);
                        responses.submit(()->{try{for(String status:List.of("IR_BEGIN","IR_RETURNED","IR_CAPTURE")) {
                            var result=new LinkedHashMap<String,Object>();result.put("device_id",device);result.put("request_id",n.path("request_id").asText());result.put("action","OFF");result.put("boot_id",boot);result.put("connection_id",connection);result.put("status",status);
                            if(status.equals("IR_CAPTURE"))result.put("capture","IR_CAPTURE_BEGIN\nprotocol=COOLIX\nbits=24 overflow=false\nCode : 0xB27BE0 (24 Bits)\nIR_CAPTURE_END\n");
                            fake.publish(prefix+"/result",json.writeValueAsBytes(result),0,false);
                        }}catch(Exception e){throw new RuntimeException(e);}});
                    }});
                fake.connect();fake.subscribe(prefix+"/command",0);transport.start();
                long deadline=System.nanoTime()+TimeUnit.SECONDS.toNanos(8);
                while(!Boolean.TRUE.equals(transport.status().get("ready"))&&System.nanoTime()<deadline) {
                    fake.publish(prefix+"/status",json.writeValueAsBytes(Map.of("device_id",device,"boot_id",boot,"connection_id",connection,"clock_valid",true,"guard_ready",true,"online",true)),0,false);Thread.sleep(100);
                }
                assertTrue(Boolean.TRUE.equals(transport.status().get("ready")));
                var service=new CommandService(handle.journal,transport);var id=service.issue("OFF").id();
                var command=service.execute(id);assertEquals("FUNCTION_RETURNED",command.status);assertTrue(command.esp32.matchingCapture());
                assertTrue(command.observations.isEmpty());assertEquals(1,count.get());assertFalse(retain.get());
                assertEquals(boot,wire.get().path("boot_id").asText());assertEquals(connection,wire.get().path("connection_id").asText());
                service.execute(id);assertEquals(1,count.get());
                // Connection changed after intent creation: no publish, no automatic resend.
                var old=service.issue("OFF");Thread.sleep(5100);
                fake.publish(prefix+"/status",json.writeValueAsBytes(Map.of("device_id",device,"boot_id",boot,"connection_id","33333333333333333333333333333333","clock_valid",true,"guard_ready",true,"online",true)),0,false);Thread.sleep(200);
                assertEquals("SESSION_CHANGED_NOT_SENT",service.execute(old.id()).status);assertEquals(1,count.get());
            } finally {transport.close();}
        } finally {responses.shutdownNow();if(fake.isConnected())fake.disconnect();fake.close();}
    }
    static class JournalHandle implements AutoCloseable {
        final CommandJournal journal;JournalHandle(Path p)throws Exception{journal=new CommandJournal(p.toString());}
        public void close()throws Exception{journal.close();}
    }
}
