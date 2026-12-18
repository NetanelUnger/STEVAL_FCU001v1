'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {createHmac} = require('node:crypto');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const {createSigner} = require('../static/signer.js');
const wire = require('../dist/protocol.js');
const {motorFrame} = require('../dist/bench.js');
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

test('the BLE Wiki control examples are complete V2 packets',()=>{
  for(const packet of [header(false,0,[0,0,0,0]),header(false,1,[45,10,5,8]),
    header(false,2,[50,-50,0,0]),motorFrame(0,0,0)]) {
    assert.ok(docs.split(/\r?\n/).includes(hex(packet)));
  }
});

test('static signer only accepts OTA credentials and discards stale imports',async()=>{
  const signer=createSigner();
  const key=file(Buffer.alloc(32,12));
  assert.equal(signer.sign,undefined);
  await assert.rejects(signer.load('controlKey',[key]));
  await signer.load('updateKey',[key]);
  assert.ok(signer.status());
  await assert.rejects(signer.load('updateKey',[file(Buffer.alloc(31))]));
  assert.equal(signer.status(),'');
  const pending=signer.load('updateKey',[key]);
  signer.clear();
  await pending;
  assert.equal(signer.status(),'');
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
