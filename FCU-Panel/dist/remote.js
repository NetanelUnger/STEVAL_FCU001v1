'use strict';
const Remote = (() => {
  const HOLD_MS=1000;
  const arrows=['ArrowRight','ArrowLeft','ArrowUp','ArrowDown'];
  // Differences of mean PWM in percentage points. Order on the frame,
  // facing forward: M3 M2 in front, M4 M1 at the rear.
  function tiltDifferences([m1,m2,m3,m4]){
    return [((m3+m4)-(m1+m2))/2,((m1+m4)-(m2+m3))/2].map(x=>Math.round(x*10)/10);
  }
  const clip=(v,lo,hi)=>Math.min(hi,Math.max(lo,v));
  const wait=ms=>new Promise(resolve=>setTimeout(resolve,ms));
  function header(live,seq,values,sport=false) {
    if(typeof live!=='boolean' || typeof sport!=='boolean' || !Number.isInteger(seq) || seq<0 || seq>=65535 ||
       values.length!==4 || !values.every((v,i)=>Number.isInteger(v) && v>=(i?-100:0) && v<=100) ||
       (!seq && values.some(Boolean))) throw Error('Invalid controls');
    return new Uint8Array([sport?0xf5:0xf3,Number(live),seq&255,seq>>8,...values]);
  }
  async function signed(nonce,head) {
    if(!/^[a-f0-9]{16}$/.test(nonce)) throw Error('Invalid nonce');
    const body=new Uint8Array(16);
    body.set(nonce.match(/../g).map(s=>parseInt(s,16)));
    body.set(head,8);
    if(typeof FCU_STATIC==='undefined'){
      const res=await fetch('/remote/sign',{method:'POST',body,cache:'no-store',redirect:'error',
        headers:{'Content-Type':'application/octet-stream'},signal:AbortSignal.timeout(180)});
      const tag=new Uint8Array(await res.arrayBuffer());
      if(!res.ok || tag.length!==12) throw Error('Signer unavailable');
      return new Uint8Array([...head,...tag]);
    }
    return StaticSigner.sign(body);
  }
  const faults={
    'R:LINK':'אין רצף פקודות. בדוק את הקישור ונסה שוב.',
    'R:LEVEL':'לא נקבע אופק. הנח את השלדה ישר, המתן שנייה ללא תנועה ונסה שוב. אם זה חוזר, בדוק את כיול האופק.',
    'R:IMU':'אין דגימות תנועה תקינות. בדוק את החיישן בסקירה.',
    'R:BAT':'מתח הסוללה מחוץ לטווח המותר. בדוק במולטימטר.',
    'R:TILT':'הבקר זיהה הטיה או סיבוב חריגים.',
    'R:IDLE':'זמן ההמתנה באפס הסתיים. אפשר להתחיל שוב.',
    'R:AUTH':'אימות הפקודה נכשל. ודא שמפתח השליטה תואם לבקר.',
    'R:ZERO':'נדרשת דריכה מחדש עם כל הערוצים באפס.',
    'R:KEY':'לא התקבל קוד אימות תקין.',
    'R:RANGE':'הפקודה חרגה מהטווח המותר.',
    'R:REJECT':'הבקר דחה את הפקודה.'
  };
  function init({radio,mode,now,log,finish,stateLine,benchBusy}) {
    const $=id=>document.getElementById(id);
    const set=(id,s)=>{if($(id).textContent!==s)$(id).textContent=s};
    const demo=()=>mode()==='demo';
    const supported=()=>mode()==='live' && radio.active?.remote;
    const arm=$('rcArm');
    let visible=false, quiet=false, real=false, sport=false, phase='off', generation=0;
    let pending=null, session=null, hold=null, message='';
    let throttle=0,yaw=0,roll=0,pitch=0, left=null,right=null;
    const keys=new Set();
    function neutral() {
      left=right=null;keys.clear();
      throttle=yaw=roll=pitch=0;
    }
    function cancelHold(){
      if(hold)clearTimeout(hold.timer);
      hold=null;
      $('rcHold').style.transform='scaleX(0)';
    }
    function invalidate(){
      generation++;
      cancelHold();
      if(session){clearTimeout(session.next);clearTimeout(session.deadline)}
      session=null;
      pending?.reject(Error('Cancelled'));
      neutral();
      return generation;
    }
    function reset(){
      invalidate();
      $('rcTrip').hidden=true;
      quiet=real=sport=false;phase='off';message='';
      render();
    }
    function reply(s) {
      if(pending?.match(s)){pending.receive(s);return}
      if(phase==='arming' || phase==='active'){
        if(s==='R:REJECT' && phase==='arming' && session?.sport){
          stop('מצב ספורט דורש קושחה מבנייה 5. אפשר לבחור רגיל או לעדכן באבחון.');
          return;
        }
        if(faults[s] || s==='R:SAFE') stop(faults[s] || 'הבקר עצר את הפקודות.');
      }
    }
    // The BLE notification can arrive before the write promise resolves.
    function exchange(value,match) {
      return new Promise((resolve,reject)=>{
        let result, sent=false;
        const clear=()=>{clearTimeout(timer);if(pending===p)pending=null};
        const done=()=>{if(sent && result){clear();resolve(result)}};
        const p=pending={match,receive:s=>{result=s;done()},reject:e=>{clear();reject(e)}};
        const timer=setTimeout(()=>p.reject(Error('BLE timeout')),1250);
        radio.remote(value).then(()=>{sent=true;done()},p.reject);
      });
    }
    // Exit and stop supersede every outstanding operation. No sticks are queued.
    async function transition(action,reason=''){
      const token=invalidate();
      const entering=action==='rc:on', leaving=action==='rc:off';
      phase=entering?'enter':leaving?'exit':'stop';
      message=reason;
      if(entering || leaving)real=sport=false;
      const expected=entering?'R:QUIET':leaving?'R:BACK':'R:SAFE';
      try {
        if(!demo()){
          const deadline=now()+(entering?1900:350);
          while(radio.active?.busy || (entering && benchBusy())){
            if(now()>deadline)throw Error('Busy');
            await wait(10);
            if(token!==generation)return;
          }
          await exchange(action,s=>s===expected);
          if(token!==generation)return;
          if(entering || leaving)stateLine(entering?'שלט בלבד':'מחובר','good');
        }
        quiet=!leaving;
        phase=quiet?'ready':'off';
        log(entering?'שלט · הזרמת החיישנים נעצרה':leaving?'השלט נסגר · שידור החיישנים חודש':reason || 'השלט נעצר');
        render();
      }catch{
        if(token===generation)finish('אין אישור מהבקר. החיבור נסגר ויש להתחבר מחדש.');
      }
    }
    function confirm(){
      if(visible && (phase==='off' || phase==='exit') && (demo() || supported()))transition('rc:on');
    }
    function show(tab){
      const leaving=visible && tab!=='flight';
      visible=tab==='flight';
      if(leaving && phase!=='off') transition('rc:off');
      if(visible)confirm();
    }
    function stop(reason='השליטה נעצרה. נדרשת דריכה מחדש.') {
      if(!visible || !quiet || !['ready','active','arming'].includes(phase))return;
      transition('!',reason);
    }
    const missingKey=()=>typeof FCU_STATIC!=='undefined' && !demo() && !StaticSigner.ready;
    const enabled=()=>!missingKey() && visible && phase==='ready' && quiet && !document.hidden &&
      (demo() || supported()) && (!real || supported());
    function select(live){
      if(phase!=='ready' || hold || (live && !supported()))return;
      real=live;message='';neutral();render();
    }
    $('rcPractice').onclick=()=>select(false);
    $('rcReal').onclick=()=>select(true);
    function selectPower(boost){
      if(phase!=='ready' || hold || (boost && !radio.active?.ota && !demo()))return;
      sport=boost;message='';neutral();render();
    }
    $('rcNormal').onclick=()=>selectPower(false);
    $('rcSport').onclick=()=>selectPower(true);
    $('rcStop').onclick=()=>stop();
    function begin(source) {
      if(!enabled() || hold)return;
      message='';
      const h=hold={start:now(),source};
      h.timer=setTimeout(()=>{
        if(h!==hold)return;
        cancelHold();
        if(enabled() && now()-h.start<HOLD_MS+400) start();
      },HOLD_MS);
    }
    arm.onpointerdown=e=>{
      if(e.isTrusted && e.button===0 && !hold && enabled()){
        e.preventDefault();arm.setPointerCapture(e.pointerId);begin(e.pointerId);
      }
    };
    arm.onpointerup=arm.onpointercancel=arm.onlostpointercapture=e=>{if(hold?.source===e.pointerId)cancelHold()};
    arm.oncontextmenu=e=>e.preventDefault();
    arm.onkeydown=e=>{
      if(e.code==='Enter' && e.isTrusted){e.preventDefault();if(!e.repeat)begin(e.code)}
    };
    arm.onkeyup=e=>{if(hold?.source===e.code)cancelHold()};
    arm.onblur=cancelHold;
    async function start(){
      neutral();
      $('rcTrip').hidden=true;
      phase='arming';render();
      const s=session={real,sport,seq:0,marks:[],sim:demo(),sending:false,zeroPending:false};
      try{
        if(!s.sim){
          const key=await exchange('rc:key',k=>/^R:K[0-9a-f]{16}$/.test(k));
          if(session!==s)return;
          s.nonce=key.slice(3);
          const frame=await signed(s.nonce,header(s.real,0,[0,0,0,0],s.sport));
          if(session!==s || document.hidden)return;
          const began=now();
          const expected=s.sport?(s.real?'R:SPORTARM':'R:SPORTTEST'):(s.real?'R:ARMED':'R:TEST');
          await exchange(frame,v=>v===expected);
          if(session!==s)return;
          if(now()-began>210)throw Error('Late');
        }
        s.last=now();s.zero=s.last;s.lastWrite=s.last;
        phase='active';message='';
        log((s.sport?'ספורט · ':'רגיל · ')+(s.real?'השלט דרוך · מצערת באפס':'התחיל תרגול ללא יציאות מנועים'));
        render();
        send(s);
      } catch {
        if(session===s)stop('הדריכה נכשלה. בדוק את הקישור ואת מפתח השליטה.');
      }
    }
    function timeout(s){
      if(session===s)stop('עיכוב בשליחת פקודות. בדוק את חיבור ה־Bluetooth.');
    }
    // Normal release sends a signed all-zero frame, without invalidating the session.
    // If a write is already in flight, only zero may follow it.
    function release(){
      if(phase!=='active' || !session)return;
      neutral();
      const s=session;
      s.zeroPending=true;
      clearTimeout(s.next);
      if(!s.sending)send(s);
      render();
    }
    async function send(s){
      if(s!==session || s.sending)return;
      const t=now();
      if(t-s.lastWrite>=220 || document.hidden || !visible)return timeout(s);
      const axis=(a,b)=>Number(keys.has(a))-Number(keys.has(b));
      if(keys.has('Space')){
        const dt=Math.min(t-s.last,85)*.001;
        throttle=clip(throttle+axis('KeyW','KeyS')*dt*30,0,100);
        yaw=axis('KeyD','KeyA')*50;
      }
      if(right===null){
        roll=axis('ArrowRight','ArrowLeft')*50;
        pitch=axis('ArrowUp','ArrowDown')*50;
      }
      s.last=t;
      const axes=[throttle,yaw,roll,pitch].map(Math.round);
      if(axes[0])s.zero=t;
      if(s.sim && t-s.zero>=30000)return stop(faults['R:IDLE']);
      if(s.seq+1>=65535)return stop('נדרשת דריכה מחדש.');
      const zero=s.zeroPending;
      s.sending=true;
      try{
        const head=header(s.real,s.seq+1,axes,s.sport);
        if(!s.sim){
          const bytes=await signed(s.nonce,head);
          if(s!==session)return;
          // A release during signing supersedes an unsent frame, preserving the sequence.
          if(!zero && s.zeroPending)return;
          if(now()-s.lastWrite>=220 || document.hidden || !visible)return timeout(s);
          s.lastWrite=now();
          clearTimeout(s.deadline);
          s.deadline=setTimeout(()=>timeout(s),220);
          await radio.remote(bytes);
          if(s!==session)return;
        } else s.lastWrite=t;
        s.seq++;
        if(zero)s.zeroPending=false;
        const done=now();
        s.marks.push(done);
        while(s.marks[0]<done-1000)s.marks.shift();
      }catch{timeout(s)}
      finally{
        s.sending=false;
        if(session===s)s.next=setTimeout(()=>send(s),s.zeroPending?0:Math.max(0,50-(now()-t)));
      }
    }
    const controls=['Space','KeyW','KeyS','KeyD','KeyA',...arrows];
    document.addEventListener('keydown',e=>{
      if(!visible || !e.isTrusted)return;
      if(e.code==='Escape' && !e.repeat){stop();return}
      if(phase!=='active' || !controls.includes(e.code) || e.altKey || e.ctrlKey || e.metaKey)return;
      e.preventDefault();
      if(session.zeroPending || e.repeat)return;
      if(arrows.includes(e.code)){
        if(right===null && (left!==null || keys.has('Space')))keys.add(e.code);
      }else if(left===null && (e.code==='Space' || keys.has('Space')))keys.add(e.code);
    });
    document.addEventListener('keyup',e=>{
      if(keys.delete(e.code) && e.code==='Space'){e.preventDefault();release()}
    });
    function stick(el,lift){
      const pointer=()=>lift?left:right;
      function coordinates(e){
        const r=el.getBoundingClientRect();
        const x=((e.clientX-r.left)/r.width-.5)/.38;
        const y=(.5-(e.clientY-r.top)/r.height)/.38;
        return [clip(x,-1,1),clip(y,-1,1)];
      }
      const center=v=>Math.sign(v)*Math.max(0,(Math.abs(v)-.04)/.96)*100;
      el.onpointerdown=e=>{
        if(phase!=='active' || session.zeroPending || pointer()!==null || !e.isTrusted || e.button!==0)return;
        if(lift ? keys.has('Space') : arrows.some(key=>keys.has(key)))return;
        const [x,y]=coordinates(e);
        if(lift && (y>-.72 || Math.abs(x)>.35))return;
        e.preventDefault();el.setPointerCapture(e.pointerId);
        if(lift)left=e.pointerId;
        else {right=e.pointerId;el.onpointermove(e)}
      };
      el.onpointermove=e=>{
        if(phase!=='active' || pointer()!==e.pointerId)return;
        const [x,y]=coordinates(e);
        if(lift){throttle=50*(y+1);yaw=center(x)}
        else{roll=center(x);pitch=center(y)}
      };
      el.onlostpointercapture=el.onpointercancel=e=>{
        if(pointer()===e.pointerId)stop('המגע עם השלט אבד.');
      };
      el.onpointerup=e=>{
        if(pointer()!==e.pointerId)return;
        if(lift)release();
        else{right=null;roll=pitch=0}
      };
      el.oncontextmenu=e=>e.preventDefault();
    }
    stick($('rcLift'),true);stick($('rcTilt'),false);
    function suspend(){
      cancelHold();
      if(phase==='active' || phase==='arming')stop('השליטה נעצרה עקב מעבר לחלון אחר.');
    }
    window.addEventListener('blur',suspend);
    window.addEventListener('pagehide',suspend);
    document.addEventListener('visibilitychange',()=>{if(document.hidden)suspend()});
    function mix(sample){
      if(phase==='active' && !session.real && !session.sim)
        session.sample={...sample,at:now()};
    }
    function inclination(v,positive,negative){
      return (Math.abs(v)<.05?'מאוזן':v>0?positive:negative)+' '+Math.abs(v).toFixed(1)+'°';
    }
    const nose=v=>inclination(v,'אף למעלה','אף למטה');
    const side=v=>inclination(v,'ימין למטה','שמאל למטה');
    function trip({axes,pwm,pitch,roll,reason,rate}){
      if(!visible || !real || demo() || !quiet)return;
      if(phase==='active')stop(faults['R:TILT']);
      const cause=['','זווית עלרוד','זווית גלגול','קצב עלרוד','קצב גלגול','קצב סבסוב'][reason];
      const [m1,m2,m3,m4]=pwm;
      const [t,y,r,p]=axes;
      set('tripReason','עצירת הגנה · '+cause+' · '+Math.abs(rate).toFixed(1)+'° לשנייה');
      set('tripAngles',nose(pitch)+' · '+side(roll)+' · מצערת '+t+'% · סטיק עלרוד '+p+' · גלגול '+r+' · סבסוב '+y);
      set('tripDemand','פקודת PWM ממוצעת לפני העצירה · קדמיים '+((m2+m3)/2).toFixed(1)+'% · אחוריים '+((m1+m4)/2).toFixed(1)+'%');
      $('rcTrip').hidden=false;
      log(['tripReason','tripAngles','tripDemand'].map(id=>$(id).textContent).join(' · '));
    }
    function renderMix(t){
      const sample=session?.sample;
      const present=sample && t-sample.at<650;
      $('rcMix').hidden=phase!=='active' || real || demo() || !sample;
      if($('rcMix').hidden)return;
      const [tIn,y,r,p]=sample.axes;
      const direction=(n,pos,neg)=>n?(n>0?pos:neg)+' '+Math.abs(n):'0';
      set('mixInput',present?'התקבל בבקר · מצערת '+tIn+'% · סבסוב '+direction(y,'ימינה','שמאלה'):'אין נתונים עדכניים');
      set('mixRoll',present?direction(r,'ימינה','שמאלה'):'—');
      set('mixPitch',present?direction(p,'קדימה','אחורה'):'—');
      const measured=present && Number.isFinite(sample.pitch) && Number.isFinite(sample.roll);
      $('mixMeasuredPitch').hidden=$('mixMeasuredRoll').hidden=!measured;
      if(measured){
        set('mixMeasuredPitch',nose(sample.pitch));
        set('mixMeasuredRoll',side(sample.roll));
      }
      const [lr,bf]=tiltDifferences(sample.pwm);
      const difference=(n,pos,neg)=>!present?'—':!tIn?'מצערת באפס':
        n?(n>0?pos:neg)+' ב־'+Math.abs(n).toFixed(1)+' נק׳ אחוז':'עוצמה שווה';
      set('mixSides',difference(lr,'שמאל חזק יותר','ימין חזק יותר'));
      set('mixEnds',difference(bf,'האחוריים חזקים יותר','הקדמיים חזקים יותר'));
      sample.pwm.forEach((v,i)=>{
        $('mixM'+(i+1)).value=present?v:0;
        set('mixD'+(i+1),present?v.toFixed(1)+'%':'—');
      });
    }
    function render(t=now()){
      if(!visible)return;
      const active=phase==='active', ready=phase==='ready', busy=phase==='arming';
      const local=demo();
      const version=!!supported();
      const changing=phase==='enter' || phase==='exit';
      const switching=ready && !hold;
      $('rcPractice').disabled=!switching;
      $('rcReal').disabled=!switching || !version;
      $('rcPractice').setAttribute('aria-pressed',String(!real));
      $('rcReal').setAttribute('aria-pressed',String(real));
      $('rcNormal').disabled=!switching;
      $('rcSport').disabled=!switching || (!radio.active?.ota && !local);
      $('rcNormal').setAttribute('aria-pressed',String(!sport));
      $('rcSport').setAttribute('aria-pressed',String(sport));
      set('rcPowerInfo',sport?'בסיס PWM עד 84% · הטיה עד 20°':'בסיס PWM עד 80% · הטיה עד 15°');
      renderMix(t);
      arm.disabled=!enabled();
      $('rcStop').disabled=!quiet || changing || phase==='stop';
      $('flight').classList.toggle('driving',real);
      $('flight').classList.toggle('rcActive',active);
      set('rcLink',local?'הדגמה מקומית':quiet?'BLE · שידור חיישנים כבוי':changing?'מחליף מצב…':
        version?'בקר מחובר':radio.active?.trial?'גרסת ניסיון':mode()==='live'?'נדרשת גרסת DRNTEST 3.0 ומעלה':'ממתין לחיבור');
      $('rcLink').classList.toggle('good',quiet && !local);
      const driveState=Math.round(throttle)?'דרוך · שליטת מנועים':'דרוך · מצערת באפס';
      const state=active?(real?driveState:'תרגול · יציאות נעולות'):busy?'ממתין לאישור':phase==='stop'?'עוצר…':
        real?'מנועים · לא דרוך':'יציאות נעולות';
      set('rcState',(sport?'ספורט · ':'')+state);
      const hint=session?.zeroPending?'מאפס מצערת…':
        !Math.round(throttle) && (roll || pitch)?'המצערת באפס. להטיה נדרשת מצערת פתוחה בו־זמנית.':
        keys.has('Space')?'שחרור רווח עוצר מיד את פקודות המנועים.':
        left!==null?'שחרור הסטיק השמאלי עוצר מיד את פקודות המנועים.':'התחל בתחתית הסטיק השמאלי או החזק רווח ולחץ W.';
      set('rcMessage',hold && !local?'השאר את השלדה אופקית ויציבה עד לאישור.':message || (changing?'ממתין לאישור מהבקר.':active?hint:
        busy?'שמור את הלוח ישר וללא תנועה.':ready?(local?'אפשר להתנסות בשלט ללא חיבור לחומרה.':
        missingKey()?'התנתק ובחר מפתח שליטה תחת ״חתימה במכשיר הזה״ לפני החיבור.':
        real?'הדריכה מאפשרת הפעלת מנועים. הנח את הרחפן ישר ויציב לפני הלחיצה.':'הנח את הרחפן ישר ויציב. בתרגול היציאות נעולות.'):
        radio.active?.trial?'השלט נעול עד לאישור גרסת הניסיון בלשונית אבחון.':
        mode()==='live'?'נדרש בקר DRNTEST 3.0 ומעלה.':'להתחלה, התחבר לבקר או בחר במצב הדגמה.'));
      set('rcArmText',active?'השלט פעיל':busy?'מאמת…':real?'החזק לדריכה · שנייה':'החזק לתרגול · שנייה');
      if(hold)$('rcHold').style.transform='scaleX('+clip((t-hold.start)/HOLD_MS,0,1)+')';
      const m=session?.marks;
      const hz=m?.length>2 && m.at(-1)>m[0] ? ((m.length-1)*1000/(m.at(-1)-m[0])).toFixed(1) : '—';
      set('rcRate',hz+' Hz');
      for(const [id,v] of [['rcT',throttle],['rcY',yaw],['rcR',roll],['rcP',pitch]]){
        const n=Math.round(v);
        set(id,id==='rcT'?n+'%':(n>0?'+':'')+n);
      }
      function draw(id,x,y) {
        const dot=$(id).querySelector('.rcDot');
        dot.style.left=(50+.38*x)+'%';
        dot.style.top=(50-.38*y)+'%';
      }
      draw('rcLift',yaw,throttle*2-100);draw('rcTilt',roll,pitch);
    }
    return {reset,show,render,confirm,reply,mix,trip,quiet:()=>quiet};
  }
  return {init,header,signed,tiltDifferences};
})();
if(typeof module!=='undefined')module.exports=Remote;
