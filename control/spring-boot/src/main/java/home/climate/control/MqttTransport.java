package home.climate.control;

import jakarta.annotation.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.security.*;
import java.security.cert.*;
import javax.net.ssl.*;
import java.time.*;
import java.util.*;
import java.util.concurrent.*;
import org.eclipse.paho.client.mqttv3.*;
import org.eclipse.paho.client.mqttv3.persist.MemoryPersistence;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.beans.factory.annotation.Autowired;
import org.springframework.stereotype.Component;
import org.springframework.boot.autoconfigure.condition.ConditionalOnProperty;
import tools.jackson.databind.JsonNode;
import tools.jackson.databind.json.JsonMapper;

@Component
@ConditionalOnProperty(name="control.transport",havingValue="mqtt",matchIfMissing=true)
class MqttTransport implements IrTransport {
    private final CommandStore store;
    private final JsonMapper json=JsonMapper.builder().findAndAddModules().build();
    private final MqttClient client;
    private final MqttConnectOptions options=new MqttConnectOptions();
    private final String device,prefix;
    private final ScheduledExecutorService connector=Executors.newSingleThreadScheduledExecutor(r->{Thread t=new Thread(r,"control-mqtt-connect");t.setDaemon(true);return t;});
    private final ConcurrentMap<UUID,Window> windows=new ConcurrentHashMap<>();
    private volatile JsonNode heartbeat;
    private volatile Instant heartbeatAt;
    private volatile boolean storageHealthy=true;
    private final boolean validationOnly;
    private static final org.slf4j.Logger log=org.slf4j.LoggerFactory.getLogger(MqttTransport.class);

    @Autowired MqttTransport(CommandStore store,@Value("${control.mqtt.uri}")String uri,@Value("${control.mqtt.username}")String username,
                  @Value("${control.mqtt.password}")String password,@Value("${control.mqtt.ca-file}")String caFile,
                  @Value("${control.device-id}")String device,@Value("${control.mqtt.prefix}")String prefix,
                  @Value("${control.validation-only:false}")boolean validationOnly)throws Exception {
        this.store=store;this.device=device;this.prefix=prefix;
        this.validationOnly=validationOnly;
        if(!uri.startsWith("ssl://")&&!uri.matches("tcp://(127\\.0\\.0\\.1|localhost):\\d+"))
            throw new IllegalStateException("Non-loopback MQTT requires TLS");
        client=new MqttClient(uri,"home-climate-control-"+UUID.randomUUID(),new MemoryPersistence());
        options.setCleanSession(true);options.setAutomaticReconnect(false);options.setConnectionTimeout(3);options.setKeepAliveInterval(15);
        if(!username.isBlank()){options.setUserName(username);options.setPassword(password.toCharArray());}
        if(uri.startsWith("ssl://")) {
            if(username.isBlank()||password.isBlank())throw new IllegalStateException("TLS MQTT credentials required");
            options.setHttpsHostnameVerificationEnabled(true);
            if(!caFile.isBlank())options.setSocketFactory(tlsFactory(Path.of(caFile)));
        }
        client.setTimeToWait(3000);
        client.setCallback(new MqttCallback() {
            public void connectionLost(Throwable cause){heartbeatAt=null;log.warn("Control MQTT disconnected; pending commands will not be retried");}
            public void deliveryComplete(IMqttDeliveryToken token){}
            public void messageArrived(String topic,MqttMessage message)throws Exception {incoming(topic,message);}
        });
    }
    MqttTransport(CommandStore store,String uri,String username,String password,String caFile,String device,String prefix)throws Exception {
        this(store,uri,username,password,caFile,device,prefix,false);
    }
    static SSLSocketFactory tlsFactory(Path ca)throws Exception {
        KeyStore trust=KeyStore.getInstance(KeyStore.getDefaultType());trust.load(null);
        try(InputStream in=Files.newInputStream(ca)) {
            var certs=CertificateFactory.getInstance("X.509").generateCertificates(in);int i=0;
            for(var certificate:certs)trust.setCertificateEntry("ca-"+(i++),certificate);
            if(i==0)throw new GeneralSecurityException("No CA certificates");
        }
        var managers=TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());managers.init(trust);
        SSLContext context=SSLContext.getInstance("TLS");context.init(null,managers.getTrustManagers(),null);return context.getSocketFactory();
    }
    @PostConstruct void start(){connector.scheduleWithFixedDelay(()->{
        try{if(!client.isConnected()){heartbeatAt=null;client.connect(options);client.subscribe(new String[]{prefix+"/status",prefix+"/result"},new int[]{0,0});log.info("Control MQTT connected; no command replay; validationOnly={}",validationOnly);}}
        catch(Exception e){heartbeatAt=null;log.warn("Control MQTT connect/subscribe failed: {}; no command replay",e.getClass().getSimpleName());}
    },0,3,TimeUnit.SECONDS);}
    public Map<String,Object> status() {
        JsonNode h=heartbeat;Instant at=heartbeatAt;
        boolean fresh=at!=null&&at.isAfter(Instant.now().minusSeconds(15));
        boolean ready=client.isConnected()&&fresh&&storageHealthy&&h!=null&&h.path("clock_valid").asBoolean(false)&&h.path("guard_ready").asBoolean(false)&&h.path("online").asBoolean(false);
        Map<String,Object> s=new LinkedHashMap<>();s.put("transport","MQTT");s.put("connected",client.isConnected());s.put("ready",ready);s.put("lastDeviceStatusAt",at);
        s.put("validationOnly",validationOnly);
        s.put("bootId",h==null?null:h.path("boot_id").asText(null));s.put("connectionId",h==null?null:h.path("connection_id").asText(null));
        s.put("detail",ready?"MQTT 장치 명령 준비 · COM 포트 미사용":!storageHealthy?"장치 결과 DB 저장 오류 · 송신 잠금":"Broker 연결 또는 최신 장치/NTP 상태를 기다리는 중");return s;
    }
    public Evidence send(String action,Instant expiresAt){throw new UnsupportedOperationException("MQTT requires a session-bound command ID");}
    public Evidence send(CommandJournal.Command command) {
        Window w=new Window();Instant published=null;
        try {
            Map<String,Object> state=status();
            if(!Instant.now().isBefore(command.expiresAt))return evidence("EXPIRED",null,w,"만료 · 미발행");
            if(!Boolean.TRUE.equals(state.get("ready"))||!Objects.equals(command.bootId,state.get("bootId"))||!Objects.equals(command.connectionId,state.get("connectionId")))
                return evidence("SESSION_CHANGED_NOT_SENT",null,w,"장치 세션 변경 또는 준비 안 됨; 새 사용자 클릭 필요");
            Map<String,Object> payload=new LinkedHashMap<>();payload.put("version",1);payload.put("request_id",command.id.toString());payload.put("device_id",device);
            payload.put("boot_id",command.bootId);payload.put("connection_id",command.connectionId);payload.put("action",command.action);
            payload.put("issued_at_ms",command.acceptedAt.toEpochMilli());payload.put("expires_at_ms",command.expiresAt.toEpochMilli());payload.put("dry_run",validationOnly);
            MqttMessage message=new MqttMessage(json.writeValueAsBytes(payload));message.setQos(0);message.setRetained(false);
            windows.put(command.id,w);
            published=Instant.now();client.publish(prefix+"/command",message); // Exactly ONE publish. No offline buffer/retry.
            w.done.await(8,TimeUnit.SECONDS);
            return evidence(w.returned?"FUNCTION_RETURNED":w.dryRun?"DEVICE_VALIDATED_NO_IR":w.rejected?"DEVICE_REJECTED":"PUBLISHED_RESULT_UNKNOWN",published,w,"실제 동작은 사용자 관찰 필요 · 자동 재발행 없음");
        }catch(Exception ex){return evidence("PUBLISH_RESULT_UNKNOWN",published,w,"연결/결과 불확실 · 자동 재발행 없음");}
        finally{windows.remove(command.id);}
    }
    private Evidence evidence(String status,Instant published,Window w,String detail) {
        return new Evidence(status,null,0,List.copyOf(w.begin),List.copyOf(w.end),List.copyOf(w.captures),w.matching,detail,"MQTT",published,List.copyOf(w.results));
    }
    private void incoming(String topic,MqttMessage message)throws Exception {
        if(message.isRetained())return;
        String raw=new String(message.getPayload(),StandardCharsets.UTF_8);
        if(raw.length()>40000)return;
        JsonNode node;
        try{node=json.readTree(raw);}catch(RuntimeException e){log.warn("Malformed control MQTT result/status ignored");return;}
        if(!device.equals(node.path("device_id").asText()))return;
        if(topic.equals(prefix+"/status")) {
            if(!node.path("boot_id").asText().matches("[0-9a-f]{32}")||!node.path("connection_id").asText().matches("[0-9a-f]{32}"))return;
            heartbeat=node;heartbeatAt=Instant.now();return;
        }
        UUID id=null;CommandJournal.Command c=null;
        try{id=UUID.fromString(node.path("request_id").asText());c=store.get(id);}catch(IllegalArgumentException ignored){}catch(IOException e){storageHealthy=false;throw e;}
        boolean correlated=c!=null&&Objects.equals(c.bootId,node.path("boot_id").asText())&&Objects.equals(c.connectionId,node.path("connection_id").asText())&&c.action.equals(node.path("action").asText());
        try{store.deviceResult(correlated?id:null,device,topic,raw);}catch(IOException e){storageHealthy=false;throw e;}
        if(!correlated)return;
        Window w=windows.get(id);
        if(w!=null)w.add(node,raw);
        // Late results remain append-only. JdbcCommandStore hydrates history from
        // those rows; no stale callback can overwrite a newer user observation.
    }
    static Evidence merge(Evidence previous,List<String> rawResults) {
        if(previous==null||!"MQTT".equals(previous.transport()))return previous;
        Window w=Window.from(previous);JsonMapper mapper=JsonMapper.builder().build();
        Set<JsonNode> seen=new HashSet<>();for(String raw:w.results)seen.add(mapper.readTree(raw));
        for(String raw:rawResults){JsonNode node=mapper.readTree(raw);if(seen.add(node))w.add(node,raw);}
        return new Evidence(w.returned?"FUNCTION_RETURNED":w.dryRun?"DEVICE_VALIDATED_NO_IR":w.rejected?"DEVICE_REJECTED":previous.outcome(),null,0,List.copyOf(w.begin),List.copyOf(w.end),List.copyOf(w.captures),w.matching,previous.detail(),"MQTT",previous.publishedAt(),List.copyOf(w.results));
    }
    private static class Window {
        final List<String> begin=new CopyOnWriteArrayList<>(),end=new CopyOnWriteArrayList<>(),captures=new CopyOnWriteArrayList<>(),results=new CopyOnWriteArrayList<>();
        final CountDownLatch done=new CountDownLatch(1);volatile boolean returned,rejected,matching,dryRun;
        static Window from(Evidence e){Window w=new Window();if(e!=null){w.begin.addAll(e.begin());w.end.addAll(e.end());w.captures.addAll(e.captures());w.matching=e.matchingCapture();w.returned=e.outcome().equals("FUNCTION_RETURNED");if(e.deviceResults()!=null)w.results.addAll(e.deviceResults());}return w;}
        void add(JsonNode n,String raw) {
            results.add(raw);String kind=n.path("status").asText();
            if(kind.equals("IR_BEGIN"))begin.add(raw);
            if(kind.equals("IR_RETURNED")){end.add(raw);returned=true;}
            if(kind.equals("IR_CAPTURE")){String text=n.path("capture").asText();captures.add(text);String code=n.path("action").asText().equals("OFF")?"0xB27BE0":"0xB23FE4";matching|=SerialTransport.matchesCapture(text,code);if(returned)done.countDown();}
            if(kind.startsWith("REJECTED_")){rejected=true;done.countDown();}
            if(kind.equals("DRY_RUN_ACCEPTED_NO_IR")){dryRun=true;done.countDown();}
        }
    }
    @PreDestroy void close()throws MqttException {connector.shutdownNow();if(client.isConnected())client.disconnect();client.close();}
}
