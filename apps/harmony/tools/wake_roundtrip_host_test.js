// Real local TTS -> ASR -> native wake gate. Synthetic audio, not real-device accuracy.
const assert = require('node:assert/strict');
const core = require(process.argv[2]);
const root = process.argv[3];
const state = () => JSON.parse(core.interactionState());
async function speech(text) {
  const result = await core.voiceTask('synthesize', text, new ArrayBuffer(0));
  assert.equal(result.error, '');
  const wave=Buffer.from(result.audio);const rate=wave.readUInt32LE(24);const count=(wave.length-44)/2;
  const input=new Int16Array(Math.floor(count*16000/rate));
  for(let i=0;i<input.length;i++) {
    const at=i*rate/16000,lo=Math.floor(at),hi=Math.min(count-1,lo+1);
    input[i]=Math.round(wave.readInt16LE(44+lo*2)*(1-(at-lo))+wave.readInt16LE(44+hi*2)*(at-lo));
  }
  return input;
}
async function feed(pcm) {
  for(let i=0;i<pcm.length && state().listening;i+=1600) {
    const result=await core.voiceTask('accept','',pcm.subarray(i,i+1600));assert.equal(result.error,'');
  }
}
async function utterance(text) { await feed(await speech(text));await feed(new Int16Array(24000)); }
async function main() {
  assert.equal(core.init(),'');assert.equal((await core.voiceTask('load',root,new ArrayBuffer(0))).error,'');
  assert.throws(()=>core.voiceBegin('unknown'),/模式/);
  assert.equal(core.voiceBegin('wake'),'');
  const original=state().wakeId;
  await utterance('看一下高度');
  assert.equal(state().mode,1);assert.equal(state().wakeId,original);assert.equal(state().waitingForWake,true);
  console.log('PASS actual ASR ignores a valid command before wake');
  await utterance('灵触随行');
  console.log('wake-only state:',JSON.stringify(state()));
  if(state().wakeId===original) {
    core.voiceCancel();core.voiceBegin('command');await utterance('灵触随行');
    await core.voiceTask('finish','',new ArrayBuffer(0));console.log('diagnostic wake transcription:',state().transcript);
    throw new Error('Wake phrase was not detected');
  }
  assert.equal(state().wakeId,original+1);assert.equal(state().waitingForWake,false);assert.equal(state().listening,true);
  await utterance('看一下高度');
  assert.equal(state().mode,2);assert.equal(state().listening,false);
  console.log('PASS actual wake-only followed by a separate command');
  assert.equal(core.voiceBegin('wake'),'');
  const combined = await speech('灵触随行，帮我找水杯');
  await feed(combined);await feed(new Int16Array(24000));
  console.log('wake-and-command state:',JSON.stringify(state()));
  if(state().target!=='水杯') {
    core.voiceCancel();core.voiceBegin('command');await feed(combined);
    await core.voiceTask('finish','',new ArrayBuffer(0));console.log('diagnostic combined transcription:',state().transcript);
    throw new Error('Combined wake/command was not detected');
  }
  assert.equal(state().target,'水杯');assert.equal(state().mode,3);
  console.log('PASS actual wake and command in the same utterance');
  assert.equal(core.voiceBegin('wake'),'');const before=state().wakeId;
  await utterance('不要说灵触随行');
  assert.equal(state().wakeId,before);assert.equal(state().waitingForWake,true);
  core.voiceCancel();
  console.log('PASS actual negative mention cannot wake or execute');
  console.log('SYNTHETIC WAKE PASSED: 4 scenarios; not human/noisy/tablet acceptance');
}
main().catch(e=>{console.error(e);process.exitCode=1;});
