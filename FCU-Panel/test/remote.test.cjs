'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {header,signed,tiltDifferences}=require('../dist/remote.js');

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

test('nonce is signed locally and only 20 bytes go to the terminal',async t=>{
  const head=header(false,43,[8,-7,6,-5]);
  const nonce='0123456789abcdef';
  const tag=Buffer.alloc(12,48);
  const signer=t.mock.method(globalThis,'fetch',async(path,opt)=>{
    assert.equal(path,'/remote/sign');
    assert.equal(opt.method,'POST');
    assert.deepEqual([...opt.body],[...Buffer.from(nonce,'hex'),...head]);
    return new Response(tag);
  });
  assert.deepEqual([...await signed(nonce,head)],[...head,...tag]);
  await assert.rejects(signed('short',head));
  assert.equal(signer.mock.callCount(),1);
  signer.mock.mockImplementation(async()=>new Response(tag.slice(1)));
  await assert.rejects(signed(nonce,head));
});
