// Real Node-API addon and core. No microphone/USB/real-device claims.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const core = require(process.argv[2]);
const modelRoot = process.argv[3];
const sample = process.argv[4];
const state = () => JSON.parse(core.interactionState());

async function main() {
  assert.equal(core.init(), '');
  assert.equal(state().mode, 1);
  assert.equal(core.submitText('先别切高度图'), '');
  assert.equal(state().mode, 1);
  assert.equal(core.submitText('我想看看高度'), '');
  assert.equal(state().mode, 2);
  assert.equal(core.encodeLatestPcb12(1), undefined, 'undefined height view must not send fake data');
  core.handleButton();
  assert.equal(state().mode, 1);
  core.submitText('不是找杯子，是找水瓶');
  assert.equal(state().target, '水瓶');
  assert.equal(state().mode, 3);
  core.submitText('不找了');
  assert.equal(state().target, '');
  core.submitText('帮我对准楼梯');
  assert.equal(state().mode, 4);
  assert.equal(state().alignStairs, true);
  assert(core.encodeLatestPcb12(2) instanceof ArrayBuffer, 'awaiting stair alignment uses the defined flat frame');
  core.submitText('不用对准了');
  assert.equal(state().mode, 1);
  assert.notEqual(core.voiceBegin(), '');
  assert.equal(state().speechReady, false);
  const load = core.voiceTask('load', '/missing-resources', new ArrayBuffer(0));
  assert.throws(() => core.voiceTask('finish', '', new ArrayBuffer(0)), /上一项/);
  assert((await load).error.length > 0);
  assert.throws(() => core.voiceTask('unknown', '', new ArrayBuffer(0)), /不支持/);
  assert.throws(() => core.voiceTask('accept', '', new Uint8Array(1)), /长度/);
  assert.throws(() => core.voiceTask('accept', '', new Uint8Array(64002)), /长度/);
  assert.equal((await core.voiceTask('accept', '', new Uint16Array(8))).error, '');
  assert.equal(core.encodeLatestPcb12(NaN), undefined);
  assert.equal(core.encodeLatestPcb12(0), undefined);
  assert(core.lastError().length > 0);
  console.log('PASS real NAPI text/Session, missing modules, input validation, bounded speech tasks');

  if (modelRoot) {
    const loaded = await core.voiceTask('load', modelRoot, new ArrayBuffer(0));
    assert.equal(loaded.error, '');
    assert.equal(state().speechReady, true);
    const output = await core.voiceTask('synthesize', '左前方约两米有障碍', new ArrayBuffer(0));
    assert.equal(output.error, '');
    const wave = Buffer.from(output.audio);
    assert.equal(wave.subarray(0, 4).toString(), 'RIFF');
    assert(wave.length > 44 && wave.readUInt32LE(24) >= 8000);
    assert.equal(core.voiceBegin(), '');
    core.voiceCancel();
    const before = state().announcementId;
    await core.voiceTask('accept', '', new Uint16Array(160));
    await core.voiceTask('finish', '', new ArrayBuffer(0));
    assert.equal(state().announcementId, before, 'cancelled input cannot execute');
    if (sample) {
      const pcm = fs.readFileSync(sample).subarray(44);
      assert.equal(core.voiceBegin(), '');
      for (let i = 0; i < pcm.length && state().listening; i += 3200) {
        // A non-zero-offset view tests the bridge's byte-count/offset handling.
        const result = await core.voiceTask('accept', '', pcm.subarray(i, i + 3200));
        assert.equal(result.error, '');
      }
      assert.equal((await core.voiceTask('finish', '', new ArrayBuffer(0))).error, '');
      assert(state().transcript.length > 0);
    }
    console.log('PASS real sherpa ASR/TTS NAPI, WAV output, cancellation, final transcript');
  }
  console.log('INTERACTION HOST PASSED (not a real-device test)');
}
main().catch(e => { console.error(e); process.exitCode = 1; });
