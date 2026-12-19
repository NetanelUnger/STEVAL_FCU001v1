'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const FCU = require('../dist/protocol.js');

const frame = hex => {
  const bytes = Buffer.from(hex.replaceAll(' ',''),'hex');
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
};

test('GATT UUIDs agree with ST 170120 headers and environment feature flags', () => {
  const path = join(__dirname,'../../Firmware/ST_Drone_FCU_F401/STM32 FW Project/Official release - 170120/Inc/uuid_ble_service.h');
  const source = readFileSync(path,'latin1');
  function uuid(name, mask=0) {
    const line = source.split('\n').find(l=>l.startsWith('#define COPY_'+name+'_UUID('));
    const bytes = line.match(/0x[\da-f]{2}/ig).map(Number);
    bytes[1] |= mask;
    const b = Buffer.from(bytes).toString('hex');
    return [b.slice(0,8), b.slice(8,12), b.slice(12,16), b.slice(16,20), b.slice(20)].join('-');
  }
  assert.equal(FCU.service,uuid('HW_SENS_W2ST_SERVICE'));
  assert.equal(FCU.ids.motion,uuid('ACC_GYRO_MAG_W2ST_CHAR'));
  assert.equal(FCU.ids.environment,uuid('ENVIRONMENTAL_W2ST_CHAR',0x05|0x08|0x10));
  assert.equal(FCU.ids.arming,uuid('ARMING_W2ST_CHAR'));
  assert.equal(FCU.consoleService,uuid('CONSOLE_SERVICE'));
  assert.equal(FCU.terminal,uuid('TERM_CHAR'));
  assert.ok(!Object.values(FCU.ids).includes(uuid('MAX_W2ST_CHAR')));
});

test('motion has 8 ms ticks and signed little endian acceleration, gyro, magnetic field', () => {
  const p = FCU.decode('motion',frame('ffff 18fc 0000 e803 85ff c801 0000 0080 ffff ff7f'));
  assert.deepEqual(p,{tick:65535,acc:[-1,0,1],gyro:[-12.3,45.6,0],mag:[-32768,-1,32767]});
  assert.equal(FCU.decode('arming',frame('000000')).tick,0);
  assert.equal(FCU.decode('arming',frame('010001')).armed,true);
  assert.equal(FCU.decode('arming',frame('010000')).armed,false);
  assert.throws(()=>FCU.decode('arming',frame('010002')),RangeError);
  assert.throws(()=>FCU.decode('motion',frame('0001')),RangeError);
  assert.throws(()=>FCU.decode('environment',new DataView(new ArrayBuffer(13))),RangeError);
});

test('pressure, voltage ratio, temperature and RSSI use the V1 scales', () => {
  const p = FCU.decode('environment',frame('3412 cd8b0100 8403 c9ff f8fd'));
  assert.deepEqual(p,{tick:0x1234,pressure:1013.25,ratio:900,volts:3.78,temp:-5.5,rssi:-52});
  const absent = FCU.decode('environment',frame('0000 00000000 0000 0000 0000'));
  for (const key of ['temp','pressure','rssi','volts']) assert.equal(absent[key],null);
  const bad = FCU.decode('environment',frame('0000 00000000 ffff 0000 f604'));
  assert.equal(bad.volts,null);
  assert.equal(bad.rssi,null);
});

test('full-cell readings remain visible across 1000, with no cached voltage on ADC failure',()=>{
  const v=new DataView(new ArrayBuffer(12));
  for(const [ratio,display] of [[1000,'4.20'],[1001,'4.204'],[1019,'4.280'],[0,'—'],
      [1000,'4.20'],[1179,'4.952'],[1180,'—'],[65535,'—'],[800,'3.36']]) {
    v.setUint16(6,ratio,true);
    const env=FCU.decode('environment',v);
    assert.equal(env.ratio,ratio);
    assert.equal(FCU.voltageText(env),display);
    if(display==='—')assert.equal(env.volts,null);
  }
  assert.equal(FCU.voltageText(null),'—');
});

test('invalid LPS22HB sample from the board leaves battery and RSSI usable', () => {
  const p = FCU.decode('environment',frame('2424 39060000 d603 1900 bcfd'));
  assert.equal(p.pressure,null);
  assert.equal(p.temp,null);
  assert.equal(p.ratio,982);
  assert.equal(p.rssi,-58);
  for (const hPa of [259.99,260,1260,1260.01]) {
    const v = new DataView(new ArrayBuffer(12));
    v.setInt32(2,Math.round(hPa*100),true);
    const valid = hPa >= 260 && hPa <= 1260;
    const sample = FCU.decode('environment',v);
    assert.equal(sample.pressure,valid ? hPa : null);
    assert.equal(sample.temp,valid ? 0 : null);
  }
});

test('gravity estimate rejects zero and maps board axes as in coordinate system 3', () => {
  assert.equal(FCU.tilt([0,0,0]),null);
  assert.equal(FCU.tilt([-1,0,0]).roll,90);
  assert.equal(FCU.tilt([0,1,0]).pitch,90);
  assert.equal(FCU.tilt([0,0,1]).norm,1);
  const compound=FCU.tilt([-.5,.5,Math.sqrt(.5)]);
  assert.ok(Math.abs(compound.roll-30)<1e-6);
  assert.ok(Math.abs(compound.pitch-35.26439)<1e-4);
});

function peripheral({name='DRNTEST',kinds=['motion','environment','arming'],bad=[],terminal=true}={}) {
  const writes=[],subscriptions=[],packets=[],messages=[],missing=[],ready=[],lost=[];
  const device = Object.assign(new EventTarget(),{name});
  function attribute(uuid) {
    return Object.assign(new EventTarget(),{
      uuid, properties:{notify:true,write:true},
      async startNotifications(){
        if (bad.includes(uuid)) throw new DOMException('Error','NetworkError');
        subscriptions.push(uuid);
        return this;
      },
      async writeValueWithResponse(bytes){writes.push([uuid,Buffer.from(bytes).toString()]);},
      push(view){this.value=view;this.dispatchEvent(new Event('characteristicvaluechanged'));}
    });
  }
  const control = attribute('00008000-0001-11e1-ac36-0002a5d5c51b');
  const channels = Object.fromEntries(kinds.map(k=>[k,attribute(FCU.ids[k])]));
  const term = attribute(FCU.terminal);
  device.gatt={
    connected:false,async connect(){this.connected=true;return this;},
    disconnect(){this.connected=false;device.dispatchEvent(new Event('gattserverdisconnected'));},
    async getPrimaryService(id){
      assert.equal(id,FCU.service);
      return {getCharacteristics:async()=>[control,...Object.values(channels)]};
    },
    async getPrimaryServices(id){
      assert.equal(id,FCU.consoleService);
      return terminal ? [{getCharacteristics:async()=>[term]}] : [];
    }
  };
  const bt = {requestDevice:async opts=>{assert.deepEqual(opts,FCU.requestOptions());return device;}};
  const radio = new FCU.Radio(bt,{progress(){},ready:(...args)=>ready.push(args),missing:k=>missing.push(k),
    packet:(k,v)=>packets.push(FCU.decode(k,v)),lost:()=>lost.push(true),text:t=>messages.push(t)});
  return {radio,bt,device,channels,term,writes,subscriptions,packets,messages,missing,ready,lost};
}

test('practice mixer reads signed inputs and four little endian PWM widths only from recognized firmware',async()=>{
  const p=peripheral(),samples=[];
  p.radio.hooks.mix=x=>samples.push(x);
  await p.radio.connect();
  const good=frame('f4 37 c4 00 01 6400 2c01 0000 5203');
  p.term.push(good);
  assert.equal(samples.length,0);
  p.term.push(new DataView(new TextEncoder().encode('DRNTEST 3.1 / V2').buffer));
  p.term.push(frame('f4 37'));
  p.term.push(frame('f4 37 c4 00 01 6400 2c01 0000 5303'));
  p.term.push(frame('f4 37 65 00 01 6400 2c01 0000 5203'));
  p.term.push(good);
  assert.deepEqual(samples,[{axes:[55,-60,0,1],pwm:[10,30,0,85]}]);
  const sport=frame('f4 64 00 64 00 6202 6202 7003 7003');
  p.term.push(new DataView(new TextEncoder().encode('R:SPORTTEST').buffer));
  p.term.push(sport);
  p.term.push(frame('f4 64 00 64 00 6202 6202 7103 7003'));
  p.term.push(new DataView(new TextEncoder().encode('R:SAFE').buffer));
  p.term.push(sport);
  assert.equal(samples.length,2);
  assert.deepEqual(samples[1],{axes:[100,0,100,0],pwm:[61,61,88,88]});
  assert.deepEqual(p.messages,['DRNTEST 3.1 / V2']);
  p.radio.close();
});

test('build 6 practice angles and post-cut report use different events with validated fields',async()=>{
  const p=peripheral(),mix=[],trips=[];
  p.radio.hooks.mix=x=>mix.push(x);
  p.radio.hooks.trip=x=>trips.push(x);
  await p.radio.connect();
  const head='32 00 00 00 7800 f401 f401 7800 ';
  const valid=frame('f8 '+head+'0ced b004 01 0cfe');
  p.term.push(valid);
  assert.equal(trips.length,0);
  p.term.push(new DataView(new TextEncoder().encode('DRNTEST 3.1 / V2').buffer));
  p.term.push(frame('f4 '+head+'24fa 2c01'));
  p.term.push(frame('f4 '+head+'6fe5 2c01')); // -68.01 degrees
  p.term.push(frame('f4 '+head+'24fa'));
  assert.deepEqual(mix,[{axes:[50,0,0,0],pwm:[12,50,50,12],pitch:-15,roll:3}]);
  p.term.push(valid);
  p.term.push(frame('f8 '+head+'0ced b004 06 0cfe'));
  p.term.push(frame('f8 '+head+'0ced b004 01'));
  assert.deepEqual(trips,[{axes:[50,0,0,0],pwm:[12,50,50,12],pitch:-48.52,roll:12,reason:1,rate:-50}]);
  assert.equal(mix.length,1);
  p.term.push(frame('f4 '+head+'70e5 2c01')); // build 7, -48 minus +20
  assert.equal(mix[1].pitch,-68);
  p.radio.close();
});

test('legacy and trial controllers remain updateable with all controls disabled',async()=>{
  for(const tag of ['V1','T1','T2']){
    const p=peripheral();
    await p.radio.connect();
    p.term.push(new DataView(new TextEncoder().encode('DRNTEST 3.1 / '+tag).buffer));
    await assert.rejects(p.radio.remote('rc:on'));
    await assert.rejects(p.radio.command(new TextEncoder().encode('m:prep')));
    assert.equal(p.radio.active.trial,tag.startsWith('T'));
    p.radio.active.updating=true;
    await p.radio.update('ota?');
    assert.deepEqual(p.writes,[[FCU.terminal,'ota?']]);
    p.radio.close();
  }
});

test('only a recognized 3.x controller accepts the separate RC protocol',async()=>{
  const notify=(p,s)=>p.term.push(new DataView(new TextEncoder().encode(s).buffer));
  for(const [name,version,enabled] of [
    ['DRNTEST','2.0',false],['DRNTEST','1.1',false],['DRNTEST','3.2',false],['DRNTEST','3.1',true],
    ['DRNother','3.0',false],['DRNTEST','3.0',true]
  ]){
    const p=peripheral({name});
    const replies=[];
    p.radio.hooks.remote=s=>replies.push(s);
    await p.radio.connect();
    await assert.rejects(p.radio.remote('rc:on'));
    notify(p,'DRNTEST '+version+' / V2');
    if(!enabled){
      await assert.rejects(p.radio.remote('rc:on'));
      assert.equal(p.writes.length,0);
    }else{
      assert.ok(p.radio.active.bench);
      for(const v of ['rc:on','rc:prep','!','rc:off'])await p.radio.remote(v);
      notify(p,'R:QUIET');notify(p,'R:READY');notify(p,'R:TEST');
      assert.deepEqual(replies,['R:QUIET','R:READY','R:TEST']);
      assert.equal(p.messages.length,1);
      await assert.rejects(p.radio.command(new TextEncoder().encode('rc:on')));
      for(const v of ['arm','rc:key','key?','rc:arm',new Uint8Array(20),new Uint8Array([243])])
        await assert.rejects(p.radio.remote(v));
      const frame=new Uint8Array(8);frame[0]=0xf3;
      for(const [i,v] of [[1,2],[4,1],[5,255],[6,1],[7,1]]){
        frame[i]=v;await assert.rejects(p.radio.remote(frame));frame[i]=0;
      }
      await p.radio.remote(frame);
      frame[2]=1;frame[4]=101;await assert.rejects(p.radio.remote(frame));
      frame[4]=99;frame[6]=155;await assert.rejects(p.radio.remote(frame));
      frame[6]=156;await p.radio.remote(frame);
      assert.equal(p.writes.length,6);
        frame[0]=0xf5;
        if(version==='3.1')await p.radio.remote(frame);
        else await assert.rejects(p.radio.remote(frame));
        frame[1]=2;await assert.rejects(p.radio.remote(frame));
    }
    p.radio.close();
    await assert.rejects(p.radio.remote('rc:on'));
  }
});

test('complete session subscribes without command writes, only explicit info queries reach terminal',async()=>{
  const p=peripheral();
  await p.radio.connect();
  assert.deepEqual(p.ready,[[['motion','environment','arming'],true]]);
  assert.deepEqual(p.writes,[]);
  assert.deepEqual(p.subscriptions,[...Object.values(FCU.ids),FCU.terminal]);
  p.channels.arming.push(frame('000000'));
  assert.equal(p.packets[0].armed,false);
  await assert.rejects(p.radio.query('arm'),/Unknown query/);
  for (const query of ['versionFw','versionBle','info']) await p.radio.query(query);
  assert.deepEqual(p.writes,['versionFw','versionBle','info'].map(s=>[FCU.terminal,s]));
  p.term.push(frame('44524e5445535400'));
  assert.deepEqual(p.messages,['DRNTEST']);
  p.device.gatt.disconnect();
  p.channels.arming.push(frame('000001'));
  assert.equal(p.packets.length,1);
  assert.deepEqual(p.lost,[true]);
  await assert.rejects(p.radio.query('info'),/No terminal/);
  await p.radio.connect();
  p.channels.arming.push(frame('010000'));
  assert.equal(p.packets.length,2);
  p.radio.close();
  assert.equal(p.lost.length,1);
});

test('partial services work, missing sensors and unrelated devices cannot open a console',async()=>{
  const p=peripheral({kinds:['motion','environment'],bad:[FCU.ids.motion]});
  await p.radio.connect();
  assert.deepEqual(p.ready,[[['environment'],false]]);
  assert.deepEqual(p.missing,['motion','arming']);
  const other=peripheral({name:'Other'});
  await other.radio.connect();
  await assert.rejects(other.radio.query('info'),/No terminal/);
  assert.equal(other.writes.length,0);
  const bad=peripheral({kinds:['arming']});
  await assert.rejects(bad.radio.connect(),/Wrong profile/);
  assert.equal(bad.device.gatt.connected,false);
  const denied=peripheral({bad:[FCU.ids.motion,FCU.ids.environment]});
  await assert.rejects(denied.radio.connect(),/No notifications/);
  assert.equal(denied.device.gatt.connected,false);
});

test('cancellation and a late selection leave the app disconnected',async()=>{
  assert.equal(FCU.requestOptions().filters[0].namePrefix,'DRN');
  assert.equal(FCU.requestOptions(true).acceptAllDevices,true);
  assert.equal(FCU.requestOptions(true).filters,undefined);
  const p=peripheral();
  p.bt.requestDevice=async()=>{throw new DOMException('Cancelled','NotFoundError');};
  await assert.rejects(p.radio.connect(),{name:'NotFoundError'});
  let resolve;
  p.bt.requestDevice=()=>new Promise(r=>{resolve=r;});
  const waiting=p.radio.connect();
  p.radio.close();
  resolve(p.device);
  await waiting;
  assert.equal(p.device.gatt.connected,false);
  assert.deepEqual(p.ready,[]);
});
