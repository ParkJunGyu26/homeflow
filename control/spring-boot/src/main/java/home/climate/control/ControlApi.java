package home.climate.control;

import java.io.IOException;
import java.util.*;
import org.springframework.http.HttpStatus;
import org.springframework.security.web.csrf.CsrfToken;
import org.springframework.web.bind.annotation.*;

@RestController
@RequestMapping("/api")
class ControlApi {
    private final CommandService commands;
    private final SensorReader sensor;
    private final WeatherReader weather;
    private final IrTransport transport;
    ControlApi(CommandService commands, SensorReader sensor, WeatherReader weather, IrTransport transport) {
        this.commands = commands; this.sensor = sensor; this.weather = weather; this.transport = transport;
    }
    record Action(String action) {}
    record Execute(UUID id) {}
    record Observe(String result, String note) {}
    @GetMapping("/csrf") Map<String, String> csrf(CsrfToken token) {
        return Map.of("headerName", token.getHeaderName(), "parameterName", token.getParameterName(), "token", token.getToken());
    }
    @GetMapping("/status") Map<String, Object> status() {
        return Map.of("sensor", sensor.latest(), "weather", weather.latest(), "transport", transport.status(), "airConditionerState", "UNKNOWN", "automaticResend", false);
    }
    @GetMapping("/health") Map<String, Object> health() { return sensor.health(); }
    @GetMapping("/commands") List<CommandJournal.Command> history() throws IOException { return commands.recent(); }
    @PostMapping(value="/intents", consumes="application/json") CommandService.Intent intent(@RequestBody Action action) { return commands.issue(action.action()); }
    @PostMapping(value="/commands", consumes="application/json") CommandJournal.Command execute(@RequestBody Execute request) throws IOException {
        if (request.id() == null) throw new IllegalArgumentException();
        return commands.execute(request.id());
    }
    @PostMapping(value="/commands/{id}/observations", consumes="application/json") CommandJournal.Command observation(@PathVariable UUID id, @RequestBody Observe observation) throws IOException {
        return commands.observe(id, observation.result(), observation.note());
    }
    @ExceptionHandler(IOException.class) @ResponseStatus(HttpStatus.SERVICE_UNAVAILABLE)
    Map<String,String> storageError() { return Map.of("message", "기록 저장 실패. 결과는 미확인입니다. 다시 송신하지 말고 상태를 점검하세요."); }
    @ExceptionHandler({IllegalArgumentException.class, NullPointerException.class}) @ResponseStatus(HttpStatus.BAD_REQUEST)
    Map<String,String> invalid() { return Map.of("message", "요청 형식을 확인하세요"); }
}
