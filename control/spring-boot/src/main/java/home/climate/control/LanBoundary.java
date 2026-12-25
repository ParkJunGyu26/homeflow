package home.climate.control;

import jakarta.servlet.*;
import jakarta.servlet.http.*;
import java.io.IOException;
import java.util.Set;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.boot.web.servlet.FilterRegistrationBean;
import org.springframework.context.annotation.*;
import org.springframework.web.filter.OncePerRequestFilter;
import org.springframework.boot.autoconfigure.condition.ConditionalOnProperty;

@Configuration
class LanBoundary {
    @Bean String verifiedBoundaryMode(@Value("${control.boundary:lan}")String mode) {
        if(!Set.of("lan","proxy").contains(mode))throw new IllegalStateException("Unknown control boundary mode");
        return mode;
    }
    @Bean @ConditionalOnProperty(name="control.boundary",havingValue="lan",matchIfMissing=true)
    FilterRegistrationBean<OncePerRequestFilter> lanOnly(@Value("${server.address}") String bind) {
        // Bind to a concrete private address, never 0.0.0.0 or an internet interface.
        if (!privateIpv4(bind) && !bind.equals("127.0.0.1"))
            throw new IllegalStateException("CONTROL_BIND_ADDRESS must be a specific private LAN IPv4 or 127.0.0.1");
        var filter = new OncePerRequestFilter() {
            @Override protected void doFilterInternal(HttpServletRequest request, HttpServletResponse response, FilterChain chain) throws IOException, ServletException {
                String peer = request.getRemoteAddr(), host = request.getServerName();
                boolean localHost = java.util.List.of(bind, "localhost", "127.0.0.1").contains(host);
                if (!localHost || !(privateIpv4(peer) || peer.equals("127.0.0.1") || peer.equals("0:0:0:0:0:0:0:1"))) {
                    response.sendError(403); return;
                }
                response.setHeader("Cache-Control", "no-store");
                chain.doFilter(request, response);
            }
        };
        var registration = new FilterRegistrationBean<OncePerRequestFilter>(filter);
        registration.setOrder(-200); return registration;
    }
    @Bean @ConditionalOnProperty(name="control.boundary",havingValue="proxy")
    FilterRegistrationBean<OncePerRequestFilter> httpsProxyOnly(@Value("${control.public-host}") String host) {
        if(!validPublicHost(host))throw new IllegalStateException("Set an explicit public ASCII hostname for HTTPS proxy mode");
        var filter=new OncePerRequestFilter(){
            protected void doFilterInternal(HttpServletRequest request,HttpServletResponse response,FilterChain chain)throws IOException,ServletException {
                if(!request.isSecure()||!host.equalsIgnoreCase(request.getServerName())){response.sendError(403);return;}
                response.setHeader("Cache-Control","no-store");chain.doFilter(request,response);
            }
        };
        var registration=new FilterRegistrationBean<OncePerRequestFilter>(filter);registration.setOrder(-100);return registration;
    }
    static boolean privateIpv4(String ip) {
        if (!ip.matches("\\d{1,3}(\\.\\d{1,3}){3}")) return false;
        int[] parts = java.util.Arrays.stream(ip.split("\\.")).mapToInt(Integer::parseInt).toArray();
        if (java.util.Arrays.stream(parts).anyMatch(p -> p > 255)) return false;
        return parts[0] == 10 || parts[0] == 192 && parts[1] == 168 || parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31;
    }
    static boolean validPublicHost(String host) {
        // Accept user-provided ASCII/Punycode DNS names, including IDN top-level domains.
        return host.length() <= 253 && host.contains(".") && !host.endsWith(".")
            && java.util.Arrays.stream(host.split("\\.",-1)).allMatch(
                label -> label.matches("[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?"));
    }
}
