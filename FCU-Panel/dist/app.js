'use strict';
(() => {
  const $ = id => document.getElementById(id);
  const all = selector => Array.from(document.querySelectorAll(selector));
  const set = (id, value) => { if ($(id).textContent !== String(value)) $(id).textContent = value; };
  const button = (id, label, glyph) => {
    $(id).querySelector('span').textContent = label;
    $(id).querySelector('use').setAttribute('href','#i-'+glyph);
  };
  const now = () => performance.now();
  const dash = '—';
  const names = {motion:'נתוני תנועה', environment:'סוללה וסביבה', arming:'מצב דריכה', console:'ערוץ אבחון'};
  const series = {acc:['g','תאוצה בשלושה צירים','LSM6DSL',3,1.25],
    gyro:['°/s','מהירות זוויתית','LSM6DSL',1,20],
    mag:['mG','שדה מגנטי','LIS2MDL',0,500]};
  const colors = ['#51dfc0','#89b8ff','#ffb66e'];
  const supported = Boolean(window.isSecureContext && navigator.bluetooth?.requestDevice);
  const STALE = 2800;
  let mode = 'idle', sensor = 'acc', start = 0, shown = 'overview', sessionId = 0;
  let data = {}, seen = {}, streams = {}, counts = {}, lastFail = {}, history = [], frozen = null;
  let axes = [true,true,true], offset = null, angle = null;
  let demoTimer, timeout, noteTimer, versionTimer, bootTime, clockStart = 0, pending = false;
  let hasConsole = false, incoming = '', previouslyStale = false;
  let recording = false, recorded = [], origin = '', recordedAt = '', captureStart = 0, saved = true;
  let rateCount = 0, hz = null, lastRecordNotice = -1;
  const blank = () => (mode !== 'live' && mode !== 'demo');
  const recent = (kind, t=now()) => seen[kind] !== undefined && t-seen[kind] < STALE;
  const stateLine = (label, style='') => {
    $('linkState').className = 'badge '+style;
    $('linkState').querySelector('span').textContent = label;
  };
  function notice(message='', level='info', duration=0) {
    clearTimeout(noteTimer);
    $('notice').hidden = !message;
    $('notice').dataset.level = level;
    set('notice',message);
    if (duration) noteTimer = setTimeout(() => notice(),duration);
  }
  const formatTime = seconds => {
    const parts = [Math.floor(seconds/60)%60, seconds%60];
    if (seconds >= 3600) parts.unshift(Math.floor(seconds/3600));
    return parts.map(n => String(n).padStart(2,'0')).join(':');
  };
  function log(message) {
    const line = document.createElement('li'), stamp = document.createElement('time');
    stamp.textContent = new Date().toLocaleTimeString('en-GB',{hour12:false});
    line.append(stamp,document.createTextNode(message));
    $('log').prepend(line);
    if ($('log').children.length>80) $('log').lastElementChild.remove();
  }
  function controlState() {
    const demo = mode === 'demo', busy = mode === 'connecting', live = mode === 'live';
    if (typeof FCU_STATIC !== 'undefined') {
      $('keyInputs').disabled = mode!=='idle';
      $('keysLocked').hidden = mode==='idle';
      if (live || demo) $('localKeys').open = false;
    }
    $('demoBanner').hidden = !demo;
    $('demo').disabled = live || busy;
    $('demo').classList.toggle('active',demo);
    button('demo',demo ? 'סיום הדגמה':'מצב הדגמה',demo ? 'stop':'demo');
    button('connect',live ? 'ניתוק' : busy ? 'ביטול חיבור' : 'חיבור Bluetooth',live ? 'stop':'bluetooth');
    $('connect').classList.toggle('live',live);
    $('other').disabled = busy || live || !supported;
    $('record').disabled = shown==='flight' || (!recording && (blank() || !Object.values(seen).some(t => now()-t<STALE)));
    button('record',recording?'עצירה':'הקלטה',recording?'stop':'record');
    $('record').classList.toggle('active',recording);
    $('save').disabled = recording || recorded.length === 0;
    $('zero').disabled = blank() || !recent('motion') || !angle;
    $('freeze').disabled = !frozen && (blank() || !history.length);
    all('[data-query]').forEach(b => { b.disabled = updates.busy() || !(live && hasConsole && !pending); });
  }
  function show(tab,motor) {
    if(updates.busy())return;
    if(tab==='flight' && recording) stopRecording();
    shown = tab;
    all('[data-tab]').forEach(b => {
      const current = b.dataset.tab===tab;
      if (current) b.setAttribute('aria-current','page');
      else b.removeAttribute('aria-current');
      $(b.dataset.tab).hidden = !current;
    });
    bench.show(tab,motor);
    remote.show(tab);
    render(now());
  }
  function clearSample() {
    updates.reset();
    remote.reset();
    bench.reset();
    data = {}; seen = {}; counts = {}; lastFail = {}; streams = {}; history = [];
    angle = offset = null; rateCount = 0; hz = null; previouslyStale = false;
    hasConsole = pending = false;
    incoming = ''; clearTimeout(versionTimer);
    set('response',''); set('device',dash); set('name',dash);
    set('consoleHint','התחבר לבקר כדי לבקש מידע.');
    set('time','00:00');
    $('zero').querySelector('span').textContent = 'איפוס תצוגה';
    freeze(false);
  }
  function finish(reason='החיבור נסגר') {
    sessionId++;
    clearInterval(demoTimer);
    clearTimeout(timeout);
    if (recording) stopRecording();
    mode = 'idle';
    radio.close();
    clearSample();
    stateLine('מנותק');
    log(reason);
    controlState();
    render(now());
  }
  function progress(stage, detail) {
    if (stage==='device') {
      set('device', detail); set('name',detail);
      log('נבחר התקן '+detail);
      stateLine('מתחבר','working');
      timeout = setTimeout(() => {
        finish('זמן החיבור הסתיים');
        notice('הבקר לא השלים את החיבור. סגור חיבור אחר לבקר ונסה שוב.', 'error');
      },22000);
    }
    if (stage==='gatt') log('נוצר חיבור GATT. בודק את שירותי ST.');
    if (stage==='channel') {
      streams[detail]='ממתין לנתונים';
      log('נרשמה קבלת עדכונים עבור '+names[detail]);
    }
  }
  function ready(channels, consoleOK) {
    clearTimeout(timeout);
    mode = 'live'; start = clockStart = now(); rateCount = 0;
    stateLine('מחובר','good');
    hasConsole = consoleOK;
    bench.start(false);
    streams.console = consoleOK?'זמין':'לא זמין';
    set('consoleHint',consoleOK ? 'בחר בקשת מידע להצגת תשובת הקושחה.' : 'ערוץ האבחון אינו זמין בהתקן שנבחר.');
    log('חיבור פעיל · '+channels.length+' ערוצי נתונים');
    if (channels.length<3) notice('חלק מערוצי הנתונים חסרים. פרטים בלשונית אבחון.', 'warn');
    else notice();
    controlState();
    render(now());
  }
  function onConsole(chunk) {
    bench.confirm();
    if(chunk.startsWith('DRNTEST ')){incoming='';updates.confirm()}
    remote.confirm();
    incoming = (incoming+chunk).slice(-4096);
    set('response',incoming);
    if (incoming.trim()) set('consoleHint','התקבלה תשובה מהבקר.');
  }
  const radio = new FCU.Radio(navigator.bluetooth, {
    progress, ready, packet, text:onConsole,
    reply:text=>bench.reply(text), pid:v=>bench.pid(v),
    remote:text=>remote.reply(text),
    mix:sample=>remote.mix(sample),
    trip:sample=>remote.trip(sample),
    update:text=>updates.reply(text),
    missing(kind, reason) {
      streams[kind] = 'לא זמין';
      log(names[kind]+' · '+reason);
    },
    lost() {
      finish('הקשר עם הבקר אבד');
      notice('הקשר עם הבקר אבד. אפשר להתחבר מחדש. הקלטה שבוצעה נשמרת בלשונית עד לייצוא.', 'error');
    }
  });
  const bench = BenchTools.init({radio,mode:()=>mode,now,log,clearPose(){
    angle=offset=null;
    $('zero').querySelector('span').textContent='איפוס תצוגה';
  }});
  const remote = Remote.init({radio,mode:()=>mode,now,log,finish,stateLine,
    benchBusy:()=>bench.busy() || pending});
  const updates=Updates.init({radio,log,finish,notice,show,tab:()=>shown,
    stationary:()=>mode==='live' && !pending && !bench.busy() && !remote.quiet() &&
      recent('motion') && recent('environment') && recent('arming') && !data.arming?.armed &&
      data.environment?.ratio>=905 && data.environment?.ratio<=1000,
    block(busy){
      if(busy && recording)stopRecording();
      all('[data-tab]').forEach(b=>{b.disabled=busy});
      controlState();
    }
  });
  async function connect(broad=false) {
    if (mode === 'connecting' || mode === 'live') {
      finish(); notice(); return;
    }
    if (!supported) {
      notice('גישה ל־Bluetooth אינה זמינה בחלון הזה. פתח את הפאנל ב־Chrome או Edge במחשב דרך HTTPS או השרת המקומי.', 'warn');
      return;
    }
    if (mode === 'demo') finish('ההדגמה הסתיימה');
    const key = ++sessionId;
    mode='connecting'; clearSample(); notice();
    controlState(); stateLine('בחירת התקן','working');
    log(broad?'נפתחה בחירה של כל מכשירי BLE':'מחפש התקן DRN או שירות חיישני ST');
    try {
      await radio.connect(broad);
    } catch (error) {
      if (key !== sessionId) return;
      const messages = {
        NotFoundError:'לא נבחר בקר. אם הוא לא מופיע, נסה את הרשימה המורחבת בלשונית אבחון.',
        NotAllowedError:'הגישה ל־Bluetooth לא אושרה. בדוק הרשאות בדפדפן.',
        SecurityError:'הדפדפן חסם גישה ל־Bluetooth. פתח בחלון Chrome או Edge רגיל ואשר גישה.',
        NetworkError:'חיבור ה־Bluetooth נכשל. בדוק שהבקר דולק, קרוב ואינו מחובר לטלפון.',
        'Wrong profile':'שירות ST זוהה אך אין בו ערוצי תנועה או סביבה מתאימים לקושחת V1.',
        'Missing ST service':'שירות החיישנים של ST אינו זמין בהתקן הזה. בדוק את בחירת ההתקן ואת הקושחה.',
        'No notifications':'לא התקבלה הרשאה לעדכוני חיישנים. התנתק מיישומים אחרים ונסה שוב.'
      };
      finish('החיבור לא הושלם · '+String(error.message || error.name).slice(0,180));
      notice(messages[error.message] || messages[error.name] || 'לא ניתן להתחבר. פרטים ביומן בלשונית אבחון.',error.name==='NotFoundError'?'info':'error');
    }
  }
  async function query(cmd) {
    if (!hasConsole || pending || mode!=='live' || bench.busy()) return;
    const key=sessionId;
    pending=true; incoming=''; set('response',''); set('consoleHint','ממתין לתשובה…');
    log('בקשת מידע · '+cmd); controlState();
    try {
      await radio.query(cmd);
      if (key!==sessionId) return;
      versionTimer=setTimeout(() => {
        if (key!==sessionId) return;
        pending=false;
        if (!incoming.trim()) set('consoleHint','לא התקבלה תשובה. ייתכן שהקושחה אינה תומכת בבקשה הזו.');
        controlState();
      },1400);
    } catch(error) {
      if (key!==sessionId) return;
      pending=false; set('consoleHint','הבקשה נכשלה. אפשר לנסות שוב.');
      log('שגיאה בבקשת מידע · '+error.name);
      controlState();
    }
  }

  function packet(kind,view) {
    let value;
    try { value=FCU.decode(kind,view); }
    catch(error) {
      if (lastFail[kind]!==view.byteLength) log('הודעה לא מזוהה · '+kind+' · '+view.byteLength+' B');
      lastFail[kind]=view.byteLength;
      streams[kind]='הודעה לא תקינה';
      return;
    }
    const t = now();
    const first = !data[kind];
    seen[kind]=t; data[kind]=value;
    bench.packet(kind,value,t);
    counts[kind]=(counts[kind] || 0)+1;
    if (kind === 'motion') {
      rateCount++;
      const a=FCU.tilt(value.acc);
      if (!a || !angle || !history.length || t-history.at(-1).t>500) angle=a;
      else {
        const diff = ((a.pitch-angle.pitch+540)%360)-180;
        angle = {roll:angle.roll*.8+a.roll*.2, pitch:((angle.pitch+diff*.2+540)%360)-180,norm:a.norm};
      }
      if (!history.length || t-history.at(-1).t>=24) {
        history.push({...value,t});
        if (history.length>2700) history.splice(0,150);
      }
    }
    if (recording) capture(t,kind,value);
    if (first) { log('התקבלו נתונים · '+names[kind]); controlState(); }
  }
  function demoTick() {
    if(shown==='flight') return;
    const t = (now()-bootTime)/1000;
    const roll = Math.sin(t*.83)*.43, pitch = Math.cos(t*.55)*.35;
    const values = [-Math.sin(roll)*1000,Math.sin(pitch)*Math.cos(roll)*1000,Math.cos(roll)*Math.cos(pitch)*1000,
      -110*Math.sin(t*.55),205*Math.cos(t*.83),45*Math.sin(t*1.77),
      118+81*Math.sin(t*.5),-77+53*Math.cos(t*.34),310+69*Math.sin(t*.8)];
    const frame = n => {
      const d = new DataView(new ArrayBuffer(n));
      d.setUint16(0,Math.round(t*125),true);
      return d;
    };
    const m = frame(20);
    if(bench.stationary()) values.splice(0,6,12,15,1025,19,1,4);
    bench.demoTrim().forEach((x,i)=>values[i]-=x);
    values.forEach((v,i)=>m.setInt16(2+2*i,Math.round(v+3*Math.sin(t*25+i)),true));
    packet('motion',m);
    if(counts.motion%8===1) {
      const env=frame(12);
      env.setInt32(2,Math.round(101238+17*Math.sin(t*.46)),true);
      env.setUint16(6,Math.round(929+2*Math.sin(t*.42)),true);
      env.setInt16(8,248,true);
      env.setInt16(10,Math.round(-52+5*Math.sin(t))*10,true);
      packet('environment',env);
      packet('arming',frame(3));
    }
  }
  function demo() {
    if (mode==='demo') { finish('ההדגמה הסתיימה'); notice(); return; }
    if (mode!=='idle') return;
    ++sessionId; mode='demo'; clearSample(); notice();
    bench.start(true);
    stateLine('הדגמה','working'); set('device','DEMO'); set('name','DEMO');
    set('consoleHint','בקשות למכשיר זמינות רק בחיבור לבקר אמיתי.');
    streams.console='הדגמה';
    bootTime=start=clockStart=now();
    demoTick(); demoTimer=setInterval(demoTick,40);
    log('הופעלה הדגמה עם נתונים מדומים'); controlState(); show(shown==='flight'?'flight':'overview');
  }

  const header = 'source,received_ms,device_tick_8ms,stream,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,mx_mG,my_mG,mz_mG,volts_est,ratio_1000,pressure_hPa,temp_C,rssi_dBm,armed';
  function capture(t,kind,v) {
    const row=[origin,Math.round(t-captureStart),v.tick,kind,...Array(15).fill('')];
    if (kind==='motion') row.splice(4,9,...v.acc,...v.gyro,...v.mag);
    if (kind==='environment') row.splice(13,5,v.volts?.toFixed(3),v.ratio,v.pressure,v.temp,v.rssi);
    if (kind==='arming') row[18]=Number(v.armed);
    recorded.push(row.join(','));
    if (recorded.length>=60000) {
      stopRecording();
      notice('הקלטת 60,000 הודעות. ייצא את הקובץ לפני התחלת הקלטה נוספת.','warn');
    }
  }
  function stopRecording() {
    recording=false;
    log('הקלטה הסתיימה · '+recorded.length+' הודעות');
    controlState();
  }
  function toggleRecording() {
    if (recording) { stopRecording(); return; }
    if (blank() || !Object.values(seen).some(t => now()-t < STALE)) return;
    if (!saved && recorded.length && !window.confirm('ההקלטה הקודמת טרם יוצאה. להחליף אותה בהקלטה חדשה?')) return;
    recorded=[]; recording=true; saved=false;
    origin = mode==='demo'?'DEMO':'BLE';
    captureStart=now(); recordedAt=new Date().toISOString().replace(/[:.]/g,'-');
    log('הקלטה החלה · '+origin); controlState();
  }
  function download() {
    if (!recorded.length || recording) return;
    const blob=new Blob([header+'\r\n'+recorded.join('\r\n')+'\r\n'],{type:'text/csv;charset=utf-8'});
    const anchor=document.createElement('a');
    anchor.href=URL.createObjectURL(blob);
    anchor.download='FCU-V1-'+origin+'-'+recordedAt+'.csv';
    document.body.appendChild(anchor); anchor.click(); anchor.remove();
    setTimeout(()=>URL.revokeObjectURL(anchor.href),20000);
    saved=true; log('נוצר קובץ CSV · '+origin+' · '+recorded.length+' הודעות');
  }
  function freeze(hold) {
    frozen = hold ? {t:now(),samples:history.slice()} : null;
    $('freeze').querySelector('use').setAttribute('href',hold?'#i-demo':'#i-pause');
    $('freeze').title = hold?'המשך עדכון הגרף':'הקפאת הגרף בלבד';
    $('freeze').setAttribute('aria-label',$('freeze').title);
    $('freeze').setAttribute('aria-pressed',String(hold));
  }
  function graph(t) {
    const [,caption,chip,precision,base]=series[sensor];
    const end = frozen?.t ?? t;
    const duration = Number($('span').value)*1000;
    const samples = (frozen?.samples || history).filter(s=>s.t>=end-duration);
    const last = samples.at(-1);
    const fresh = last && end-last.t<STALE;
    set('chipName',chip);
    set('graphName',frozen?'הגרף מושהה · הקבלה ממשיכה':caption);
    $('empty').hidden = !!last;
    set('emptyHead',blank()?'אין נתונים עדיין':'ממתין לנתוני תנועה');
    set('emptyText',blank()?'חבר את הבקר או הפעל מצב הדגמה':'אפשר לבדוק את מצב הערוץ בלשונית אבחון');
    for(let i=0;i<3;i++) set('a'+i,fresh?last[sensor][i].toFixed(precision):dash);
    const canvas=$('graph');
    const ctx=canvas.getContext('2d');
    if (!ctx) return;
    const {width:w,height:h}=canvas.getBoundingClientRect();
    if (w<50 || h<30) return;
    const pixel=Math.min(window.devicePixelRatio||1,3);
    if(canvas.width!==Math.round(w*pixel) || canvas.height!==Math.round(h*pixel)) {
      canvas.width=Math.round(w*pixel); canvas.height=Math.round(h*pixel);
    }
    ctx.setTransform(pixel,0,0,pixel,0,0);
    ctx.clearRect(0,0,w,h);
    const l=47,r=w-12,u=14,b=h-26;
    let max=0;
    for (const point of samples) for(let i=0;i<3;i++) {
      if(axes[i]) max=Math.max(max,Math.abs(point[sensor][i]));
    }
    let span=base;
    if (max>base*.97) {
      const n=10**Math.floor(Math.log10(max));
      span=Math.ceil((max*1.06)*4/n)*n/4;
    }
    ctx.font='12px Consolas,monospace';
    ctx.textBaseline='middle'; ctx.fillStyle='#94a9c0';
    for (let i=0;i<=4;i++) {
      const y=u+(b-u)*i/4;
      ctx.beginPath();ctx.moveTo(l,y);ctx.lineTo(r,y);
      ctx.strokeStyle=i===2?'#43546a':'#28374b';ctx.lineWidth=1;ctx.stroke();
      ctx.textAlign='right';
      ctx.fillText(String(+(span*(1-i/2)).toFixed(2)),l-8,y);
    }
    const steps=w<400?4:5;
    for(let j=0;j<=steps;j++){
      const x=l+(r-l)*j/steps;
      ctx.beginPath();ctx.moveTo(x,u);ctx.lineTo(x,b);ctx.strokeStyle='#263448';ctx.stroke();
      ctx.textAlign=j===steps?'right':j===0?'left':'center';
      ctx.fillText((+((j/steps-1)*duration/1000).toFixed(1))+'s',x,b+16);
    }
    if(!last) return;
    for(let i=0;i<3;i++){
      if (!axes[i]) continue;
      ctx.strokeStyle=ctx.fillStyle=colors[i];
      ctx.beginPath();ctx.lineWidth=2;ctx.lineJoin='round';
      let prev=null,x=0,y=0;
      for(const p of samples) {
        x=r-(end-p.t)/duration*(r-l);
        y=(b+u)/2-p[sensor][i]*(b-u)/(span*2);
        if(prev===null || p.t-prev>650) ctx.moveTo(x,y);
        else ctx.lineTo(x,y);
        prev=p.t;
      }
      ctx.stroke();
      ctx.beginPath();ctx.arc(x,y,3,0,Math.PI*2);ctx.fill();
    }
  }
  function pose(t) {
    const valid=recent('motion',t)&&angle;
    const roll=valid?((angle.roll-(offset?.roll||0))%360+540)%360-180:0;
    const pitch=valid?((angle.pitch-(offset?.pitch||0))%360+540)%360-180:0;
    const deg=n=>Math.abs(n)<.05?'0.0°':n.toFixed(1)+'°';
    set('roll', valid?deg(roll):dash); set('pitch',valid?deg(pitch):dash);
    set('poseNote',!valid?'ממתין לנתוני תנועה':Math.abs(angle.norm-1)>.18?'תנועה חזקה · הדיוק מוגבל':offset?'הטיה ביחס לאיפוס המקומי':'הטיה לפי מד התאוצה');
    $('board').style.transform='rotateX(44deg) rotateZ(-22deg) rotateY('+(-roll)+'deg) rotateX('+pitch+'deg)';
  }
  function render(t) {
    bench.render(t);
    remote.render(t);
    const active = !blank();
    const freshMotion = recent('motion',t);
    if (active && t-clockStart>=1000) {
      hz=Math.round(rateCount*1000/(t-clockStart)); clockStart=t; rateCount=0;
    }
    if(mode==='live') {
      const stale=!updates.busy() && !remote.quiet() && t-start>STALE && !Object.values(seen).some(ts => t-ts<STALE);
      if (stale!==previouslyStale) {
        if(!remote.quiet()){
          stateLine(stale?'ללא עדכונים':'מחובר',stale?'working':'good');
          log(stale?'אין הודעות חדשות מהבקר':'התקבלו שוב עדכונים');
        }
        previouslyStale=stale;
      }
    }
    const recLabel=recorded.length ? origin+' · '+recorded.length.toLocaleString('en-US')+' הודעות' : '';
    if (lastRecordNotice!==recLabel) { set('sampleCount',recLabel); lastRecordNotice=recLabel; }
    if (shown==='overview') {
      const env = recent('environment',t) ? data.environment : null;
      const value = (n,d) => Number.isFinite(n)?n.toFixed(d):dash;
      set('volts',FCU.voltageText(env)); set('pressure',value(env?.pressure,1));
      set('temp',value(env?.temp,1)); set('rssi',value(env?.rssi,0));
      const low = !!env?.volts && env.volts<=3.45;
      const high = env?.ratio>1000;
      const missing = !!env && env.volts==null;
      $('volts').classList.toggle('danger',missing || low || high);
      set('voltsDesc',missing?'אין קריאת מתח תקינה':high?'מעל 4.20 וולט · בדוק במולטימטר':
        low?'מתח נמוך · בדוק במולטימטר':'הערכה מדיווח הבקר');
      set('pressureDesc',env && env.pressure==null?'אין קריאת לחץ תקינה':'חיישן לחץ ברומטרי');
      set('tempDesc',!env?'חיישן הלחץ LPS22HB':env.temp==null?'אין קריאת טמפרטורה תקינה':mode==='demo'?'נתוני הדגמה':
        $('name').textContent==='DRNTEST'?'קריאה בזמן אמת':'ייתכן שזו קריאת האתחול');
      const arm = recent('arming',t)?data.arming.armed:null;
      set('armed',arm===null?dash:arm?'דרוך':'לא דרוך');
      $('armed').className = arm===null?'':arm?'danger':'good';
      set('rate',freshMotion && hz!==null?hz+' Hz':dash);
      set('time',active?formatTime(Math.floor((t-start)/1000)):'00:00');
      pose(t);graph(t);
    } else if (shown==='diagnostics') {
      for(const kind of Object.keys(names)){
        const fresh=recent(kind,t);
        set('stream-'+kind,counts[kind]?(fresh?counts[kind].toLocaleString('en-US')+' הודעות':'אין עדכון אחרון'):(streams[kind]||dash));
        $('stream-'+kind).className=fresh?'good':counts[kind]?'working':'';
      }
    }
    $('record').disabled = shown==='flight' || updates.busy() || (!recording && (!active || !Object.values(seen).some(ts=>t-ts<STALE)));
    $('freeze').disabled = !frozen && (!active || !history.length);
    $('zero').disabled = !active || !freshMotion || !angle;
  }

  $('connect').onclick = () => connect();
  $('other').onclick = () => connect(true);
  $('demo').onclick = demo;
  $('record').onclick = toggleRecording;
  $('save').onclick = download;
  $('clear').onclick = () => $('log').replaceChildren();
  $('zero').onclick = () => {
    if(!angle || !recent('motion')) return;
    offset=offset?null:{...angle};
    $('zero').querySelector('span').textContent=offset?'ביטול איפוס':'איפוס תצוגה';
    log(offset?'נקודת הייחוס שונתה בתצוגה המקומית':'נקודת הייחוס שוחזרה');
    render(now());
  };
  $('freeze').onclick = () => { freeze(!frozen); render(now()); };
  $('span').onchange = () => render(now());
  all('[data-tab]').forEach(b=>b.onclick=()=>show(b.dataset.tab));
  const topics=all('#bleDocs details');
  function updateTopics(){
    const visible=topics.filter(d=>!d.hidden);
    $('bleEmpty').hidden=visible.length>0;
    $('bleToggle').disabled=!visible.length;
    $('bleToggle').textContent=visible.length && visible.every(d=>d.open)?'סגירת כל הנושאים':'פתיחת כל הנושאים';
  }
  topics.forEach(d=>d.addEventListener('toggle',updateTopics));
  $('bleSearch').oninput=()=>{
    const query=$('bleSearch').value.trim().toLowerCase();
    topics.forEach(d=>{
      d.hidden=!d.textContent.toLowerCase().includes(query);
      d.open=!!query && !d.hidden;
    });
    updateTopics();
  };
  $('bleToggle').onclick=()=>{
    const open=topics.some(d=>!d.hidden && !d.open);
    topics.forEach(d=>{if(!d.hidden)d.open=open});
    updateTopics();
  };
  all('[data-go]').forEach(b=>b.onclick=()=>{
    if(updates.busy())return;
    const dest=b.dataset.go;
    show(dest,dest==='motors'?MotorWiki.selected():undefined);
    if(dest==='wiki')MotorWiki.select($('plugFocus').dataset.m);
    document.querySelector('[data-tab][aria-current]').focus();
  });
  all('[data-query]').forEach(b=>b.onclick=()=>query(b.dataset.query));
  all('[data-sensor]').forEach(b => b.onclick=()=>{
    sensor=b.dataset.sensor;
    all('[data-sensor]').forEach(k=>k.setAttribute('aria-pressed',String(k===b)));
    all('.legend small').forEach(unit=>unit.textContent=series[sensor][0]);
    render(now());
  });
  all('[data-axis]').forEach(b=>b.onclick=()=>{
    const i=Number(b.dataset.axis);
    if(axes[i]&&axes.filter(Boolean).length===1) axes=[true,true,true];
    else axes[i]=!axes[i];
    all('[data-axis]').forEach((el,index)=>el.setAttribute('aria-pressed',String(axes[index])));
    render(now());
  });
  window.addEventListener('resize',()=>render(now()));
  window.addEventListener('pagehide',()=>{if(mode!=='idle') finish();});
  window.addEventListener('beforeunload',e=>{if(!saved && recorded.length){ e.preventDefault();e.returnValue=true; }});
  set('support',supported?'הדפדפן תומך ב־Web Bluetooth. בחר בבקר שלך בחלון הבחירה של הדפדפן.':'Web Bluetooth אינו זמין בחלון הזה. נסה חלון Chrome או Edge רגיל במחשב.');
  if(!supported) notice('לתקשורת Bluetooth פתח את הפאנל ב־Chrome או Edge במחשב. ההדגמה זמינה גם כאן.','info');
  clearSample(); controlState(); log('הפאנל מוכן'); render(now());
  const initialView=new URLSearchParams(location.search).get('view');
  if(initialView==='update')show('diagnostics');
  else if(all('[data-tab]').some(b=>b.dataset.tab===initialView))show(initialView);
  setInterval(()=> {
    if (!document.hidden && mode!=='idle') render(now());
  },50);
})();
