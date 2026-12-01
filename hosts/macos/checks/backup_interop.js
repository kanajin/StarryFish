'use strict';
// OpenSSL-backed Node crypto independently verifies the existing GBRBAK01 wire format.
const crypto=require('node:crypto'),cp=require('node:child_process'),assert=require('node:assert/strict');
const executable=process.argv[2];assert.ok(executable);
const password=Buffer.from('synthetic\0pass'),iterations=600000;
function native(mode,input,reject=false){
  const result=cp.spawnSync(executable,[mode],{input,maxBuffer:17*1024*1024,timeout:15000});
  assert.ifError(result.error);assert.equal(result.status,reject?1:0);assert.equal(result.stderr.length,0);
  if(reject)assert.equal(result.stdout.length,0);return result.stdout;
}
function seal(plaintext){
  const header=Buffer.alloc(52);header.write('GBRBAK01');header.writeUInt32LE(1,8);header.writeUInt32LE(1,12);
  header.writeUInt32LE(iterations,16);header.writeUInt32LE(plaintext.length,20);
  for(let i=24;i<52;++i)header[i]=i;
  const key=crypto.pbkdf2Sync(password,header.subarray(24,40),iterations,32,'sha256');
  try{
    const cipher=crypto.createCipheriv('aes-256-gcm',key,header.subarray(40,52));cipher.setAAD(header);
    const ciphertext=Buffer.concat([cipher.update(plaintext),cipher.final()]);
    return Buffer.concat([header,cipher.getAuthTag(),ciphertext]);
  }finally{key.fill(0);}
}
function open(packet){
  assert.equal(packet.subarray(0,8).toString(),'GBRBAK01');assert.equal(packet.readUInt32LE(8),1);
  assert.equal(packet.readUInt32LE(12),1);assert.equal(packet.readUInt32LE(16),iterations);
  assert.equal(packet.readUInt32LE(20),packet.length-68);
  const key=crypto.pbkdf2Sync(password,packet.subarray(24,40),iterations,32,'sha256');
  try{
    const decipher=crypto.createDecipheriv('aes-256-gcm',key,packet.subarray(40,52));
    decipher.setAAD(packet.subarray(0,52));decipher.setAuthTag(packet.subarray(52,68));
    return Buffer.concat([decipher.update(packet.subarray(68)),decipher.final()]);
  }finally{key.fill(0);}
}
let count=0;
for(const size of [1,15,16,17,4097,16*1024*1024]){
  const plaintext=Buffer.alloc(size);for(let i=0;i<size;++i)plaintext[i]=i%251;
  const original=seal(plaintext);assert.deepEqual(native('open',original),plaintext);
  const generated=native('seal',plaintext);assert.deepEqual(open(generated),plaintext);
  assert.notDeepEqual(generated,original);count+=2;
}
const packet=seal(Buffer.from('synthetic private payload'));
for(const offset of [8,12,16,20,24,40,52,68]){const modified=Buffer.from(packet);modified[offset]^=1;native('open',modified,true);++count;}
native('open',packet.subarray(0,-1),true);native('open',Buffer.concat([packet,Buffer.of(0)]),true);count+=2;
console.log(`PASS ${count} independent Node/OpenSSL ↔ native CryptoKit backup cases; no profile or keychain access`);
