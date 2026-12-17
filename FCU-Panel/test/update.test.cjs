'use strict';
const test=require('node:test'),assert=require('node:assert/strict');
const {createHmac}=require('node:crypto');
const {chunk,parse,inspect}=require('../dist/update.js');
const {checked,proof}=require('../update.cjs');
const key=Buffer.alloc(32,81);
function image(){
  const b=Buffer.alloc(48+4096);
  b.write('FCU1');
  b.writeUInt32LE(0x08020000,4);
  b.writeUInt32LE(29,8);
  b.writeUInt32LE(4096,12);
  b.writeUInt32LE(0x20010000,48);
  b.writeUInt32LE(0x08020501,52);
  createHmac('sha256',key).update(b.subarray(0,16)).update(b.subarray(48)).digest().copy(b,16);
  return b;
}
test('client and server check slot, version, size, vectors, tag and payload',()=>{
  const b=image();
  assert.equal(checked(b,'B',key),29);assert.equal(inspect(b,'B'),29);
  assert.throws(()=>checked(b,'A',key));assert.throws(()=>checked(b,'B',Buffer.alloc(32)));
  assert.throws(()=>inspect(b,'A'));assert.throws(()=>inspect(b.subarray(1),'B'));
  for(const i of [0,6,9,13,22,48,52,65,b.length-1]){
    b[i]^=1;assert.throws(()=>checked(b,'B',key));b[i]^=1;
  }
});
test('the page sends all authenticated bytes and little-endian indices',()=>{
  const b=image(),out=[];
  for(let i=0;i<b.length/16;i++){
    const f=chunk(b,i);
    assert.equal(f[0],247);assert.equal(f.length,19);assert.equal(f[1]+256*f[2],i);
    out.push(f.slice(3));
  }
  assert.deepEqual(Buffer.concat(out),b);
  assert.deepEqual(parse('U:SB0000001dT'),{slot:'B',version:29,trial:true});
  assert.deepEqual(parse('U:SA00000001C'),{slot:'A',version:1,trial:false});
  assert.throws(()=>parse('U:SC00000001C'));
});
test('authorization is bound to challenge, action, running slot and version',()=>{
  const q=Buffer.from('410102030405060708f60102000000','hex');
  const p=proof(q,key);
  assert.equal(p.length,20);
  assert.deepEqual(p.subarray(0,6),q.subarray(9));
  assert.deepEqual(p.subarray(6),createHmac('sha256',key).update('FCUGATE1')
      .update(Buffer.from('010203040506070800000108f60102000000','hex')).digest().subarray(0,14));
  for(const [i,v] of [[0,66],[7,53],[10,2],[11,99]]){
    const other=Buffer.from(q);other[i]=v;assert.notDeepEqual(p.subarray(6),proof(other,key).subarray(6));
  }
  q[10]=0;assert.throws(()=>proof(q,key));
});
