'use strict';
const el = id => document.getElementById(id);
const format = value => value ? new Intl.DateTimeFormat('ko-KR', {dateStyle:'short',timeStyle:'medium',timeZone:'Asia/Seoul'}).format(new Date(value)) : '—';
let csrf, busy = false, ready = false, selectedAction = null, historySignature = '';
const labels = {ACCEPTED:'API 접수',DISPATCH_STARTED:'송신 시도 기록됨',FUNCTION_RETURNED:'함수 반환 확인',RESULT_UNKNOWN:'송신 결과 미확인',WRITE_UNCERTAIN:'부분 송신/결과 미확인',DEVICE_UNAVAILABLE:'장치 준비 안 됨 · 미전송',EXPIRED:'만료 · 미전송',COOLDOWN_NOT_SENT:'연속 클릭 제한 · 미전송',INTERRUPTED_NOT_RETRIED:'서버 재시작 · 재전송 안 함',BUSY:'다른 명령 처리 중'};
Object.assign(labels,{DEVICE_VALIDATED_NO_IR:'장치 검증 통과 · 실제 IR 송신 없음',DEVICE_REJECTED:'장치에서 명령 거부',SESSION_CHANGED_NOT_SENT:'장치 세션 변경 · 미전송',PUBLISHED_RESULT_UNKNOWN:'MQTT 발행 시도 · 장치 결과 미확인',PUBLISH_RESULT_UNKNOWN:'MQTT 결과 불확실 · 재전송 안 함'});
function notice(message, warn=false) { el('notice').textContent=message; el('notice').className='notice'+(warn?' warn':''); }
function buttons() { el('fan-on').disabled=el('off').disabled=busy||!ready; }
async function api(path, body) {
  const options={cache:'no-store',headers:{}};
  if(body!==undefined) { options.method='POST'; options.headers={'Content-Type':'application/json',[csrf.headerName]:csrf.token};options.body=JSON.stringify(body); }
  const response=await fetch(path,options);
  if(response.status===401) { location.href='/login.html';throw new Error('로그인이 필요합니다.'); }
  if(!response.ok) { let data={};try{data=await response.json();}catch{}throw new Error(data.message||data.detail||`요청 처리 실패 (${response.status}). 자동 재송신하지 않습니다.`); }
  return response.json();
}
function node(tag, text, className) {const n=document.createElement(tag);if(text!==undefined)n.textContent=text;if(className)n.className=className;return n;}
function metric(value) {return value==null||!Number.isFinite(Number(value))?'—':Number(value).toFixed(1);}
function age(seconds) {
  if(seconds==null||!Number.isFinite(Number(seconds)))return '—';
  const n=Math.abs(Number(seconds));
  const text=n<60?`${Math.floor(n)}초`:n<3600?`${Math.floor(n/60)}분 ${Math.floor(n%60)}초`:`${Math.floor(n/3600)}시간 ${Math.floor(n%3600/60)}분`;
  return seconds<0?`서버보다 미래 ${text} · 시각 확인 필요`:`${text} 전`;
}
function renderWeather(w) {
  w=w||{status:'UNAVAILABLE',collectionStatus:'UNKNOWN'};
  const o=w.observation||{}, f=w.lastFetch||{};
  el('weather-region').textContent=w.region?`${w.region} (${w.nx}, ${w.ny})`:'우리 동네 대표 격자';
  el('outdoor-temperature').textContent=metric(o.temperature);el('outdoor-humidity').textContent=metric(o.humidity);
  el('weather-base').textContent=format(o.observedAt);el('weather-fetched').textContent=format(o.fetchedAt);
  el('weather-base-age').textContent=age(o.baseAgeSeconds);el('weather-fetch-age').textContent=age(o.fetchAgeSeconds);
  el('weather-freshness').textContent={RECENT:'예정 기준자료 저장됨',STALE:'이전 기준자료',CLOCK_SUSPECT:'기준시각 확인 필요',NO_DATA:'자료 없음',UNAVAILABLE:'날씨 DB 조회 실패'}[w.status]||'자료 상태 미확인';
  const fetchLabels={FETCHED:'성공',API_ERROR:'기상청 응답 오류',HTTP_ERROR:'서버 응답 오류',TRANSPORT_ERROR:'통신 실패',INVALID_RESPONSE:'자료 해석 실패'};
  el('weather-fetch-status').textContent=w.status==='UNAVAILABLE'?'조회 상태 미확인':f.status?(fetchLabels[f.status]||'조회 상태 미확인'):'조회 기록 없음';
  el('weather-last-attempt').textContent=format(f.receivedAt);
  const messages={RECENT:`시간별 기준자료와 제공 지연 ${w.availabilityDelayMinutes??'미확인'}분을 고려한 최신 저장 자료입니다.`,STALE:`현재 예정 기준시각 ${format(w.expectedBaseAt)}의 자료가 없습니다. 표시된 값은 이전 자료이며, 원인은 미확인입니다.`,CLOCK_SUSPECT:'자료 기준시각이 서버보다 미래입니다. 시각을 확인해 주세요.',NO_DATA:'해당 격자의 저장된 관측 자료가 없습니다.',UNAVAILABLE:'날씨 DB 조회에 실패했습니다. 실내 수집과 수동 제어 상태는 별도로 확인하세요.'};
  el('weather-message').textContent=(messages[w.status]||'날씨 상태를 확인해 주세요.')+(o.qualityStatus==='MISSING_VALUES'?' 이 자료에는 결측값이 있습니다. —는 0이 아닙니다.':'');
  el('weather-collection').textContent=w.collectionStatus==='LAST_FETCH_FAILED'?`최근 날씨 조회가 실패했습니다 (요청 기준 ${format(f.requestedBaseAt)}). 관측값이 있으면 이전 저장 자료를 유지해 보여줍니다.`:w.collectionStatus==='LAST_FETCH_SUCCEEDED'?'최근 실제 조회는 성공했습니다. 예약 작업의 현재 실행 여부는 DB만으로 확정하지 않습니다.':w.collectionStatus==='NO_FETCH'?'실제 조회 기록이 없습니다.':'조회 실패 상태는 미확인입니다.';
}
const timeLabels={SYNCED:'동기화된 시각',HOLDOVER:'동기화 후 24시간 초과 · 오차 가능',ESTIMATED:'나중에 계산한 추정 시각',UNVERIFIED:'동기화 여부 기록 없음',UNKNOWN:'시각을 알 수 없음'};
const resetLabels={POWER_ON:'전원 켜짐',BROWNOUT:'전압 부족',SOFTWARE:'소프트웨어 재시작',CRASH:'프로그램 오류',WATCHDOG:'멈춤 감지',OTHER:'기타'};
function duration(seconds) {const n=Math.floor(Number(seconds));return !Number.isFinite(n)?'—':n<60?`${n}초`:n<3600?`${Math.floor(n/60)}분 ${n%60}초`:n<86400?`${Math.floor(n/3600)}시간 ${Math.floor(n%3600/60)}분`:`${Math.floor(n/86400)}일 ${Math.floor(n%86400/3600)}시간`;}
function renderHealth(h) {
  const list=el('health-list');list.replaceChildren();
  const row=(name,value)=>{const d=node('div');d.append(node('dt',name),node('dd',value));list.append(d);};
  if(h.status!=='OK'){el('health-state').textContent='조회 실패';el('health-message').textContent='장치 상태와 품질 정보를 읽지 못했습니다.';return;}
  const d=h.device,x=h.lastDay,has=v=>v!=null;
  if(d){
    row('장치 마지막 보고 (KST)',format(h.deviceReportedAt));
    if(has(d.firmware))row('펌웨어 / 가동 시간',`${d.firmware} / ${duration(d.uptime_s)}`);
    if(has(d.rssi))row('Wi-Fi 신호',`${d.rssi} dBm`);
    if(has(d.stored_readings))row('미전송 데이터',`${d.stored_readings}건`+(d.storage_capacity?` · 저장소 ${(100*d.stored_readings/d.storage_capacity).toFixed(1)}%`:''));
    if(has(d.dropped_readings))row('확인된 유실',`${d.dropped_readings}건`);
    if(has(d.unreadable_slots))row('확인 불가 칸',`${d.unreadable_slots}개`);
    if(has(d.ack_retries))row('저장 확인 재시도',`${d.ack_retries}회`);
    if(has(d.boot_total))row('누적 부팅 / 마지막 원인',`${d.boot_total}회 / ${resetLabels[d.reset_reason]||d.reset_reason||'—'}`);
    if(has(d.clock_synced_at))row('마지막 시각 동기화 (KST)',d.clock_synced_at?format(typeof d.clock_synced_at==='number'?d.clock_synced_at*1000:d.clock_synced_at):'없음');
  }
  row('최근 24시간에 받은 측정값',`${x.readings}건`);
  // Between two received values a gap is certain; after the last one nothing is known yet.
  row('측정 공백 (90초 초과)',!has(x.since_last_seconds)?'확인 불가':x.gaps?`${x.gaps}번 · 최대 ${duration(x.longest_gap_seconds)}`:'받은 값 사이에는 없음');
  if(x.since_last_seconds>90)row('마지막 측정 이후',`${duration(x.since_last_seconds)} · 확인 불가`);
  row('재부팅 (측정값 기준)',`${x.restarts}번`);
  row('중복 / 충돌 / 격리',`${x.duplicates} / ${x.conflicts} / ${x.quarantined}건`);
  if(x.without_time)row('시각을 모르는 값',`${x.without_time}건`);
  if(x.recovered_readings)row('마지막 밀린 값 복구',`${x.recovered_readings}건 · ${duration(x.recovery_seconds)}`);
  el('health-state').textContent=!d?'보고 기록 없음':h.deviceConnected?'연결됨':'보고 끊김';
  el('health-message').textContent=(!d?'장치 상태가 아직 저장되지 않았습니다. ':h.deviceConnected?'':'장치 보고가 3분 넘게 없습니다. 위 값은 마지막 보고 당시 정보입니다. ')+'이 PC가 꺼져 있는 동안에는 알림을 보낼 수 없고, 다시 켜면 그동안의 공백과 재부팅이 여기에 표시됩니다.';
}
async function refreshHealth() {try{renderHealth(await api('/api/health'));}catch{renderHealth({status:'UNAVAILABLE'});}}
function renderHistory(commands) {
  const signature=JSON.stringify(commands);if(signature===historySignature)return;historySignature=signature;
  const list=el('history-list');list.replaceChildren();
  if(!commands.length){list.append(node('p','아직 명령이 없습니다.','empty'));return;}
  for(const c of commands) {
    const article=node('article',undefined,'command');const head=node('div',undefined,'section-head');head.append(node('h2',c.action==='OFF'?'OFF':'송풍 ON'),node('span',format(c.acceptedAt),'muted'));article.append(head,node('p',`ID ${c.id} · 유효기간 ${format(c.expiresAt)}`,'id'));
    if(c.validationOnly)article.append(node('p','자동 검증 기록 · 실제 IR 송신 없음','muted'));
    const steps=node('div',undefined,'steps');
    const lines=[['API 접수',format(c.acceptedAt)],['ESP32 결과',labels[c.status]||c.status],['GPIO27 재수신',c.esp32?.matchingCapture?'코드 일치 캡처 확인':'확인되지 않음']];
    if(c.esp32?.transport==='MQTT')lines.splice(1,0,['MQTT 발행 시도',format(c.esp32.publishedAt)]);
    const observations=c.observations||[];const last=observations.at(-1);
    lines.push(['사용자 실제 확인',last?({OFF:'꺼짐',FAN_ON:'송풍으로 켜짐',NO_CHANGE:'반응 없음',UNKNOWN:'미확인'}[last.result]+' · '+format(last.reportedAt)):'미확인']);
    for(const [a,b] of lines){const row=node('div');row.append(node('span',a),node('span',b));steps.append(row);}article.append(steps);
    if(c.dispatchStartedAt && (!c.esp32 || c.esp32.writeStartedAt || c.esp32.publishedAt)) {
      const form=node('form',undefined,'observation');form.append(node('p','직접 본 반응을 기록하세요. 이 버튼은 IR을 보내지 않습니다.'));
      const select=node('select');select.setAttribute('aria-label','실제 관찰 결과');for(const [value,text] of [['UNKNOWN','결과 선택: 미확인'],['FAN_ON','실제로 송풍으로 켜짐'],['OFF','실제로 꺼짐'],['NO_CHANGE','반응 없음']]){const option=node('option',text);option.value=value;select.append(option);}
      const note=node('input');note.maxLength=300;note.placeholder='선택 메모: 삐 소리, 표시등, 바람';note.setAttribute('aria-label','관찰 메모');const save=node('button','관찰 결과만 저장');save.type='submit';form.append(select,note,save);
      form.addEventListener('submit',async e=>{e.preventDefault();save.disabled=true;try{await api(`/api/commands/${c.id}/observations`,{result:select.value,note:note.value});notice('사용자 관찰을 저장했습니다. 추가 송신은 없습니다.');await refresh();}catch(error){notice(error.message,true);save.disabled=false;}});article.append(form);
    }
    const details=node('details');details.append(node('summary','기술 기록 / 전체 관찰 이력'),node('pre',JSON.stringify({status:c.status,esp32:c.esp32,observations},null,2)));article.append(details);list.append(article);
  }
}
async function refresh() {
  try {
    const [status,commands]=await Promise.all([api('/api/status'),api('/api/commands')]);
    const s=status.sensor,t=status.transport;ready=t.ready;buttons();
    el('temperature').textContent=metric(s.temperature);el('humidity').textContent=metric(s.humidity);
    el('received').textContent=format(s.received_at);el('event-time').textContent=format(s.event_time);el('sequence').textContent=s.ingestId?`${s.sequence??'—'} / ${s.ingestId}`:'—';
    el('event-age').textContent=age(s.eventAgeSeconds);el('time-quality').textContent=timeLabels[s.timeQuality]||'—';el('received-age').textContent=age(s.ageSeconds);
    el('freshness').textContent={RECENT:'최근 데이터',BACKLOG:'밀린 값 수신 중',STALE:'오래된 데이터',UNAVAILABLE:'DB 연결 확인 필요',NO_DATA:'데이터 없음'}[s.status]||s.status;
    el('sensor-message').textContent=s.status==='STALE'?'마지막 측정 후 3분 이상 지났습니다. 표시된 값은 과거 측정이며, 공백 원인은 미확인입니다.':s.status==='BACKLOG'?'장치에 쌓였던 값을 받고 있습니다. 표시된 값은 현재 온습도가 아닙니다.':s.status==='RECENT'?'최근 유효한 실제 ESP32 데이터입니다.':s.status==='UNAVAILABLE'?'실내 DB 조회에 실패했습니다.':'저장된 유효 센서 데이터가 없습니다.';
    el('sensor-collection').textContent=s.collectionStatus==='LATEST_INVALID'?`최근 수신 데이터 해석 실패 (${format(s.latestReceivedAt)}). 표시값은 마지막 유효 데이터입니다.`:s.latestWithoutTime?'방금 받은 값은 측정 시각을 알 수 없어 최신 값으로 쓰지 않습니다.':'미전송 건수와 재부팅은 아래 장치와 데이터 품질에 표시합니다.';
    renderWeather(status.weather);
    el('device').textContent=t.validationOnly?'송신 없는 검증 모드':t.ready?'명령 준비':t.connected?'센서 출력 대기':'ESP32 연결 필요';el('transport').textContent=t.detail;renderHistory(commands);
  } catch(error) {ready=false;buttons();el('freshness').textContent=el('weather-freshness').textContent='화면 조회 실패';el('sensor-message').textContent=el('weather-message').textContent='화면 갱신에 실패했습니다. 남아 있는 값과 경과 시간은 마지막 성공 조회 당시 정보입니다.';notice('서버 연결 또는 상태 조회 실패. IR을 자동 재송신하지 않습니다.',true);}
}
function openConfirm(action){if(busy||!ready)return;selectedAction=action;el('confirm').returnValue='cancel';el('confirm-title').textContent=action==='OFF'?'에어컨을 끌까요?':'송풍으로 켤까요?';el('confirm').showModal();}
el('fan-on').addEventListener('click',()=>openConfirm('FAN_ON'));el('off').addEventListener('click',()=>openConfirm('OFF'));
el('confirm').addEventListener('close',async()=>{
  if(el('confirm').returnValue!=='send'||busy||!selectedAction)return;
  const action=selectedAction;selectedAction=null;busy=true;buttons();let id;
  try {
    const intent=await api('/api/intents',{action});id=intent.id;
    notice('명령을 한 번 전달하고 있습니다. 실제 반응을 관찰해 주세요.');
    const result=await api('/api/commands',{id});notice(`${labels[result.status]||result.status}. 실제 동작은 직접 확인하고 이력에 기록해 주세요.`,result.status!=='FUNCTION_RETURNED');
  } catch(error) {notice(`${error.message}${id?' 요청 ID '+id+'의 이력을 확인하세요.':''} 다시 보내지 않았습니다.`,true);}
  finally {await refresh();setTimeout(()=>{busy=false;buttons();},5000);}
});
el('logout').addEventListener('click',async()=>{const form=new URLSearchParams({[csrf.parameterName]:csrf.token});await fetch('/logout',{method:'POST',body:form});location.href='/login.html';});
(async()=>{try{csrf=await api('/api/csrf');notice('명령은 버튼 확인 후 한 번만 전송됩니다.');await refresh();await refreshHealth();setInterval(refreshHealth,60000);}catch(error){notice(error.message,true);}const poll=async()=>{await refresh();setTimeout(poll,5000);};setTimeout(poll,5000);})();
