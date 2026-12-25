package home.climate.control;

import jakarta.servlet.http.HttpServletResponse;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.context.annotation.Bean;
import org.springframework.context.annotation.Configuration;
import org.springframework.security.config.annotation.web.builders.HttpSecurity;
import org.springframework.security.core.userdetails.User;
import org.springframework.security.provisioning.InMemoryUserDetailsManager;
import org.springframework.security.crypto.bcrypt.BCryptPasswordEncoder;
import org.springframework.security.web.SecurityFilterChain;

@Configuration
class WebSecurity {
    @Bean InMemoryUserDetailsManager users(@Value("${control.password}") String password) {
        if (password.length() < 16) throw new IllegalStateException("Set a local CONTROL_PASSWORD of at least 16 characters; see start-control.ps1");
        return new InMemoryUserDetailsManager(User.withUsername("climate")
                .password("{bcrypt}" + new BCryptPasswordEncoder().encode(password)).roles("USER").build());
    }

    @Bean SecurityFilterChain security(HttpSecurity http) throws Exception {
        // Session CSRF protection stays enabled; no CORS allowances.
        return http.authorizeHttpRequests(a -> a
                .requestMatchers("/login.html", "/app.css", "/login.js", "/api/csrf", "/error",
                        "/about", "/privacy", "/terms", "/public-info.css").permitAll()
                .anyRequest().authenticated())
                .formLogin(f -> f.loginPage("/login.html").loginProcessingUrl("/login")
                        .defaultSuccessUrl("/", true).failureUrl("/login.html?error").permitAll())
                .logout(l -> l.logoutSuccessUrl("/login.html"))
                .exceptionHandling(e -> e.defaultAuthenticationEntryPointFor(
                        (req, res, ex) -> res.sendError(HttpServletResponse.SC_UNAUTHORIZED),
                        req -> req.getRequestURI().startsWith("/api/") && !req.getRequestURI().equals("/api/csrf")))
                .headers(h -> h.contentSecurityPolicy(c -> c.policyDirectives(
                        "default-src 'self'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'self'")))
                .build();
    }
}
