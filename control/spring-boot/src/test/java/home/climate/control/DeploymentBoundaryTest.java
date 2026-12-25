package home.climate.control;

import static org.junit.jupiter.api.Assertions.*;
import java.util.concurrent.atomic.AtomicBoolean;
import org.junit.jupiter.api.Test;
import org.springframework.mock.web.*;

class DeploymentBoundaryTest {
    @Test void unknownModeAndInvalidPublicHostFailClosed() {
        var boundary=new LanBoundary();
        assertEquals("lan",boundary.verifiedBoundaryMode("lan"));
        assertEquals("proxy",boundary.verifiedBoundaryMode("proxy"));
        assertThrows(IllegalStateException.class,()->boundary.verifiedBoundaryMode("typo"));
        assertThrows(IllegalStateException.class,()->boundary.httpsProxyOnly(""));
        assertTrue(LanBoundary.validPublicHost("control.xn--example.xn--3e0b707e"));
        assertFalse(LanBoundary.validPublicHost("control..invalid"));
        assertFalse(LanBoundary.validPublicHost("control.example.invalid:443"));
    }
    @Test void proxyModeRequiresHttpsAndExactConfiguredHost()throws Exception {
        var filter=new LanBoundary().httpsProxyOnly("control.example.invalid").getFilter();
        for(var input:new Object[][]{{false,"control.example.invalid",false},{true,"other.example.invalid",false},{true,"control.example.invalid",true}}) {
            var request=new MockHttpServletRequest();request.setSecure((Boolean)input[0]);request.setServerName((String)input[1]);
            var response=new MockHttpServletResponse();var called=new AtomicBoolean();
            filter.doFilter(request,response,(q,s)->called.set(true));
            assertEquals((Boolean)input[2],called.get());if(!called.get())assertEquals(403,response.getStatus());
        }
    }
}
