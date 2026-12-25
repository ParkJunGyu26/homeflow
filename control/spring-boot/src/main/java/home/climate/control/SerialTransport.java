package home.climate.control;

import com.fazecast.jSerialComm.SerialPort;
import jakarta.annotation.PreDestroy;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.time.*;
import java.util.*;
import java.util.concurrent.*;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Component;
import org.springframework.boot.autoconfigure.condition.ConditionalOnProperty;

@Component
@ConditionalOnProperty(name="control.serial.enabled", havingValue="true", matchIfMissing=true)
@org.springframework.boot.autoconfigure.condition.ConditionalOnExpression("'${control.transport:mqtt}' == 'serial'")
class SerialTransport implements IrTransport {
    private final String configuredPort;
    private final Path log;
    private final Object portLock = new Object();
    private volatile SerialPort port;
    private volatile boolean running = true, uncertainWrite = false;
    private volatile Instant lastLineAt;
    private volatile Window window;
    private final Thread reader;

    SerialTransport(@Value("${control.serial.port}") String configuredPort,
                    @Value("${control.journal}") String journal) throws IOException {
        this.configuredPort = configuredPort;
        Path parent = Path.of(journal).toAbsolutePath().getParent();
        Files.createDirectories(parent);
        this.log = parent.resolve("serial.log");
        reader = Thread.ofPlatform().daemon().name("ir-serial-reader").start(this::readLoop);
    }
    public Map<String, Object> status() {
        SerialPort p = port;
        boolean connected = p != null && p.isOpen();
        boolean fresh = lastLineAt != null && lastLineAt.isAfter(Instant.now().minusSeconds(180));
        Map<String, Object> s = new LinkedHashMap<>();
        s.put("connected", connected); s.put("port", p == null ? null : p.getSystemPortName());
        s.put("lastSerialAt", lastLineAt); s.put("ready", connected && fresh && !uncertainWrite);
        s.put("detail", uncertainWrite ? "송신 결과 불확실: 추가 송신 잠금. 포트 상태를 점검하세요."
                : connected ? (fresh ? "수동 명령 준비" : "센서 Serial 출력을 기다리는 중") : "장치 없음 또는 다른 프로그램이 COM 포트 사용 중");
        return s;
    }
    private SerialPort findPort() {
        List<SerialPort> candidates = Arrays.stream(SerialPort.getCommPorts()).filter(p ->
                configuredPort.equals("auto") ? (p.getDescriptivePortName() + p.getPortDescription()).toUpperCase(Locale.ROOT).contains("CH340")
                        : p.getSystemPortName().equalsIgnoreCase(configuredPort)).toList();
        return candidates.size() == 1 ? candidates.getFirst() : null;
    }
    private void readLoop() {
        StringBuilder line = new StringBuilder();
        while (running) {
            try {
                synchronized (portLock) {
                    if (port == null || !port.isOpen()) {
                        port = findPort(); lastLineAt = null; line.setLength(0);
                        if (port != null) {
                            port.setComPortParameters(115200, 8, SerialPort.ONE_STOP_BIT, SerialPort.NO_PARITY);
                            port.setFlowControl(SerialPort.FLOW_CONTROL_DISABLED);
                            port.setComPortTimeouts(SerialPort.TIMEOUT_NONBLOCKING, 0, 1000);
                            // Clear before open: no reset/upload and no serial command on connection.
                            port.clearDTR(); port.clearRTS();
                            if (!port.openPort()) port = null;
                        }
                    }
                }
                SerialPort p = port;
                if (p == null) { Thread.sleep(3000); continue; }
                byte[] bytes = new byte[1024];
                int count = p.readBytes(bytes, bytes.length);
                if (count < 0) throw new IOException("Serial disconnected");
                for (int i = 0; i < count; ++i) {
                    int b = bytes[i] & 255;
                    if (b == '\n') {
                        String message = line.toString().replace("\r", ""); line.setLength(0);
                        lastLineAt = Instant.now();
                        Files.writeString(log, lastLineAt + " " + message + "\n", StandardCharsets.UTF_8, StandardOpenOption.CREATE, StandardOpenOption.APPEND);
                        Window w = window;
                        if (w != null) w.line(message);
                    } else if (line.length() < 8192) line.append((char)b);
                    else throw new IOException("Unexpected overlong Serial line");
                }
                Thread.sleep(20);
            } catch (InterruptedException ex) { Thread.currentThread().interrupt(); break; }
            catch (Exception ex) {
                synchronized (portLock) { if (port != null) port.closePort(); port = null; lastLineAt = null; }
                Window w = window;
                if (w != null) { w.disconnected = true; w.done.countDown(); }
                try { Thread.sleep(3000); } catch (InterruptedException stop) { break; }
            }
        }
    }
    public Evidence send(String action, Instant expiresAt) {
        String command = action.equals("OFF") ? "IR_RAW_OFF" : "IR_RAW_FAN_ON";
        String code = action.equals("OFF") ? "0xB27BE0" : "0xB23FE4";
        Window current = new Window(command, code);
        Instant at;
        int written;
        synchronized (portLock) {
            if (!Instant.now().isBefore(expiresAt)) return empty("EXPIRED", "유효기간 만료");
            if (!Boolean.TRUE.equals(status().get("ready"))) return empty("DEVICE_UNAVAILABLE", "장치 준비 안 됨; 재시도하지 않음");
            if (window != null) return empty("BUSY", "다른 명령 처리 중");
            byte[] bytes = (command + "\n").getBytes(StandardCharsets.US_ASCII);
            window = current; at = Instant.now();
            // Exactly ONE write. Even a partial write is never retried.
            written = port.writeBytes(bytes, bytes.length);
            if (written != bytes.length) {
                uncertainWrite = true; window = null;
                return new Evidence("WRITE_UNCERTAIN", at, written, List.of(), List.of(), List.of(), false, "부분 송신/실패: 자동 재시도 금지, 추가 송신 잠금");
            }
        }
        try { current.done.await(8, TimeUnit.SECONDS); }
        catch (InterruptedException ex) { Thread.currentThread().interrupt(); }
        finally { window = null; }
        List<String> begins = List.copyOf(current.begin), ends = List.copyOf(current.end), captures = List.copyOf(current.captures);
        boolean returned = begins.size() == 1 && ends.size() == 1 && ends.getFirst().contains("api_returned=true");
        // A timeout is ambiguous. No later command until operator restarts after inspecting it.
        if (!returned) uncertainWrite = true;
        return new Evidence(returned ? "FUNCTION_RETURNED" : "RESULT_UNKNOWN", at, written, begins, ends, captures,
                captures.stream().anyMatch(c -> matchesCapture(c, code)),
                current.disconnected ? "송신 뒤 Serial 연결 끊김; 실제 동작 미확인" : "실제 에어컨 동작은 사용자 확인 필요; 자동 재송신 없음");
    }
    private Evidence empty(String status, String detail) { return new Evidence(status, null, 0, List.of(), List.of(), List.of(), false, detail); }
    static boolean matchesCapture(String text, String code) {
        return text.contains("IR_CAPTURE_END") && text.contains("protocol=COOLIX\n") && text.contains("bits=24 ")
                && text.contains("overflow=false") && text.matches("(?s).*Code\\s*:\\s*" + code + " \\(24 Bits\\).*");
    }
    private static final class Window {
        final String command, code;
        final List<String> begin = new CopyOnWriteArrayList<>(), end = new CopyOnWriteArrayList<>(), captures = new CopyOnWriteArrayList<>();
        final CountDownLatch done = new CountDownLatch(1);
        final StringBuilder capture = new StringBuilder();
        volatile boolean disconnected;
        boolean capturing;
        Window(String command, String code) { this.command = command; this.code = code; }
        void line(String line) {
            if (line.startsWith(command + "_BEGIN ")) begin.add(line);
            if (!begin.isEmpty() && line.startsWith(command + "_END ")) end.add(line);
            if (!begin.isEmpty() && line.equals("IR_CAPTURE_BEGIN")) { capture.setLength(0); capturing = true; }
            if (capturing) {
                if (capture.length() + line.length() > 65536) { capturing = false; return; }
                capture.append(line).append('\n');
                if (line.equals("IR_CAPTURE_END")) {
                    captures.add(capture.toString()); capturing = false;
                    if (!end.isEmpty() && matchesCapture(capture.toString(), code)) done.countDown();
                }
            }
        }
    }
    @PreDestroy void close() {
        running = false; reader.interrupt();
        Window w = window; if (w != null) w.done.countDown();
        synchronized (portLock) { if (port != null) port.closePort(); }
    }
}
