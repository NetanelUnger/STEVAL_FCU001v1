'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {createHmac} = require('node:crypto');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const {createSigner} = require('../static/signer.js');
const wire = require('../dist/protocol.js');
const {header} = require('../dist/remote.js');
const {checked,proof} = require('../update.cjs');
const docs = readFileSync(join(__dirname,'../BLE.md'),'utf8');
const nonce = Buffer.from('0102030405060708','hex');
const file = bytes => new File([bytes],'fixture');
const hex = bytes => Buffer.from(bytes).toString('hex');

test('the published GATT table and its read-only example match the client',async()=>{
  for (const id of [wire.service,wire.consoleService,wire.terminal,...Object.values(wire.ids)]) {
    assert.equal(docs.split(id).length,2);
  }
  const script = docs.split('```js\n')[1].split('```')[0];
  const events = [];
  class Radio {
    async connect(){events.push('connect')}
    async query(q){events.push(q)}
  }
  const observe = new Function('FCU','navigator',script+'\nreturn observe')({Radio},{});
  assert.ok(await observe() instanceof Radio);
  assert.deepEqual(events,['connect','versionFw']);
});

test('the BLE Wiki test vectors agree with Web Crypto and Node HMAC',async()=>{
  const signer = createSigner();
  const key = Buffer.alloc(32);
  await signer.load('controlKey',[file(key)]);
  const heads = [header(false,0,[0,0,0,0]),header(false,1,[45,10,5,8]),
    header(false,2,[50,-50,0,0]),Uint8Array.of(0xd2,0,0,0)];
  for (const head of heads) {
    const req = Buffer.concat([nonce,head]);
    const result = await signer.sign(req);
    const tag = createHmac('sha256',key).update(req).digest().subarray(0,20-head.length);
    assert.equal(hex(result),hex(Buffer.concat([head,tag])));
    assert.ok(docs.includes(hex(result)));
  }
});

test('static signing rejects malformed requests, missing, replaced and cleared credentials',async()=>{
  const signer = createSigner();
  const request = h=>Buffer.concat([nonce,Buffer.from(h,'hex')]);
  const first = request('f500000000000000');
  await assert.rejects(signer.sign(first));
  await signer.load('controlKey',[file(Buffer.alloc(32,12))]);
  assert.equal((await signer.sign(first)).length,20);
  for(const bad of ['','d2010400','d2012400','d2000002','d2050800','d2021820',
    'f301000001000000','f302010000000000','f301ffff32000000','f301010065000000',
    'f301010064800000','f301010064006500','f3010100640000ff01','f701010064000000'])
    await assert.rejects(signer.sign(request(bad)));
  await assert.rejects(signer.load('controlKey',[file(Buffer.alloc(31))]));
  assert.equal(signer.ready,false);
  const pending=signer.load('controlKey',[file(Buffer.alloc(32,1))]);
  signer.clear();
  await pending;
  await assert.rejects(signer.sign(first));
});

function image(slot,version,key){
  const base = slot==='A'?0x08010000:0x08020000;
  const blob = Buffer.alloc(48+2048);
  blob.write('FCU1');blob.writeUInt32LE(base,4);blob.writeUInt32LE(version,8);
  blob.writeUInt32LE(blob.length-48,12);blob.writeUInt32LE(0x20010000,48);
  blob.writeUInt32LE(base+0x201,52);
  createHmac('sha256',key).update(blob.subarray(0,16)).update(blob.subarray(48)).digest().copy(blob,16);
  return blob;
}

test('static OTA verifies authenticated packages, target, version and both gate directions',async()=>{
  const signer = createSigner(), key = Buffer.alloc(32,17);
  const a = image('A',27,key), b = image('B',28,key);
  const gate = (slot,op,v)=>Buffer.concat([Buffer.from(slot),nonce,Buffer.from([0xf6,op,v,0,0,0])]);
  await signer.load('updates',[file(a),file(b)]);
  await assert.rejects(signer.ota('package',Buffer.from('A')));
  await signer.load('updateKey',[file(key)]);
  for(const [slot,blob] of [['A',a],['B',b]]){
    const version=checked(blob,slot,key);
    const read=await signer.ota('package',Buffer.from(slot));
    assert.equal(hex(read),hex(blob));
    read.fill(0);
    for(const q of [gate(slot,2,version),gate(slot==='A'?'B':'A',1,version)])
      assert.equal(hex(await signer.ota('gate',q)),hex(proof(q,key)));
    await assert.rejects(signer.ota('gate',gate(slot,2,version+1)));
  }
  await assert.rejects(signer.ota('gate',gate('B',3,28)));
  for(const i of [0,16,48,52,180]){
    const modified=Buffer.from(b); modified[i]^=1;
    await signer.load('updates',[file(modified)]);
    await assert.rejects(signer.ota('package',Buffer.from('B')));
    await assert.rejects(signer.ota('gate',gate('A',1,28)));
  }
  await signer.load('updates',[file(b)]);
  await assert.rejects(signer.ota('package',Buffer.from('A')));
  signer.clear();
  await assert.rejects(signer.ota('gate',gate('A',1,28)));
});
