package home.climate.control;

import java.io.IOException;
import java.util.*;

interface CommandStore {
    CommandJournal.Command get(UUID id) throws IOException;
    List<CommandJournal.Command> all() throws IOException;
    void save(CommandJournal.Command command) throws IOException;
    default void deviceResult(UUID id, String device, String topic, String payload) throws IOException {}
}
