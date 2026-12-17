'use strict';
const Updates=(()=>{
  const pause=ms=>new Promise(r=>setTimeout(r,ms));
  const failure={
    'U:ORDER':'רצף החבילות נקטע. בדוק מחדש והתחל מההתחלה.',
    'U:VERIFY':'האימות על הלוח נכשל. הגרסה הקודמת נשארה פעילה.',
    'U:VERSION':'מספר הגרסה אינו מתאים. בדוק את הקבצים במחשב.',
    'U:AUTH':'אימות הבקשה נכשל. ודא שמפתח העדכון שייך ללוח.',
    'U:BAT':'מתח הסוללה מחוץ לטווח העדכון. בדוק אותו במולטימטר.',
    'U:FLASH':'הבקר דיווח על שגיאת כתיבה. בדוק מתח וחיבור לפני ניסיון נוסף.',
    'U:TIME':'ההעברה נעצרה בגלל פסק זמן.',
    'U:BUSY':'עצור בדיקות מנוע ועבור למצב אבחון.'
  };
  async function post(route,body){
    if(typeof FCU_STATIC==='undefined'){
      const r=await fetch('/ota/'+route,{method:'POST',body,cache:'no-store',redirect:'error',
        headers:{'Content-Type':'application/octet-stream'},signal:AbortSignal.timeout(5000)});
      if(!r.ok)throw Error(r.status===404?'אין חבילת עדכון מקומית מוכנה.':'השרת דחה את חבילת העדכון או את בקשת האימות.');
      return new Uint8Array(await r.arrayBuffer());
    }
    return StaticSigner.ota(route,body);
  }
  function parse(s){
    const m=/^U:S([AB])([0-9a-f]{8})([CT])$/.exec(s);
    if(!m)throw Error('זיהוי גרסת הבקר נכשל.');
    return {slot:m[1],version:parseInt(m[2],16),trial:m[3]==='T'};
  }
  function inspect(pack,slot){
    if(!['A','B'].includes(slot) || pack.length<1072 || pack.length>65328 || pack.length%16)
      throw Error('אורך חבילת העדכון שגוי.');
    const d=new DataView(pack.buffer,pack.byteOffset,pack.length);
    const v=d.getUint32(8,true);
    if(!v || v===0xffffffff || d.getUint32(0,true)!==0x31554346 ||
      d.getUint32(4,true)!==(slot==='A'?0x08010000:0x08020000) || d.getUint32(12,true)!==pack.length-48)
      throw Error('החבילה אינה מתאימה לאזור הזיכרון המיועד.');
    return v;
  }
  function chunk(pack,i){
    const p=new Uint8Array(19);
    p.set([0xf7,i&255,i>>8]);p.set(pack.subarray(i*16,i*16+16),3);return p;
  }
  function init({radio,log,finish,notice,stationary,block,show,tab}){
    const $=id=>document.getElementById(id);
    const set=(id,s)=>{$(id).textContent=s};
    let active=null,state=null,pack=null,version=0,awaiting=false;
    const msg=(t,level='')=>{set('otaMsg',t);$('otaMsg').dataset.level=level};
    const versionOf=(s,n)=>'גרסה '+n+' · אזור '+s;
    const restart='החבילה אומתה. המתן כמה שניות לאתחול, התחבר שוב ל־DRNTEST ואשר את הגרסה בתוך שתי דקות.';
    function render(){
      const link=radio.active, trial=link?.trial;
      const capable=!!link?.ota;
      set('otaLink',trial?'גרסת ניסיון · מנועים נעולים':capable?'DRNTEST 3.1 · BLE':link?.bench?'נדרשת התקנת 3.1 בכבל':'נדרש חיבור לבקר');
      $('otaLink').classList.toggle('otaTrial',!!trial);
      $('otaInspect').disabled=!capable || !!active;
      $('otaOptions').hidden=!pack || !!active || !(trial?version===state?.version:version>state?.version);
      $('otaStart').disabled=!$('otaCheck').checked || !pack || !!active;
      set('otaStart',trial?'אישור גרסה זו':'העברת העדכון');
      $('otaAbort').hidden=!active?.upload || !!active?.sealed;
    }
    function clear(){
      state=pack=null;version=0;
      $('otaCheck').checked=false;$('otaProgress').hidden=true;
      set('otaCurrent','—');set('otaNext','—');
    }
    function reset(){
      if(active){active.waiter?.fail(Error('החיבור נותק.'));active=null;block(false)}
      clear();render();
      msg(awaiting?restart:'התחבר ל־DRNTEST 3.1 ובדוק אם יש גרסה חדשה במחשב.',awaiting?'warn':'');
    }
    function confirm(){
      render();
      if(radio.active?.trial && !active){
        awaiting=false;
        show('diagnostics');
        msg('הגרסה החדשה פועלת לניסיון. בדוק את הנתונים, ואז אשר אותה לפני האתחול החוזר.','warn');
        check();
      }
    }
    function reply(s){
      if(!active)return;
      const w=active.waiter;
      if(w && w.match(s))return w.receive(s);
      active.error=Error(failure[s]||'הבקר הפסיק את העדכון. בדוק את חיבור ה־Bluetooth.');
      w?.fail(active.error);
    }
    function guard(op){
      if(active!==op || radio.active!==op.link || op.error)
        throw op.error || Error('עדכון זה בוטל.');
    }
    async function exchange(op,value,match,ms=3400){
      guard(op);
      return new Promise((resolve,reject)=>{
        let sent=false,response;
        const end=()=>{clearTimeout(timer);op.waiter=null};
        const done=()=>{if(sent && response){end();resolve(response)}};
        const timer=setTimeout(()=>w.fail(Error('הבקר לא ענה בזמן. בדוק את החיבור ואת גרסת הבקר.')),ms);
        const w=op.waiter={match,receive:s=>{response=s;done()},fail:e=>{end();reject(e)}};
        radio.update(value).then(()=>{sent=true;done()},w.fail);
      });
    }
    async function run(upload,fn){
      const link=radio.active;
      if(active || !link?.ota || tab()!=='diagnostics')return;
      const op=active={link,upload};
      block(true);render();
      try{
        for(let i=0;link.busy && i<80;i++){await pause(20);guard(op)}
        if(link.busy)throw Error('החיבור עסוק. נסה שוב.');
        link.updating=true;
        await fn(op);
      }catch(e){
        if(active!==op)return;
        if(upload && !op.sealed && !link.busy && radio.active===link)
          await radio.update('ota:cancel').catch(()=>{});
        clear();
        msg(e.message,'error');log('OTA · '+e.message);
      }finally{
        link.updating=false;
        if(active===op){active=null;block(false);render()}
      }
    }
    const readStatus=async op=>parse(await exchange(op,'ota?',s=>s.startsWith('U:S') && s.length===13));
    function check(){
      return run(false,async op=>{
        clear();msg('קורא את גרסת הלוח ובודק חבילה מקומית…');
        const info=await readStatus(op);guard(op);
        if(info.trial!==op.link.trial)throw Error('מצב האתחול השתנה. התחבר מחדש.');
        state=info;set('otaCurrent',versionOf(state.slot,state.version));
        const dest=info.trial?info.slot:info.slot==='A'?'B':'A';
        const file=await post('package',new Uint8Array([dest.charCodeAt(0)]));
        guard(op);version=inspect(file,dest);pack=file;
        set('otaNext',version===info.version?'גרסה '+version+' · תואמת':versionOf(dest,version));
        if(info.trial){
          if(version!==info.version)throw Error('גרסת הניסיון אינה תואמת לחבילה המקומית. המתן לחזרה לגרסה הקודמת.');
          msg('גרסת ניסיון פעילה. אם החיישנים מגיבים והגרסה נכונה, אשר אותה כעת. ללא אישור הלוח יחזור לגרסה הקודמת.','warn');
        }else if(version<=info.version){
          msg('אין גרסה חדשה יותר במחשב. הבקר מעודכן.','ok');
        }else{
          msg('חבילת עדכון מאומתת זמינה. הגרסה הקיימת תישמר לחזרה במקרה הצורך.','ok');
        }
      });
    }
    async function start(){
      if(!state || !pack || !$('otaCheck').checked || $('otaOptions').hidden)return;
      if(!stationary()){msg('נדרשות דגימות עדכניות, מנועים כבויים ומתח משוער של 3.8 עד 4.2 וולט.','warn');return}
      const trial=state.trial;
      let completed=false;
      await run(true,async op=>{
        const cur=await readStatus(op);guard(op);
        if(cur.version!==state.version || cur.slot!==state.slot || cur.trial!==trial || !stationary())
          throw Error('מצב הלוח השתנה. בדוק מחדש.');
        msg('מאמת את החיבור מול הבקר…');
        const key=await exchange(op,'ota:key',s=>/^U:K[0-9a-f]{16}$/.test(s));guard(op);
        const q=new Uint8Array(15);
        q[0]=cur.slot.charCodeAt(0);
        q.set(key.slice(3).match(/../g).map(x=>parseInt(x,16)),1);
        q.set([0xf6,trial?2:1],9);new DataView(q.buffer).setUint32(11,version,true);
        const proof=await post('gate',q);guard(op);
        if(proof.length!==20 || q.slice(9).some((v,i)=>v!==proof[i]))throw Error('אימות החיבור נכשל.');
        if(trial){
          op.sealed=true;render();
          await exchange(op,proof,s=>s==='U:OK');guard(op);
          completed=true;return;
        }
        msg('מכין את אזור הזיכרון הפנוי. השאר את הלוח מחובר למתח.');
        await exchange(op,proof,s=>s==='U:GO',7500);
        guard(op);
        $('otaProgress').hidden=false;$('otaBar').value=0;set('otaValue','0%');
        const count=pack.length/16;
        msg('מעביר קושחה דרך Bluetooth. כל יציאות המנועים נעולות.');
        for(let i=0;i<count;i++){
          guard(op);
          const value=chunk(pack,i);
          if((i+1)%32===0 || i+1===count){
            const expect='U:P'+(i+1).toString(16).padStart(8,'0');
            await exchange(op,value,s=>s===expect);
            guard(op);
            const pct=Math.floor((i+1)*100/count);
            $('otaBar').value=pct;set('otaValue',pct+'%');
          }else await radio.update(value);
        }
        guard(op);op.sealed=true;render();
        msg('הבקר מאמת את כל החבילה לפני אתחול…');
        await exchange(op,'ota:seal',s=>s==='U:READY',5500);guard(op);
        completed=true;
      });
      if(!completed)return;
      if(trial){
        awaiting=false;
        log('OTA · '+versionOf(state.slot,state.version)+' אושרה');clear();
        msg('הגרסה אושרה ונשמרה באתחול הקבוע.','ok');
        await radio.query('versionFw').catch(()=>{});
        await pause(300);
        if(radio.active?.ota && !radio.active.trial)await check();
      }else{
        awaiting=true;finish('העדכון אומת. ממתין לחיבור לגרסת הניסיון.');
        notice(restart,'warn');
      }
    }
    $('otaInspect').onclick=check;
    $('otaCheck').onchange=render;
    $('otaStart').onclick=start;
    $('otaAbort').onclick=()=>{
      if(!active?.upload || active.sealed)return;
      active.error=Error('ההעברה בוטלה. לא הופעלה גרסה חדשה.');
      active.waiter?.fail(active.error);
    };
    window.addEventListener('beforeunload',e=>{if(active?.upload){e.preventDefault();e.returnValue=true}});
    return {reset,confirm,reply,busy:()=>!!active};
  }
  return {init,chunk,inspect,parse};
})();
if(typeof module!=='undefined')module.exports=Updates;
