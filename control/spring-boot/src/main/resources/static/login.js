'use strict';
(async () => {
  const message = document.getElementById('login-message');
  try {
    const response = await fetch('/api/csrf', {cache:'no-store'});
    if (!response.ok) throw new Error();
    const csrf = await response.json();
    const field = document.getElementById('csrf'); field.name = csrf.parameterName; field.value = csrf.token;
    document.getElementById('submit').disabled = false;
    message.textContent = new URLSearchParams(location.search).has('error') ? '암호를 확인해 주세요.' : '접속 암호는 서버의 control/.local/access.txt에 있습니다.';
  } catch { message.textContent = '서버에 연결할 수 없습니다. 페이지를 다시 열어 주세요.'; }
})();
