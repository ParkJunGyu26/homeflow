package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.io.*;
import java.nio.file.*;
import java.time.*;
import java.util.*;
import java.util.concurrent.*;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

class CommandServiceTest {
    @TempDir Path temp;
    static class MutableClock extends Clock {
        Instant now=Instant.parse("2026-10-09T15:00:00Z");
        public ZoneId getZone(){return ZoneOffset.UTC;}
        public Clock withZone(ZoneId zone){return this;}
        public Instant instant(){return now;}
    }
    static class FakeTransport implements IrTransport {
        int writes; boolean ready=true;
        public Map<String,Object> status(){return Map.of("ready",ready);}
        public Evidence send(String action,Instant expires){writes++;return new Evidence("FUNCTION_RETURNED",Instant.now(),14,List.of("BEGIN"),List.of("END"),List.of(),false,"FAKE: no physical output");}
    }
    @Test void durableIdIsSentOnlyOnceEvenAfterRestartAndObservationDoesNotSend() throws Exception {
        var fake=new FakeTransport();var clock=new MutableClock();UUID id;
        {
            var journal=new CommandJournal(temp.toString());
            try {
                var service=new CommandService(journal,fake,clock);id=service.issue("FAN_ON").id();
                var c=service.execute(id);assertEquals("FUNCTION_RETURNED",c.status);
                assertEquals("FUNCTION_RETURNED",service.execute(id).status);assertEquals(1,fake.writes);
                assertTrue(c.observations.isEmpty());
                service.observe(id,"FAN_ON","User saw fan");service.observe(id,"UNKNOWN","Correction");
                assertEquals(2,journal.get(id).observations.size());assertEquals(1,fake.writes);
            } finally {journal.close();}
        }
        var reopened=new CommandJournal(temp.toString());
        try {
            var service=new CommandService(reopened,fake,clock);
            assertEquals("FUNCTION_RETURNED",service.execute(id).status);assertEquals(1,fake.writes);
        } finally {reopened.close();}
    }
    @Test void expiredDisconnectedAndDuplicateClicksNeverQueueOrWrite() throws Exception {
        var journal=new CommandJournal(temp.toString());var fake=new FakeTransport();var clock=new MutableClock();
        try {
            var service=new CommandService(journal,fake,clock);
            var expired=service.issue("OFF");clock.now=clock.now.plusSeconds(16);
            assertEquals("EXPIRED",service.execute(expired.id()).status);assertEquals(0,fake.writes);
            fake.ready=false;var offline=service.issue("OFF");assertEquals("DEVICE_UNAVAILABLE",service.execute(offline.id()).status);
            fake.ready=true;assertEquals("DEVICE_UNAVAILABLE",service.execute(offline.id()).status);assertEquals(0,fake.writes);
            var first=service.issue("OFF");var second=service.issue("OFF");
            service.execute(first.id());assertEquals("COOLDOWN_NOT_SENT",service.execute(second.id()).status);assertEquals(1,fake.writes);
            assertThrows(RuntimeException.class,()->service.issue("COOL"));
            assertThrows(RuntimeException.class,()->service.execute(UUID.randomUUID()));assertEquals(1,fake.writes);
        } finally {journal.close();}
    }
    @Test void crashAfterDispatchMarkerIsNeverReplayedAndOldUnsentIntentDies() throws Exception {
        var clock=new MutableClock();var fake=new FakeTransport();UUID id=UUID.randomUUID(), unsent;
        var journal=new CommandJournal(temp.toString());
        var service=new CommandService(journal,fake,clock);unsent=service.issue("OFF").id();
        var record=new CommandJournal.Command(id,"OFF",clock.now.plusSeconds(15),clock.now);record.status="DISPATCH_STARTED";record.dispatchStartedAt=clock.now;journal.save(record);journal.close();
        var reopened=new CommandJournal(temp.toString());
        try {
            var restarted=new CommandService(reopened,fake,clock);
            assertEquals("INTERRUPTED_NOT_RETRIED",restarted.execute(id).status);
            assertThrows(RuntimeException.class,()->restarted.execute(unsent));assertEquals(0,fake.writes);
        } finally {reopened.close();}
    }
    @Test void concurrentPostsDoNotQueueAnotherCommand() throws Exception {
        var entered=new CountDownLatch(1);var release=new CountDownLatch(1);var journal=new CommandJournal(temp.toString());
        var fake=new FakeTransport(){public Evidence send(String action,Instant expires){entered.countDown();try{release.await(3,TimeUnit.SECONDS);}catch(InterruptedException e){throw new RuntimeException(e);}return super.send(action,expires);}};
        var service=new CommandService(journal,fake,new MutableClock());var a=service.issue("OFF");var b=service.issue("FAN_ON");
        try(var executor=Executors.newSingleThreadExecutor()) {
            var task=executor.submit(()->service.execute(a.id()));assertTrue(entered.await(2,TimeUnit.SECONDS));
            assertThrows(RuntimeException.class,()->service.execute(b.id()));release.countDown();task.get();assertEquals(1,fake.writes);
        } finally {release.countDown();journal.close();}
    }
    @Test void journalFailureBeforeDispatchPreventsHardwareWrite() throws Exception {
        var fake=new FakeTransport();var journal=new CommandJournal(temp.toString());
        try {
            var service=new CommandService(journal,fake,new MutableClock());var intent=service.issue("OFF");
            Files.createDirectory(temp.resolve(intent.id()+".tmp"));
            assertThrows(IOException.class,()->service.execute(intent.id()));assertEquals(0,fake.writes);
        } finally {journal.close();}
    }
    @Test void captureRequiresCompleteCoolix24BitsAndNoOverflow() {
        String capture="IR_CAPTURE_BEGIN\nprotocol=COOLIX\nbits=24 repeat=false overflow=false rawlen=200\nCode      : 0xB23FE4 (24 Bits)\nIR_CAPTURE_END\n";
        assertTrue(SerialTransport.matchesCapture(capture,"0xB23FE4"));
        assertFalse(SerialTransport.matchesCapture(capture,"0xB27BE0"));
        assertFalse(SerialTransport.matchesCapture(capture.replace("overflow=false","overflow=true"),"0xB23FE4"));
        assertFalse(SerialTransport.matchesCapture(capture.replace("IR_CAPTURE_END",""),"0xB23FE4"));
    }
}
