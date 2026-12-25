package home.climate.control;
import static org.junit.jupiter.api.Assertions.*;
import org.junit.jupiter.api.Test;
class PublicPagesTest {
    @Test void valuesAreConfiguredNotInferredFromRequestHeaders() throws Exception {
        var draft=new PublicPages("", "", "");
        assertTrue(draft.about().contains("미설정"));
        assertThrows(IllegalArgumentException.class,()->new PublicPages("<script>","",""));
        for(String origin:new String[]{"http://control.example.invalid","https://wrong.example.invalid",
                "https://control.example.invalid/path","https://user@control.example.invalid"})
            assertThrows(IllegalArgumentException.class,()->new PublicPages("",origin,"control.example.invalid"));
        var configured=new PublicPages("operator@example.invalid","https://control.example.invalid","control.example.invalid");
        assertTrue(configured.privacy().contains("operator@example.invalid"));
    }
}
