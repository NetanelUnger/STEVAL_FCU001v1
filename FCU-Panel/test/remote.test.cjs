'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {header,tiltDifferences,init}=require('../dist/remote.js');

test('practice compares left vs right and rear vs front, excluding collective and yaw',()=>{
  assert.deepEqual(tiltDifferences([0,0,0,0]),[0,0]);
  assert.deepEqual(tiltDifferences([31,57,31,57]),[0,0]);
  assert.deepEqual(tiltDifferences([30,30,45,45]),[15,0]);
  assert.deepEqual(tiltDifferences([45,45,30,30]),[-15,0]);
  assert.deepEqual(tiltDifferences([52,40,40,52]),[0,12]);
  assert.deepEqual(tiltDifferences([40,52,52,40]),[0,-12]);
  assert.deepEqual(tiltDifferences([47.9,36.2,40.1,51.8]),[3.9,11.7]);
});

test('mode is explicit, neutral always comes first and sequence never wraps',()=>{
  assert.deepEqual([...header(false,0,[0,0,0,0],true)],[0xf5,0,0,0,0,0,0,0]);
  assert.deepEqual([...header(true,1,[60,0,-100,100],true)],[0xf5,1,1,0,60,0,156,100]);
  assert.throws(()=>header(true,0,[0,0,0,1],true));
  assert.throws(()=>header(false,0,[0,0,0,0],'sport'));
  assert.deepEqual([...header(false,0,[0,0,0,0])],[0xf3,0,0,0,0,0,0,0]);
  assert.deepEqual([...header(true,0x23ff,[70,-100,100,-1])],[0xf3,1,255,35,70,156,100,255]);
  for(const v of [[1,0,0,0],[0,-1,0,0],[0,0,1,0],[0,0,0,1]])
    assert.throws(()=>header(true,0,v));
  for(const v of [[-1,0,0,0],[101,0,0,0],[1,101,0,0],[1,0,-101,0],[1,0,0,.1],[1,2,3]])
    assert.throws(()=>header(false,1,v));
  for(const n of [65535,65536,1.5,-1])assert.throws(()=>header(true,n,[0,0,0,0]));
  assert.throws(()=>header('false',0,[0,0,0,0]));
});

test('control frames are complete without a network signer',()=>{
  assert.deepEqual([...header(false,43,[8,-7,6,-5])],[0xf3,0,43,0,8,249,6,251]);
  assert.equal(require('../dist/remote.js').signed,undefined);
});

test('one trusted click starts a neutral handshake and a refusal never retries',async t=>{
  const elements=new Map();
  function element(id){
    if(!elements.has(id))elements.set(id,{
      setAttribute(){},classList:{toggle(){}},querySelector:()=>({style:{}})
    });
    return elements.get(id);
  }
  global.document={getElementById:element,addEventListener(){},hidden:false};
  global.window={addEventListener(){}};
  let ui;
  t.after(()=>{ui?.reset();delete global.document;delete global.window});
  const writes=[];
  const radio={active:{remote:true,ota:true},async remote(value){
    writes.push(value);
    const reply={'rc:on':'R:QUIET','rc:prep':'R:READY','!':'R:SAFE'}[value];
    if(reply)ui.reply(reply);
  }};
  ui=init({radio,mode:()=>'live',now:()=>0,log(){},finish:assert.fail,stateLine(){},benchBusy:()=>false});
  const settle=()=>new Promise(resolve=>setImmediate(resolve));
  ui.show('flight');await settle();
  const arm=element('rcArm');
  const click={isTrusted:true,button:0,detail:1};
  arm.onclick({...click,isTrusted:false});
  arm.onclick({...click,detail:2});
  document.hidden=true;
  arm.onclick(click);
  document.hidden=false;
  assert.deepEqual(writes,['rc:on']);
  arm.onclick(click);
  assert.equal(writes.at(-1),'rc:prep');
  arm.onclick(click);
  await settle();
  assert.deepEqual(writes.slice(1),['rc:prep',header(false,0,[0,0,0,0])]);
  ui.reply('R:LEVEL');await settle();
  assert.equal(writes.at(-1),'!');
  assert.match(element('rcMessage').textContent,/אופק/);
  element('rcReal').onclick();
  arm.onclick(click);await settle();
  assert.deepEqual(writes.at(-1),header(true,0,[0,0,0,0]));
  ui.reply('R:BAT');await settle();
  assert.match(element('rcMessage').textContent,/מתח/);
  assert.equal(writes.at(-1),'!');
  assert.equal(writes.length,7);
});
