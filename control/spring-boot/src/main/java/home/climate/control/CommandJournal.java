package home.climate.control;

import jakarta.annotation.PreDestroy;
import java.io.*;
import java.nio.*;
import java.nio.channels.*;
import java.nio.file.*;
import java.time.*;
import java.util.*;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Component;
import org.springframework.boot.autoconfigure.condition.ConditionalOnProperty;
import tools.jackson.databind.json.JsonMapper;

@Component
@ConditionalOnProperty(name="control.store", havingValue="file")
class CommandJournal implements CommandStore {
    static class Command {
        public UUID id;
        public String action, status;
        public Instant acceptedAt, expiresAt, dispatchStartedAt;
        public String deviceId = "livingroom-esp32-01", bootId, connectionId;
        public boolean validationOnly;
        public IrTransport.Evidence esp32;
        public List<Observation> observations = new ArrayList<>();
        public Command() {}
        Command(UUID id, String action, Instant expiresAt, Instant now) {
            this.id = id; this.action = action; this.expiresAt = expiresAt; this.acceptedAt = now; this.status = "ACCEPTED";
        }
    }
    record Observation(String result, String note, Instant reportedAt, String source) {}
    private final Path directory;
    private final JsonMapper json = JsonMapper.builder().findAndAddModules().build();
    private final FileChannel lockChannel;
    private final FileLock lock;

    CommandJournal(@Value("${control.journal}") String directory) throws IOException {
        this.directory = Path.of(directory).toAbsolutePath(); Files.createDirectories(this.directory);
        lockChannel = FileChannel.open(this.directory.resolve("instance.lock"), StandardOpenOption.CREATE, StandardOpenOption.WRITE);
        lock = lockChannel.tryLock();
        if (lock == null) throw new IllegalStateException("Another control API owns this command journal");
        // Never requeue/replay commands after a process restart, even if bytes were not sent.
        for (Command c : all()) if (Set.of("ACCEPTED", "DISPATCH_STARTED").contains(c.status)) {
            c.status = "INTERRUPTED_NOT_RETRIED"; save(c);
        }
    }
    public synchronized Command get(UUID id) throws IOException {
        Path path = directory.resolve(id + ".json");
        return Files.exists(path) ? json.readValue(path.toFile(), Command.class) : null;
    }
    public synchronized List<Command> all() throws IOException {
        List<Command> commands = new ArrayList<>();
        try (var files = Files.list(directory)) {
            for (Path path : files.filter(p -> p.getFileName().toString().matches("[0-9a-f-]{36}\\.json")).toList())
                commands.add(json.readValue(path.toFile(), Command.class));
        }
        commands.sort(Comparator.comparing((Command c) -> c.acceptedAt).reversed());
        return commands;
    }
    public synchronized void save(Command command) throws IOException {
        byte[] bytes = json.writerWithDefaultPrettyPrinter().writeValueAsBytes(command);
        Path temp = directory.resolve(command.id + ".tmp");
        try (FileChannel file = FileChannel.open(temp, StandardOpenOption.CREATE, StandardOpenOption.TRUNCATE_EXISTING, StandardOpenOption.WRITE)) {
            ByteBuffer buffer = ByteBuffer.wrap(bytes);
            while (buffer.hasRemaining()) file.write(buffer);
            file.force(true);
        }
        // Fail closed if atomic replacement isn't supported. No dispatch after a failed save.
        Files.move(temp, directory.resolve(command.id + ".json"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }
    @PreDestroy void close() throws IOException { lock.release(); lockChannel.close(); }
}
