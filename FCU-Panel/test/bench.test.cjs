'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const bench=require('../dist/bench.js');
const {Radio,terminal}=require('../dist/protocol.js');

test('60 stable level samples produce incremental trim in mg and tenths of a degree per second',()=>{
  const points=Array.from({length:60},()=>({acc:[.013,.014,1.027],gyro:[1.9,.1,.4]}));
  assert.deepEqual(bench.calibrate(points),[13,14,27,19,1,4]);
  assert.deepEqual(bench.calibrate(points,[-2,1,-1,1,0,0]),[11,15,26,20,1,4]);
  assert.equal(bench.calibrate(points.slice(1)),null);
  points[4].gyro[2]=4.2;
  assert.equal(bench.calibrate(points),null);
  assert.equal(bench.calibrate(Array(60).fill({acc:[0,0,-1],gyro:[0,0,0]})),null);
});

test('config packets match STM32 signed offsets, thousandths and bounds',()=>{
  assert.equal(Buffer.from(bench.config(0xc1,[0,-1,2,-3,4,5])).toString('hex'),'c10000ffff0200fdff04000500');
  const gains=[.4,.06,.005,.4,.06,.005,.3,.04,.003];
  assert.equal(Buffer.from(bench.config(0xc2,gains)).toString('hex'),'c290013c00050090013c0005002c0128000300');
  for (const v of [NaN,Infinity,1.01,-1]) {
    const invalid=gains.slice();invalid[2]=v;
    assert.throws(()=>bench.config(0xc2,invalid));
  }
  assert.throws(()=>bench.config(0xc1,[0,0,0,0,81,0]));
  assert.throws(()=>bench.config(0xc1,[221,0,0,0,0,0]));
  assert.throws(()=>bench.config(0xcd,gains));
});

test('only recognized V2 connections can issue bench commands, with no fallback to legacy writes',async()=>{
  const sent=[];
  const radio=new Radio(null,{});
  radio.active={alive:true,console:{uuid:terminal,properties:{write:true},
    writeValueWithResponse:async b=>sent.push([...b])}};
  const command=(m,d,seq)=>Uint8Array.from([0xd2,m,d,seq]);
  await assert.rejects(radio.command(command(0,0,0)));
  radio.active.bench=true;
  for(const frame of [command(5,5,0),command(0,5,0),command(1,4,0),command(4,36,0),
      command(1,10,32),command(0,0,1),Uint8Array.from([0xd2,1,5,0,...Array(16).fill(0)]),new TextEncoder().encode("key?")]){
    await assert.rejects(radio.command(frame));
  }
  assert.deepEqual(sent,[]);
  await radio.command(new TextEncoder().encode("m:prep"));
  await radio.command(command(0,0,0));
  await radio.command(new Uint8Array([33]));
  assert.equal(sent.length,3);
  assert.equal(sent[2][0],33);
  radio.active.busy=true;
  await assert.rejects(radio.command(command(1,10,1)));
  radio.active=null;
  await assert.rejects(radio.command(command(1,10,2)));
});
