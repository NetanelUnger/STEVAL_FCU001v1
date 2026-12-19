/* STEVAL-FCU001V1, ST_Drone_FCU_F401 f6e3e75, release 170120.
   See Inc/uuid_ble_service.h and Src/{main,sensor_service,sensor_data}.c. */
'use strict';
const FCU = (() => {
  const service = '00000000-0001-11e1-9ab4-0002a5d5c51b';
  const consoleService = '00000000-000e-11e1-9ab4-0002a5d5c51b';
  const terminal = '00000001-000e-11e1-ac36-0002a5d5c51b';
  const ids = Object.freeze({
    motion: '00e00000-0001-11e1-ac36-0002a5d5c51b',
    environment: '001d0000-0001-11e1-ac36-0002a5d5c51b',
    arming: '20000000-0001-11e1-ac36-0002a5d5c51b'
  });
  const lengths = {motion:20, environment:12, arming:3};

  function decode(kind, view) {
    if (!Object.hasOwn(lengths, kind) || view.byteLength !== lengths[kind]) {
      throw new RangeError('Unexpected frame ' + kind + ' (' + view.byteLength + ' B)');
    }
    const tick = view.getUint16(0, true);  // HAL_GetTick() >> 3, wraps every 524288 ms
    const i16 = i => view.getInt16(i, true);
    const xyz = (i, div) => [i16(i)/div, i16(i+2)/div, i16(i+4)/div];
    if (kind === 'motion') {
      return {tick, acc:xyz(2,1000), gyro:xyz(8,10), mag:xyz(14,1)};
    }
    if (kind === 'arming') {
      const flag = view.getUint8(2);
      if (flag > 1) throw new RangeError('Unrecognized arming flag');
      return {tick, armed:flag === 1};
    }
    const pressure = view.getInt32(2,true)/100;
    const ratio = view.getUint16(6,true);
    const temp = i16(8)/10, rssi = i16(10)/10;
    // Both readings come from the same LPS22HB. A nonzero pressure outside
    // the specified range can be a failed SPI sample on older firmware.
    const badSample = pressure !== 0 && (pressure < 260 || pressure > 1260);
    // 1000 is a control limit. The 3.3 V ADC with the 10k/20k divider
    // can report up to 4.95 V (1179). Preserve the raw ratio for all gates.
    return {tick, pressure:pressure && !badSample ? pressure : null,
      ratio, volts:ratio && ratio <= 1179 ? ratio * 4.2 / 1000 : null,
      temp:badSample || (temp === 0 && pressure === 0) ? null : temp,
      rssi:rssi < 0 && rssi >= -127 ? rssi : null};
  }

  function voltageText(env) {
    // Show 4.204 for 1001 so that the warning is visible even near the limit.
    return Number.isFinite(env?.volts) ? env.volts.toFixed(env.ratio>1000 ? 3 : 2) : '—';
  }

  const degrees = radians => radians*180/Math.PI;
  function tilt([x,y,z]) {
    // Reference orientation 3: X to the right, Y to the front.
    const norm = Math.hypot(x,y,z);
    if (norm < 0.05) return null;
    return {roll:degrees(Math.atan2(-x,Math.hypot(y,z))), pitch:degrees(Math.atan2(y,z)), norm};
  }

  function requestOptions(all = false) {
    // ST advertises the name and manufacturer data, not necessarily a service UUID.
    return {...(all ? {acceptAllDevices:true} : {filters:[{namePrefix:'DRN'}, {services:[service]}]}),
      optionalServices:[service, consoleService]};
  }

  class Radio {
    constructor(bluetooth, hooks) {
      this.bt = bluetooth;
      this.hooks = hooks;
      this.active = null;
    }
    async connect(all = false) {
      if (this.active) throw new Error('Busy');
      const session = {cleanup:[], alive:true, channels:[], device:null};
      this.active = session;
      const live = () => session.alive && this.active === session;
      const guard = () => { if (!live()) throw new DOMException('Closed', 'AbortError'); };
      const subscribe = async (characteristic, callback) => {
        const changed = event => { if (live()) callback(event.target.value); };
        characteristic.addEventListener('characteristicvaluechanged',changed);
        const remove = () => characteristic.removeEventListener('characteristicvaluechanged',changed);
        session.cleanup.push(remove);
        try { await characteristic.startNotifications(); guard(); }
        catch (error) { remove(); throw error; }
      };
      try {
        const device = await this.bt.requestDevice(requestOptions(all));
        guard();
        if (!device.gatt) throw new Error('No GATT');
        session.device = device;
        const lost = () => {
          if (!live()) return;
          this.close();
          this.hooks.lost();
        };
        device.addEventListener('gattserverdisconnected',lost);
        session.cleanup.push(() => device.removeEventListener('gattserverdisconnected', lost));
        this.hooks.progress('device',device.name || 'BLE');
        const server = await device.gatt.connect();
        if (!live()) { if (this.active?.device !== device) device.gatt.disconnect(); return; }
        this.hooks.progress('gatt');
        let sensor;
        try { sensor = await server.getPrimaryService(service); }
        catch (error) {
          if (error.name === 'NotFoundError') throw new Error('Missing ST service');
          throw error;
        }
        guard();
        const chars = await sensor.getCharacteristics();
        guard();
        // Require a sensor stream. A standalone BlueST LED isn't evidence of arming.
        if (!chars.some(c => c.uuid === ids.motion || c.uuid === ids.environment)) {
          throw new Error('Wrong profile');
        }
        for (const [kind, uuid] of Object.entries(ids)) {
          const c = chars.find(ch => ch.uuid === uuid);
          guard();
          if (!c?.properties.notify) { this.hooks.missing(kind, 'absent'); continue; }
          try {
            await subscribe(c, view => this.hooks.packet(kind,view));
            session.channels.push(kind);
            this.hooks.progress('channel',kind);
          } catch (error) { guard(); this.hooks.missing(kind,error.name); }
        }
        if (!session.channels.some(k => k !== 'arming')) throw new Error('No notifications');
        // Only a recognized DRN controller may use the separate diagnostic terminal.
        if (session.channels.includes('arming') && /^DRN/i.test(device.name || '')) {
          try {
            const services = await server.getPrimaryServices(consoleService);
            guard();
            // 170120 registers the console twice. The last instance owns its handles.
            for (const svc of [...services].reverse()) {
              guard();
              const c = (await svc.getCharacteristics()).find(ch => ch.uuid === terminal);
              guard();
              if (!c?.properties.notify || !(c.properties.write || c.properties.writeWithoutResponse)) continue;
              await subscribe(c, view => {
                if (view.byteLength===7 && view.getUint8(0)===0xc3) {
                  if (session.bench) this.hooks.pid?.([1,3,5].map(i=>view.getInt16(i,true)/10));
                  return;
                }
                const tag=view.byteLength && view.getUint8(0);
                if(tag===0xf4 || tag===0xf8){
                  const trip=tag===0xf8;
                  if(!session.remote || !(trip?view.byteLength===20:[13,17].includes(view.byteLength)))return;
                  const axes=[1,2,3,4].map(i=>view.getInt8(i));
                  const pwm=[5,7,9,11].map(i=>view.getUint16(i,true)/10);
                  const limit=trip || session.sportPractice?88:85;
                  if(axes[0]<0 || axes.some(v=>Math.abs(v)>100) || pwm.some(v=>v>limit))return;
                  const sample={axes,pwm};
                  if(view.byteLength>=17){
                    sample.pitch=view.getInt16(13,true)/100;
                    sample.roll=view.getInt16(15,true)/100;
                    // Practice can start up to 20° off the fixed frame.
                    // The controller still cuts at 48° in that fixed frame.
                    if(Math.max(Math.abs(sample.pitch),Math.abs(sample.roll))>(trip?90:68))return;
                  }
                  if(trip){
                    const reason=view.getUint8(17),rate=view.getInt16(18,true)/10;
                    if(reason>=1 && reason<=5 && axes[0])this.hooks.trip?.({...sample,reason,rate});
                  }else this.hooks.mix?.(sample);
                  return;
                }
                const text=new TextDecoder().decode(view).replace(/\0/g,'');
                if (device.name==='DRNTEST' && /^DRNTEST (?:[23]\.0 \/ V[12]|3\.1 \/ [VT][12])$/.test(text) &&
                    session.channels.length===3 && c.properties.write && c.writeValueWithResponse) {
                  // V1 can still receive an update. Only V2 understands short control frames.
                  session.legacy=text.endsWith('1');
                  session.trial=text.includes('/ T');
                  session.ota=text.startsWith('DRNTEST 3.1 ');
                  session.bench=!session.trial && !session.legacy;
                  session.remote=session.bench && text.startsWith('DRNTEST 3.');
                }
                if(session.ota && /^U:[a-zA-Z0-9]{1,17}$/.test(text)) this.hooks.update?.(text);
                else if(session.remote && /^R:[A-Z]+$/.test(text)) {
                  session.sportPractice=text==='R:SPORTTEST';
                  this.hooks.remote?.(text);
                }
                else if(session.bench && /^[PCM]:[A-Z0-9:]+$/.test(text)) this.hooks.reply?.(text);
                else this.hooks.text(text);
              });
              session.console = c;
              break;
            }
          } catch { guard(); this.hooks.missing('console','unavailable'); }
        }
        guard();
        this.hooks.ready([...session.channels],!!session.console);
      } catch (error) {
        if (!live()) return;
        this.close();
        throw error;
      }
    }
    async query(command) {
      if (this.active?.updating || !['versionFw','versionBle','info'].includes(command)) throw new Error('Unknown query');
      return this.#write(new TextEncoder().encode(command),false);
    }
    async update(value) {
      const s=this.active;
      if(!s?.ota || !s.updating)throw new Error('Update unavailable');
      if(['ota?','ota:key','ota:seal','ota:cancel'].includes(value))
        return this.#write(new TextEncoder().encode(value),true);
      if(value instanceof Uint8Array &&
         ((value[0]===0xf6 && value.length===20 && value[1]===(s.trial?2:1)) ||
          (value[0]===0xf7 && !s.trial && value.length===19 && (value[1]+256*value[2])<4083)))
        return this.#write(value,true);
      throw new Error('Unexpected update command');
    }
    async remote(value) {
      if(!this.active?.remote || this.active.updating) throw new Error('Remote unavailable');
      if(['rc:on','rc:off','rc:prep','!'].includes(value))
        return this.#write(new TextEncoder().encode(value),true);
      if(!(value instanceof Uint8Array) || value.length!==8 ||
         (value[0]!==0xf3 && !(this.active.ota && value[0]===0xf5)) ||
         value[1]>1 || (value[2]===255 && value[3]===255) || value[4]>100 ||
         value.slice(5,8).some(x=>x>100 && x<156) ||
         (!(value[2]|value[3]) && value.slice(4,8).some(Boolean))) throw new Error('Unexpected remote command');
      return this.#write(value,true);
    }
    async command(bytes) {
      if (!this.active?.bench || this.active.updating || !(bytes instanceof Uint8Array)) throw new Error('Bench unavailable');
      const [op,m,d,seq]=bytes;
      const motor=op===0xd2 && bytes.length===4 && seq<32 &&
        ((m===0 && d===0 && seq===0)||(m>=1 && m<=4 && d>=5 && d<=35));
      const config=(op===0xc1 && bytes.length===13)||(op===0xc2 && bytes.length===19);
      const token=new TextDecoder().decode(bytes);
      if(!motor && !config && !['m:prep','!','pid0'].includes(token)) throw new Error('Unexpected command');
      return this.#write(bytes,true);
    }
    async #write(bytes,bench) {
      const s = this.active;
      const c = s?.console;
      if (!s?.alive || !c || s.busy || c.uuid !== terminal) throw new Error('No terminal');
      s.busy = true;
      try {
        if (c.properties.write && c.writeValueWithResponse) await c.writeValueWithResponse(bytes);
        else if (!bench && c.properties.writeWithoutResponse && c.writeValueWithoutResponse) await c.writeValueWithoutResponse(bytes);
        else throw new Error('Write not supported');
      } finally { s.busy = false; }
    }
    close() {
      const s = this.active;
      if (!s) return;
      this.active = null;
      s.alive = false;
      for (const remove of s.cleanup) remove();
      if (s.device?.gatt?.connected) s.device.gatt.disconnect();
    }
  }
  return Object.freeze({decode,voltageText,tilt,ids,service,consoleService,terminal,requestOptions,Radio});
})();
if (typeof module !== 'undefined') module.exports = FCU;
