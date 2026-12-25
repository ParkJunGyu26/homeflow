package home.climate.control;

import jakarta.annotation.PreDestroy;
import java.io.*;
import java.sql.*;
import java.util.*;
import java.nio.charset.StandardCharsets;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Component;
import org.springframework.boot.autoconfigure.condition.ConditionalOnProperty;
import tools.jackson.databind.json.JsonMapper;

@Component
@ConditionalOnProperty(name="control.store", havingValue="postgres", matchIfMissing=true)
class JdbcCommandStore implements CommandStore {
    private final String url,user,password;
    private final JsonMapper json=JsonMapper.builder().findAndAddModules().build();
    private final Connection owner;
    JdbcCommandStore(@Value("${control.db.url}")String url,@Value("${control.db.user}")String user,@Value("${control.db.password}")String password) throws SQLException {
        this.url=url;this.user=user;this.password=password;
        owner=connect();
        try {
        try(var query=owner.createStatement();var result=query.executeQuery("SELECT pg_try_advisory_lock(194706, 20261010)")) {
            if(!result.next()||!result.getBoolean(1))throw new SQLException("Another control API owns the database command lock");
        }
        try(var query=owner.createStatement()) {
            query.executeUpdate("""
              UPDATE control.command_request SET status='INTERRUPTED_NOT_RETRIED',
              document=jsonb_set(document,'{status}','"INTERRUPTED_NOT_RETRIED"'), updated_at=clock_timestamp()
              WHERE status IN ('ACCEPTED','DISPATCH_STARTED','PUBLISHED_WAITING_RESULT')
              """);
        }
        }catch(SQLException e){owner.close();throw e;}
    }
    private Connection connect()throws SQLException {
        Properties p=new Properties();p.setProperty("user",user);p.setProperty("password",password);
        p.setProperty("connectTimeout","5");p.setProperty("socketTimeout","5");
        return DriverManager.getConnection(url,p);
    }
    private void requireOwner()throws SQLException {
        if(owner.isClosed()||!owner.isValid(2))throw new SQLException("Control ownership connection lost; fail closed");
    }
    public synchronized CommandJournal.Command get(UUID id)throws IOException {
        try {requireOwner();try(var c=connect();var q=c.prepareStatement("SELECT document::text FROM control.command_request WHERE request_id=?")) {
            q.setObject(1,id);try(var r=q.executeQuery()){return r.next()?hydrate(c,json.readValue(r.getString(1),CommandJournal.Command.class)):null;}
        }}catch(SQLException e){throw new IOException("Control record read failed",e);}
    }
    public synchronized List<CommandJournal.Command> all()throws IOException {
        try {requireOwner();try(var c=connect();var q=c.createStatement();var r=q.executeQuery("SELECT document::text FROM control.command_request ORDER BY accepted_at DESC")) {
            List<CommandJournal.Command> list=new ArrayList<>();while(r.next())list.add(hydrate(c,json.readValue(r.getString(1),CommandJournal.Command.class)));return list;
        }}catch(SQLException e){throw new IOException("Control history read failed",e);}
    }
    private CommandJournal.Command hydrate(Connection connection,CommandJournal.Command command)throws SQLException {
        if(command.esp32==null||!"MQTT".equals(command.esp32.transport()))return command;
        List<String> results=new ArrayList<>();
        try(var q=connection.prepareStatement("SELECT payload::text FROM control.device_result WHERE request_id=? ORDER BY result_id")) {
            q.setObject(1,command.id);try(var r=q.executeQuery()){while(r.next())results.add(r.getString(1));}
        }
        command.esp32=MqttTransport.merge(command.esp32,results);command.status=command.esp32.outcome();return command;
    }
    public synchronized void save(CommandJournal.Command command)throws IOException {
        try {requireOwner();try(var c=connect()) {
            c.setAutoCommit(false);
            try {
                try(var q=c.prepareStatement("""
                  INSERT INTO control.command_request(request_id,device_id,action,accepted_at,expires_at,boot_id,connection_id,status,document,origin)
                  VALUES(?,?,?,?,?,?,?,?,?::jsonb,?)
                  ON CONFLICT(request_id) DO UPDATE SET status=EXCLUDED.status,document=EXCLUDED.document,updated_at=clock_timestamp()
                  """)) {
                    q.setObject(1,command.id);q.setString(2,command.deviceId);q.setString(3,command.action);
                    q.setObject(4,command.acceptedAt.atOffset(java.time.ZoneOffset.UTC));q.setObject(5,command.expiresAt.atOffset(java.time.ZoneOffset.UTC));
                    q.setString(6,command.bootId);q.setString(7,command.connectionId);q.setString(8,command.status);q.setString(9,json.writeValueAsString(command));q.setString(10,command.validationOnly?"LOCAL_VALIDATION":"MQTT_WEB");q.executeUpdate();
                }
                for(var observation:command.observations) {
                    String sourceKey=UUID.nameUUIDFromBytes((command.id+"/"+json.writeValueAsString(observation)).getBytes(StandardCharsets.UTF_8)).toString();
                    try(var q=c.prepareStatement("""
                      INSERT INTO control.user_observation(request_id,result,note,reported_at,source,source_key)
                      SELECT ?,?,?,?,?,? WHERE NOT EXISTS(
                          SELECT 1 FROM control.user_observation WHERE request_id=? AND result=? AND note=? AND reported_at=? AND source=?)
                      ON CONFLICT(source_key) DO NOTHING
                      """)) {
                        q.setObject(1,command.id);q.setString(2,observation.result());q.setString(3,observation.note());q.setObject(4,observation.reportedAt().atOffset(java.time.ZoneOffset.UTC));q.setString(5,observation.source());q.setString(6,sourceKey);
                        q.setObject(7,command.id);q.setString(8,observation.result());q.setString(9,observation.note());q.setObject(10,observation.reportedAt().atOffset(java.time.ZoneOffset.UTC));q.setString(11,observation.source());q.executeUpdate();
                    }
                }
                c.commit();
            }catch(Exception e){c.rollback();throw e;}
        }}catch(SQLException e){throw new IOException("Control record write failed",e);}
    }
    public synchronized void deviceResult(UUID id,String device,String topic,String payload)throws IOException {
        try {requireOwner();try(var c=connect();var q=c.prepareStatement("INSERT INTO control.device_result(request_id,device_id,mqtt_topic,payload) VALUES(?,?,?,?::jsonb)")) {
            q.setObject(1,id);q.setString(2,device);q.setString(3,topic);q.setString(4,payload);q.executeUpdate();
        }}catch(SQLException e){throw new IOException("Device result write failed",e);}
    }
    @PreDestroy void close()throws SQLException {owner.close();}
}
