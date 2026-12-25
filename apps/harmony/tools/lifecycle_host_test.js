// Real addon, separate processes/Workers: no synthetic keepalive may hide an
// environment teardown bug. These are Node runtime checks, not a tablet test.
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const addon = process.argv[2];
assert(addon && require('node:path').isAbsolute(addon));
const normal = `const c=require(${JSON.stringify(addon)});c.init();
 c.cameraOperation('stop','',true).then(r=>{if(r.code!==0)throw Error(r.message);console.log('DONE');});`;
const forced = `const {Worker}=require('node:worker_threads');
 (async()=>{for(let i=0;i<12;i++){
  const w=new Worker(${JSON.stringify(`const {parentPort}=require('node:worker_threads');
   const c=require(${JSON.stringify(addon)});c.init();
   c.cameraSetUsbHandler(()=>parentPort.postMessage('pending'));
   c.cameraOperation('connect','mock',true);`)},{eval:true});
  await new Promise((resolve,reject)=>{w.once('message',resolve);w.once('error',reject);});
  await w.terminate();
 }console.log('DONE');})().catch(e=>{console.error(e);process.exitCode=1;});`;
for (const [name, code] of [['natural exit during operation',normal],['forced Worker termination',forced]]) {
  for (let i=0;i<3;i++) {
    const result=spawnSync(process.execPath,['-e',code],{encoding:'utf8',timeout:15000});
    assert.equal(result.error,undefined,name+': '+result.error);
    assert.equal(result.status,0,name+': '+result.signal+' '+result.stderr);
    assert.match(result.stdout,/DONE/,name+': completion must actually run');
  }
}
console.log('LIFECYCLE HOST TEST PASSED: referenced completion, natural exit, 36 forced Worker terminations');
