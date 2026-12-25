package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.net.*;
import java.net.http.*;
import java.nio.file.*;
import java.time.*;
import java.util.*;
import org.junit.jupiter.api.Test;
import org.springframework.boot.test.context.SpringBootTest;
import org.springframework.boot.test.context.TestConfiguration;
import org.springframework.boot.test.web.server.LocalServerPort;
import org.springframework.context.annotation.*;
import org.springframework.test.context.DynamicPropertyRegistry;
import org.springframework.test.context.DynamicPropertySource;
import tools.jackson.databind.json.JsonMapper;

@SpringBootTest(webEnvironment=SpringBootTest.WebEnvironment.RANDOM_PORT,properties={"control.serial.enabled=false","control.transport=fake","control.store=file","control.password=test-only-strong-password","server.address=127.0.0.1"})
@Import(HttpApiTest.FakeConfiguration.class)
class HttpApiTest {
    static Path journal;
    static {try{journal=Files.createTempDirectory("climate-http-test-");}catch(Exception e){throw new ExceptionInInitializerError(e);}}
    @DynamicPropertySource static void properties(DynamicPropertyRegistry r){r.add("control.journal",()->journal.toString());}
    @TestConfiguration static class FakeConfiguration {
        @Bean IrTransport fakeTransport(){return new CommandServiceTest.FakeTransport();}
    }
    @LocalServerPort int port;
    final JsonMapper json=JsonMapper.builder().findAndAddModules().build();
    HttpResponse<String> request(HttpClient client,String method,String path,String body,String token,String contentType) throws Exception {
        var builder=HttpRequest.newBuilder(URI.create("http://127.0.0.1:"+port+path)).timeout(Duration.ofSeconds(10));
        if(token!=null)builder.header("X-CSRF-TOKEN",token);
        if(contentType!=null)builder.header("Content-Type",contentType);
        builder.method(method,body==null?HttpRequest.BodyPublishers.noBody():HttpRequest.BodyPublishers.ofString(body));
        return client.send(builder.build(),HttpResponse.BodyHandlers.ofString());
    }
    @Test void authenticatedCsrfProtectedHttpUsesFakeOnlyAndDuplicateIdNeverResends() throws Exception {
        var cookies=new CookieManager(null,CookiePolicy.ACCEPT_ALL);var client=HttpClient.newBuilder().cookieHandler(cookies).build();
        assertEquals(401,request(client,"GET","/api/status",null,null,null).statusCode());
        assertEquals(401,request(client,"GET","/api/health",null,null,null).statusCode());
        var csrf=json.readTree(request(client,"GET","/api/csrf",null,null,null).body());
        String form="username=climate&password=test-only-strong-password&"+csrf.get("parameterName").asText()+"="+URLEncoder.encode(csrf.get("token").asText(),java.nio.charset.StandardCharsets.UTF_8);
        assertEquals(302,request(client,"POST","/login",form,null,"application/x-www-form-urlencoded").statusCode());
        csrf=json.readTree(request(client,"GET","/api/csrf",null,null,null).body());String token=csrf.get("token").asText();
        assertEquals(403,request(client,"POST","/api/intents","{\"action\":\"OFF\"}",null,"application/json").statusCode());
        var intentResponse=request(client,"POST","/api/intents","{\"action\":\"FAN_ON\"}",token,"application/json");assertEquals(200,intentResponse.statusCode());
        String id=json.readTree(intentResponse.body()).get("id").asText();
        var first=request(client,"POST","/api/commands","{\"id\":\""+id+"\"}",token,"application/json");assertEquals(200,first.statusCode());
        assertEquals("FUNCTION_RETURNED",json.readTree(first.body()).get("status").asText());
        assertEquals(first.body(),request(client,"POST","/api/commands","{\"id\":\""+id+"\"}",token,"application/json").body());
        assertEquals(1,json.readTree(request(client,"GET","/api/commands",null,null,null).body()).size());
        assertEquals(200,request(client,"POST","/api/commands/"+id+"/observations","{\"result\":\"FAN_ON\",\"note\":\"test user observation\"}",token,"application/json").statusCode());
        var status=json.readTree(request(client,"GET","/api/status",null,null,null).body());
        assertEquals("UNKNOWN",status.get("airConditionerState").asText());
        assertEquals("UNAVAILABLE",status.get("weather").get("status").asText());
        assertFalse(status.toString().contains("test-only-strong-password"));
        assertEquals("UNAVAILABLE",json.readTree(request(client,"GET","/api/health",null,null,null).body()).get("status").asText());
    }
    @Test void publicDescriptionsAreAnonymousButSensorAndControlRemainProtected() throws Exception {
        var client=HttpClient.newHttpClient();
        for (String path : List.of("/about", "/privacy", "/terms")) {
            var response=request(client,"GET",path,null,null,null);
            assertEquals(200,response.statusCode());
            assertTrue(response.headers().firstValue("Content-Type").orElse("").contains("text/html"));
            assertTrue(response.body().contains("HomeFlow"));
            assertFalse(response.body().contains("test-only-strong-password"));
            assertFalse(response.body().contains("{{SUPPORT}}"));
            assertFalse(response.body().contains("livingroom-esp32-01"));
        }
        assertEquals(401,request(client,"GET","/api/status",null,null,null).statusCode());
        assertEquals(401,request(client,"GET","/api/commands",null,null,null).statusCode());
        assertEquals(403,request(client,"POST","/api/commands","{}",null,"application/json").statusCode());
        assertEquals(401,request(client,"GET","/",null,null,null).statusCode());
    }
}
