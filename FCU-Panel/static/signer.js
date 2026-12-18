'use strict';
// Cloud bundle only. No signing API, network requests or persistent credentials.
// The caller must trust the deployed page before granting it access to files.
function createSigner() {
  const base = {A:0x08010000,B:0x08020000};
  const view = b => new DataView(b.buffer,b.byteOffset,b.byteLength);
  const mac = async (key,bytes) => new Uint8Array(await crypto.subtle.sign('HMAC',key,bytes));
  let update, releases = new Map(), generation = 0;
  function clear() {
    generation++;
    update = undefined;
    releases.clear();
  }
  async function load(kind,files) {
    const current = ++generation;
    if (kind === 'updates') {
      releases.clear();
      const next = new Map();
      if (!files.length || files.length > 2) throw Error('בחר חבילה אחת או שתיים.');
      for (const file of files) {
        if (file.size < 1072 || file.size > 65328 || file.size % 16) throw Error('גודל חבילה שגוי.');
        const bytes = new Uint8Array(await file.arrayBuffer());
        const slot = Object.keys(base).find(s => base[s] === view(bytes).getUint32(4,true));
        if (!slot || next.has(slot)) throw Error('נדרשת חבילה אחת לכל אזור שנבחר.');
        next.set(slot,bytes);
      }
      if (current === generation) releases = next;
      return;
    }
    if (kind !== 'updateKey') throw Error('Unknown key');
    update = undefined;
    const file = files[0];
    if (files.length !== 1 || file.size !== 32) throw Error('נדרש מפתח בינארי באורך 32 בתים.');
    const bytes = new Uint8Array(await file.arrayBuffer());
    try {
      if (bytes.length !== 32 || !crypto.subtle) throw Error('Web Crypto unavailable');
      const key = await crypto.subtle.importKey('raw',bytes,{name:'HMAC',hash:'SHA-256'},false,['sign','verify']);
      if (current === generation) update = key;
    } finally { bytes.fill(0); }
  }
  async function ota(route,input) {
    const q = Uint8Array.from(input), slot = String.fromCharCode(q[0]);
    const pack = route === 'package', key = update;
    if (!key) throw Error('בחר מפתח עדכון וחבילה לפני חיבור הבקר.');
    if (!base[slot] || (pack ? q.length!==1 :
        route!=='gate' || q.length!==15 || q[9]!==0xf6 || ![1,2].includes(q[10])))
      throw Error('Invalid OTA request');
    const dest = pack || q[10]===2 ? slot : slot==='A'?'B':'A';
    const blob = releases.get(dest);
    if (!blob) throw Error('חסרה חבילת עדכון לאזור '+dest);
    const word = i=>view(blob).getUint32(i,true), version = word(8);
    // Same limits, reset vector, version and authenticated range as update.cjs.
    if (word(0)!==0x31554346 || word(4)!==base[dest] || !version || version===0xffffffff ||
      word(12)!==blob.length-48 || word(48)!==0x20010000 || !(blob[52]&1) ||
      word(52)<base[dest]+256 || word(52)>=base[dest]+word(12) ||
      (!pack && version!==view(q).getUint32(11,true))) throw Error('חבילת עדכון לא תקינה או גרסה שגויה.');
    const data = new Uint8Array(blob.length-32);
    data.set(blob.subarray(0,16)); data.set(blob.subarray(48),16);
    if (!await crypto.subtle.verify('HMAC',key,blob.subarray(16,48),data) || key!==update || releases.get(dest)!==blob)
      throw Error('אימות חבילת העדכון נכשל.');
    if (pack) return blob.slice();
    const gate = new Uint8Array(26);
    gate.set(new TextEncoder().encode('FCUGATE1'));
    gate.set(q.subarray(1,9),8); view(gate).setUint32(16,base[slot],true);
    gate.set(q.subarray(9),20);
    const tag = await mac(key,gate);
    if (key!==update || releases.get(dest)!==blob) throw Error('Session cleared');
    return new Uint8Array([...q.subarray(9),...tag.subarray(0,14)]);
  }
  return {load,ota,clear,
    status:()=>[update?'מפתח עדכון טעון':'',...releases.keys()].filter(Boolean).join(' · ')};
}

const StaticSigner = createSigner();
if (typeof module !== 'undefined') module.exports = {createSigner};
if (typeof document !== 'undefined') {
  const $ = id=>document.getElementById(id);
  const refresh = () => { $('keyState').textContent = StaticSigner.status(); };
  function forget() {
    StaticSigner.clear();
    $('keyError').hidden=true;
    refresh();
  }
  $('forgetKeys').onclick = forget;
  window.addEventListener('pagehide',forget);
  for (const field of $('keyInputs').querySelectorAll('input')) {
    field.onchange = async () => {
      const files = [...field.files];
      field.value = '';
      if (!files.length || $('keyInputs').disabled) return;
      $('keyError').hidden = true;
      $('keyInputs').disabled = true;
      $('connect').disabled = true;
      $('demo').disabled = true;
      const otherDisabled = $('other').disabled;
      $('other').disabled = true;
      try { await StaticSigner.load(field.id,files); }
      catch (err) {
        $('keyError').hidden = false;
        $('keyError').textContent = err.message;
      } finally {
        $('keyInputs').disabled = false;
        $('connect').disabled = false;
        $('demo').disabled = false;
        $('other').disabled = otherDisabled;
        refresh();
      }
    };
  }
  refresh();
}
