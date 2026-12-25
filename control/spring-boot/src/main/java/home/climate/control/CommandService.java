package home.climate.control;

import java.io.IOException;
import java.time.*;
import java.util.*;
import java.util.concurrent.locks.ReentrantLock;
import org.springframework.http.HttpStatus;
import org.springframework.stereotype.Service;
import org.springframework.beans.factory.annotation.Autowired;
import org.springframework.web.server.ResponseStatusException;

@Service
class CommandService {
    record Intent(UUID id, String action, Instant expiresAt, String bootId, String connectionId) {}
    private final CommandStore journal;
    private final IrTransport transport;
    private final Clock clock;
    private final Map<UUID, Intent> intents = new HashMap<>();
    private final ReentrantLock dispatch = new ReentrantLock();
    @Autowired CommandService(CommandStore journal, IrTransport transport) { this(journal, transport, Clock.systemUTC()); }
    CommandService(CommandStore journal, IrTransport transport, Clock clock) {
        this.journal = journal; this.transport = transport; this.clock = clock;
    }
    synchronized Intent issue(String action) {
        if (!Set.of("OFF", "FAN_ON").contains(action)) throw error(HttpStatus.BAD_REQUEST, "송풍 ON과 OFF만 지원합니다");
        Instant now = clock.instant();
        intents.values().removeIf(i -> !now.isBefore(i.expiresAt()));
        if (intents.size() >= 256) throw error(HttpStatus.TOO_MANY_REQUESTS, "잠시 후 새 요청을 만드세요");
        Map<String,Object> session=transport.status();
        Intent intent = new Intent(UUID.randomUUID(), action, now.plusSeconds(15),
                (String)session.get("bootId"),(String)session.get("connectionId"));
        intents.put(intent.id(), intent); return intent;
    }
    CommandJournal.Command execute(UUID id) throws IOException {
        if (!dispatch.tryLock()) throw error(HttpStatus.CONFLICT, "명령 처리 중; 자동 재시도하지 마세요");
        try {
            CommandJournal.Command existing = journal.get(id);
            if (existing != null) return existing; // Durable ID tombstone: never dispatch this ID twice.
            Intent intent;
            synchronized (this) { intent = intents.get(id); }
            if (intent == null) throw error(HttpStatus.GONE, "새 버튼 조작이 필요합니다. 이전 요청은 재실행하지 않습니다");
            Instant now = clock.instant();
            var command = new CommandJournal.Command(id, intent.action(), intent.expiresAt(), now);
            command.bootId=intent.bootId();command.connectionId=intent.connectionId();
            command.validationOnly=Boolean.TRUE.equals(transport.status().get("validationOnly"));
            journal.save(command); // API acceptance is durable before any device side effect.
            if (!now.isBefore(intent.expiresAt())) {
                command.status = "EXPIRED"; journal.save(command); return command;
            }
            boolean recent = journal.all().stream().anyMatch(c -> c.dispatchStartedAt != null && c.dispatchStartedAt.isAfter(now.minusSeconds(5)));
            if (recent) {
                command.status = "COOLDOWN_NOT_SENT"; journal.save(command); return command;
            }
            if (!Boolean.TRUE.equals(transport.status().get("ready"))) {
                command.status = "DEVICE_UNAVAILABLE"; journal.save(command); return command;
            }
            command.status = "DISPATCH_STARTED"; command.dispatchStartedAt = now;
            journal.save(command); // Persist BEFORE write. Crash after this point stays ambiguous; never retry.
            try {
                command.esp32 = transport.send(command);
                command.status = command.esp32.outcome();
            } catch (RuntimeException ex) { command.status = "RESULT_UNKNOWN"; }
            journal.save(command);
            return command;
        } finally { dispatch.unlock(); }
    }
    List<CommandJournal.Command> recent() throws IOException { return journal.all().stream().limit(50).toList(); }
    CommandJournal.Command observe(UUID id, String result, String note) throws IOException {
        if (!Set.of("OFF", "FAN_ON", "NO_CHANGE", "UNKNOWN").contains(result) || note == null || note.length() > 300)
            throw error(HttpStatus.BAD_REQUEST, "관찰 결과 또는 메모를 확인하세요");
        if (!dispatch.tryLock()) throw error(HttpStatus.CONFLICT, "명령 처리 종료 후 기록하세요");
        try {
            var command = journal.get(id);
            if (command == null) throw error(HttpStatus.NOT_FOUND, "기록 없음");
            if (command.dispatchStartedAt == null || command.esp32 != null && command.esp32.writeStartedAt() == null && command.esp32.publishedAt() == null)
                throw error(HttpStatus.CONFLICT, "송신을 시도한 명령에만 실제 관찰을 기록할 수 있습니다");
            command.observations.add(new CommandJournal.Observation(result, note, clock.instant(), "USER_REPORT"));
            journal.save(command); return command;
        } finally { dispatch.unlock(); }
    }
    private ResponseStatusException error(HttpStatus code, String reason) { return new ResponseStatusException(code, reason); }
}
