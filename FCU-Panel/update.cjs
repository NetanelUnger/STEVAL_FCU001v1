'use strict';
const {readFile}=require('node:fs/promises');
const path=require('node:path');
const {createHmac,timingSafeEqual}=require('node:crypto');
const base={A:0x08010000,B:0x08020000};
function checked(blob,letter,key) {
  if(blob.length<48+1024 || blob.length>48+0xff00 || blob.length%16 ||
     blob.toString('ascii',0,4)!=='FCU1' || blob.readUInt32LE(4)!==base[letter] ||
     blob.readUInt32LE(12)!==blob.length-48 || blob.readUInt32LE(8)===0 ||
     blob.readUInt32LE(8)===0xffffffff || blob.readUInt32LE(48)!==0x20010000 ||
     !(blob[52]&1) || blob.readUInt32LE(52)<base[letter]+256 ||
     blob.readUInt32LE(52)>=base[letter]+blob.length-48)throw Error('Invalid package');
  const tag=createHmac('sha256',key).update(blob.subarray(0,16)).update(blob.subarray(48)).digest();
  if(!timingSafeEqual(blob.subarray(16,48),tag))throw Error('Invalid authentication');
  return blob.readUInt32LE(8);
}
function proof(body,key){
  const current=String.fromCharCode(body[0]);
  if(body.length!==15 || !base[current] || body[9]!==0xf6 || ![1,2].includes(body[10]))
    throw Error('Invalid gate');
  const gate=Buffer.alloc(20);
  gate.write('FCUGATE1');body.copy(gate,8,1,9);gate.writeUInt32LE(base[current],16);
  const cmd=body.subarray(9);
  const tag=createHmac('sha256',key).update(gate).update(cmd).digest();
  return Buffer.concat([cmd,tag.subarray(0,14)]);
}
async function serve(req,res,route,allowed){
  res.setHeader('Cache-Control','no-store');
  const h=req.headers,pack=route==='/ota/package';
  if(req.method!=='POST' || !allowed.includes(h.host) || h.origin!=='http://'+h.host ||
     h['sec-fetch-site']!=='same-origin' || h['content-type']!=='application/octet-stream' ||
     h['content-length']!==(pack?'1':'15') || h['transfer-encoding'])return res.writeHead(403).end();
  let key;
  try{
    const parts=[];
    for await(const part of req)parts.push(part);
    const q=Buffer.concat(parts),slot=String.fromCharCode(q[0]);
    if(!base[slot] || q.length!==(pack?1:15))return res.writeHead(400).end();
    const dir=path.join(__dirname,'../Firmware/Bench');
    key=await readFile(path.join(dir,'private/ota.key'));
    if(key.length!==32)throw Error('Key');
    // Only the two independently authenticated application files are accessible.
    // The wired bootloader, control keys and backups are never served.
    const letter=pack || q[10]===2 ? slot : slot==='A'?'B':'A';
    const blob=await readFile(path.join(dir,'out/ota/release',letter+'.fcu'));
    const version=checked(blob,letter,key);
    if(!pack && version!==q.readUInt32LE(11))throw Error('Mismatched release');
    res.writeHead(200,{'Content-Type':'application/octet-stream','X-Content-Type-Options':'nosniff'})
       .end(pack?blob:proof(q,key));
  } catch(err){
    if(!res.headersSent)res.writeHead(err.code==='ENOENT'?404:400);
    res.end();
  } finally{key?.fill(0)}
}
module.exports={serve,checked,proof};
