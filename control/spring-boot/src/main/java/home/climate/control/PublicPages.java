package home.climate.control;

import java.io.IOException;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Controller;
import org.springframework.web.bind.annotation.GetMapping;
import org.springframework.web.bind.annotation.ResponseBody;
import org.springframework.web.util.HtmlUtils;

/** Public descriptions only. No database, command service, transport or secret access. */
@Controller
class PublicPages {
    private final String contact;
    private final String origin;
    PublicPages(@Value("${control.support-email:}") String email,
                @Value("${control.public-origin:}") String publicOrigin,
                @Value("${control.public-host:}") String publicHost) {
        if (!email.isEmpty() && !email.matches("[A-Za-z0-9.!#$%&'*+/=?^_`{|}~-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,63}"))
            throw new IllegalArgumentException("Set a valid user-provided support email");
        if (!publicOrigin.isEmpty()) {
            URI uri = URI.create(publicOrigin);
            if (!"https".equals(uri.getScheme()) || uri.getHost() == null
                    || !uri.getHost().equalsIgnoreCase(publicHost) || uri.getRawUserInfo() != null
                    || uri.getPort() != -1 || uri.getRawQuery() != null || uri.getRawFragment() != null
                    || !(uri.getPath().isEmpty() || uri.getPath().equals("/")))
                throw new IllegalArgumentException("Public origin must match the configured HTTPS hostname");
        }
        contact = email.isEmpty() ? "지원 이메일 미설정 — 공개 전 운영자가 입력해야 합니다." : email;
        origin = publicOrigin.isEmpty() ? "공개 도메인 미설정 — OAuth Production 준비가 완료되지 않았습니다." : publicOrigin;
    }
    private String page(String name) throws IOException {
        try (var stream = getClass().getResourceAsStream("/public-info/" + name + ".html")) {
            if (stream == null) throw new IOException("Missing public information template");
            return new String(stream.readAllBytes(), StandardCharsets.UTF_8)
                    .replace("{{SUPPORT}}", HtmlUtils.htmlEscape(contact))
                    .replace("{{ORIGIN}}", HtmlUtils.htmlEscape(origin));
        }
    }
    @GetMapping(value="/about", produces="text/html;charset=UTF-8") @ResponseBody
    String about() throws IOException { return page("about"); }
    @GetMapping(value="/privacy", produces="text/html;charset=UTF-8") @ResponseBody
    String privacy() throws IOException { return page("privacy"); }
    @GetMapping(value="/terms", produces="text/html;charset=UTF-8") @ResponseBody
    String terms() throws IOException { return page("terms"); }
}
