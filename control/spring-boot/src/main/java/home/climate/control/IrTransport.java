package home.climate.control;

import java.time.Instant;
import java.util.List;
import java.util.Map;

interface IrTransport {
    record Evidence(String outcome, Instant writeStartedAt, int bytesWritten, List<String> begin,
                    List<String> end, List<String> captures, boolean matchingCapture, String detail,
                    String transport, Instant publishedAt, List<String> deviceResults) {
        Evidence(String outcome, Instant writeStartedAt, int bytesWritten, List<String> begin,
                 List<String> end, List<String> captures, boolean matchingCapture, String detail) {
            this(outcome,writeStartedAt,bytesWritten,begin,end,captures,matchingCapture,detail,"SERIAL",null,List.of());
        }
    }
    Map<String, Object> status();
    Evidence send(String action, Instant expiresAt);
    default Evidence send(CommandJournal.Command command) { return send(command.action,command.expiresAt); }
}
