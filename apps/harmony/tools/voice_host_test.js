// Run the production ArkTS voice controller with file-pointer and delayed audio mocks.
// This checks resource integrity and lifecycle ordering, not microphone/device quality.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const crypto = require('node:crypto');
const { stripTypeScriptTypes } = require('node:module');
const root = process.argv[2] || '.';
let source = fs.readFileSync(root + '/apps/harmony/entry/src/main/ets/common/VoiceController.ets', 'utf8');
source = source.replace(/^import .*;\r?$/gm, '').replace(/^export /gm, '') +
  '\nglobalThis.VoiceController = VoiceController;';
source = stripTypeScriptTypes(source);
const digest = bytes => crypto.createHash('sha256').update(bytes).digest('hex');
const flush = async () => { for (let i = 0; i < 16; ++i) await Promise.resolve(); };
function deferred() { let resolve; const promise = new Promise(r => { resolve = r; }); return { promise, resolve }; }
function harness() {
  const h = { files: new Map(), directories: new Set(['/private', '/private/voice']), handles: new Map(), resources: new Map(), reads: [], calls: [],
    nextFd: 1, captureHook: null, synthesizeHook: null, stopHook: null, readHook: null, renderers: [],
    ready: true, loadHook: null, beginModes: [], partialWrite: 0, listening: false, waiting: false };
  const fileIo = {
    OpenMode: { READ_ONLY: 1, CREATE: 2, READ_WRITE: 4, TRUNC: 8 },
    accessSync: path => h.files.has(path) || h.directories.has(path),
    statSync: path => ({ size: h.files.get(path)?.length || 0, isDirectory: () => h.directories.has(path) }),
    mkdirSync: path => {
      if (h.directories.has(path) || h.files.has(path)) throw Object.assign(new Error('File exists'), { code: 13900015 });
      const pieces=path.split('/'); for(let i=2;i<=pieces.length;i++) h.directories.add(pieces.slice(0,i).join('/'));
    },
    openSync: (path, mode) => {
      if (mode & 8) h.files.set(path, Buffer.alloc(0));
      assert(h.files.has(path), 'file must exist: ' + path);
      const file = { fd: h.nextFd++ };
      h.handles.set(file.fd, { path, position: 0 });
      return file;
    },
    closeSync: file => { assert(h.handles.delete(file.fd)); },
    readSync: (fd, buffer, options) => {
      const file = h.handles.get(fd);
      // Harmony ReadOptions.offset is relative to the current file pointer.
      file.position += options.offset || 0;
      const bytes = h.files.get(file.path);
      const n = Math.min(options.length, Math.max(0, bytes.length - file.position));
      new Uint8Array(buffer).set(bytes.subarray(file.position, file.position + n));
      file.position += n;
      return n;
    },
    write: async (fd, buffer) => {
      const file = h.handles.get(fd);
      const bytes = Buffer.from(buffer); const count = h.partialWrite ? Math.min(h.partialWrite, bytes.length) : bytes.length;
      const old=h.files.get(file.path);const next=Buffer.alloc(Math.max(old.length,file.position+count));old.copy(next);
      bytes.copy(next,file.position,0,count);h.files.set(file.path,next);file.position+=count;
      return count;
    },
    renameSync: (from, to) => { h.files.set(to, h.files.get(from)); h.files.delete(from); }
  };
  const context = { filesDir: '/private', resourceManager: { getRawFileContent: async path => {
    h.reads.push(path); assert(h.resources.has(path), 'missing resource: ' + path);
    return Uint8Array.from(h.resources.get(path));
  } } };
  const core = {
    voiceBegin: mode => { h.calls.push('begin'); h.beginModes.push(mode); h.waiting=mode==='wake'; return ''; },
    voiceCancel: () => { h.calls.push('cancel'); h.listening=false;h.waiting=false; },
    interactionState: () => JSON.stringify({ listening: h.listening, waitingForWake:h.waiting, speechReady:h.ready }),
    voiceTask: async (operation, text, bytes) => {
      h.calls.push(operation);
      if (operation === 'load') {const result=h.loadHook?await h.loadHook():{error:''};h.ready=result.error==='';return result;}
      if (operation === 'synthesize' && h.synthesizeHook) return await h.synthesizeHook();
      return { error: '' };
    }
  };
  const audio = {
    AudioSamplingRate: { SAMPLE_RATE_16000: 16000 }, AudioChannel: { CHANNEL_1: 1 },
    AudioSampleFormat: { SAMPLE_FORMAT_S16LE: 1 }, AudioEncodingType: { ENCODING_TYPE_RAW: 1 },
    SourceType: { SOURCE_TYPE_MIC: 1 }, StreamUsage: { STREAM_USAGE_ACCESSIBILITY: 1 },
    AudioState: { STATE_RUNNING: 2 },
    createAudioCapturer: async () => {
      h.calls.push('createCapturer');
      if (h.captureHook) await h.captureHook();
      return h.input;
    },
    createAudioRenderer: async () => {
      const output = { state: 1, start: async () => { output.state = 2; },
        stop: async () => { if (h.stopHook) await h.stopHook(); output.state = 1; },
        write: async bytes => bytes.byteLength, drain: async () => {},
        release: async () => { output.releases++; }, releases: 0 };
      h.renderers.push(output); return output;
    }
  };
  h.input = { state: 1, starts: 0, releases: 0,
    start: async () => { h.input.starts++; h.input.state = 2; },
    stop: async () => { h.input.state = 1; },
    read: async () => {if(h.readHook)await h.readHook();return new ArrayBuffer(3200);}, release: async () => { h.input.releases++; } };
  const sandbox = { fs: fileIo, nativeEntry: core, audio, console,
    cryptoFramework: { createMd: () => {
      const hash = crypto.createHash('sha256');
      return { update: async blob => { hash.update(blob.data); },
        digest: async () => ({ data: new Uint8Array(hash.digest()) }) };
    } }, util: { TextDecoder: class { decodeToString(bytes) { return Buffer.from(bytes).toString('utf8'); } } } };
  vm.runInNewContext(source, sandbox);
  h.voice = new sandbox.VoiceController(() => context);
  h.manifest = entries => h.resources.set('voice/manifest.json', Buffer.from(JSON.stringify({ sherpa_version: '2.0.3', files: entries })));
  return h;
}
function manual(h) {
  h.voice.setWakeEnabled(false);h.voice.setMicrophoneAuthorized(true);h.voice.startListening();return h.voice.captureTask;
}
async function main() {
  {
    const h = harness();
    const bytes = Buffer.alloc(65536 * 3 + 317);
    for (let i = 0; i < bytes.length; ++i) bytes[i] = (i * 31 + (i >>> 16)) & 255;
    h.resources.set('voice/asr/encoder.onnx', bytes);
    h.resources.set('voice/asr/tokens.txt', Buffer.from('tokens'));
    h.manifest([{ path: 'asr/encoder.onnx', bytes: bytes.length, sha256: digest(bytes) },
      {path:'asr/tokens.txt',bytes:6,sha256:digest(Buffer.from('tokens'))}]);
    h.partialWrite=7001;
    assert.equal(await h.voice.installModels(), '/private/voice');
    assert.equal(digest(h.files.get('/private/voice/asr/encoder.onnx')), digest(bytes));
    await h.voice.installModels();
    assert.equal(h.reads.filter(p => p.endsWith('encoder.onnx')).length, 1, 'valid installed model must be reused');
    h.files.get('/private/voice/asr/encoder.onnx')[65537] ^= 255;
    await h.voice.installModels();
    assert.equal(h.reads.filter(p => p.endsWith('encoder.onnx')).length, 2, 'same-size corruption must reinstall');
    assert.equal(digest(h.files.get('/private/voice/asr/encoder.onnx')), digest(bytes));
    assert.equal(h.handles.size, 0);
    h.manifest([{ path: '../escape.onnx', bytes: 1, sha256: 'bad' }]);
    await assert.rejects(() => h.voice.installModels(), /路径无效/);
    console.log('PASS real-SDK-style EEXIST directories, partial writes, large-file SHA256, reuse, corruption recovery, unsafe path');
  }
  {
    const h = harness(); const gate = deferred(); h.captureHook = () => gate.promise;
    const task = manual(h); await flush();
    assert.equal(h.calls.filter(x => x === 'createCapturer').length, 1);
    h.voice.stopListening(true);
    h.voice.startListening(); await flush();
    assert.equal(h.calls.filter(x => x === 'createCapturer').length, 1, 'cancelled creation must finish releasing before restart');
    gate.resolve(); await task;
    assert.equal(h.input.starts, 0); assert.equal(h.input.releases, 1);
    assert.equal(h.calls.includes('accept'), false); assert.equal(h.calls.includes('finish'), false);
    console.log('PASS cancelled delayed capturer is released once, blocks overlapping restart and executes no command');
  }
  {
    const h = harness(); const gate = deferred(); h.stopHook = () => gate.promise;
    h.voice.renderer = { state: 2, stop: () => gate.promise };
    const task = manual(h); await flush();
    h.voice.stopListening(true); gate.resolve(); await task;
    assert.equal(h.calls.includes('begin'), false, 'cancel during playback stop cannot begin recognition later');
    assert.equal(h.calls.includes('createCapturer'), false);
    console.log('PASS cancellation while stopping playback cannot start a stale recording');
  }
  {
    const h = harness(); const gate = deferred(); h.synthesizeHook = () => gate.promise;
    h.voice.setWakeEnabled(false);
    h.voice.onSnapshot({ announcementId: 1, announcement: '左前方有障碍', speechReady: true }); await flush();
    h.voice.pause();
    const wave = new ArrayBuffer(48); new DataView(wave).setUint32(24, 22050, true);
    gate.resolve({ error: '', audio: wave }); await flush();
    assert.equal(h.renderers.length, 0); assert.equal(h.voice.synthesizing, false);
    console.log('PASS page pause invalidates delayed synthesis before audio renderer creation');
  }
  {
    const h=harness();h.ready=false;h.manifest([]);
    await manual(h);
    assert(h.calls.indexOf('load')<h.calls.indexOf('begin'));assert.equal(h.input.starts,1);
    await manual(h);assert.equal(h.calls.filter(x=>x==='load').length,1);
    console.log('PASS first direct recording prepares automatically and subsequent use reuses the loaded runtime');
  }
  {
    const h=harness();h.ready=false;h.manifest([]);h.loadHook=()=>({error:'dlopen fixture failure'});
    await manual(h);assert.equal(h.input.starts,0);assert.match(h.voice.status,/dlopen fixture failure/);
    h.loadHook=null;await manual(h);assert.equal(h.input.starts,1);
    console.log('PASS preparation failure prevents recording, preserves root error and supports direct-button retry');
  }
  {
    const h=harness();h.ready=false;h.manifest([]);const gate=deferred();h.loadHook=()=>gate.promise;
    const task=manual(h);await flush();h.voice.pause();gate.resolve({error:''});await task;
    assert.equal(h.input.starts,0);assert.equal(h.calls.includes('begin'),false);
    console.log('PASS hiding page while preparing cannot start the microphone later');
  }
  {
    const h=harness();const gate=deferred();h.captureHook=()=>gate.promise;
    h.voice.setMicrophoneAuthorized(true);await flush();
    assert.deepEqual(h.beginModes,['wake']);h.voice.pause();gate.resolve();await h.voice.captureTask;
    assert.equal(h.input.starts,0);assert.equal(h.input.releases,1);
    console.log('PASS authorized foreground enters wake mode; page pause invalidates pending recorder creation');
  }
  {
    const h=harness();h.voice.resume();h.voice.startListening();await flush();
    assert.equal(h.calls.includes('createCapturer'),false);assert.equal(h.calls.includes('load'),false);
    h.voice.pause();
    console.log('PASS no microphone authorization means no recording or background initialization');
  }
  {
    const h=harness();const read=deferred(),restart=deferred();h.listening=true;h.readHook=()=>read.promise;
    h.synthesizeHook=()=>{const wave=new ArrayBuffer(48);new DataView(wave).setUint32(24,22050,true);return {error:'',audio:wave};};
    h.voice.setMicrophoneAuthorized(true);await flush();assert.equal(h.input.starts,1);
    h.voice.onSnapshot({announcementId:1,announcement:'左前方有障碍',speechReady:true,waitingForWake:true});
    assert.equal(h.calls.includes('synthesize'),false,'playback must wait for the microphone owner to release');
    h.captureHook=()=>restart.promise;read.resolve();
    for(let i=0;i<100;i++)await Promise.resolve();
    assert.equal(h.input.releases,1);assert.equal(h.renderers.length,1);assert.equal(h.renderers[0].releases,1);
    assert.deepEqual(h.beginModes,['wake','wake']);
    h.voice.pause();restart.resolve();await h.voice.captureTask;
    console.log('PASS passive wake monitoring drains before speech output and rearms only after renderer release');
  }
  console.log('VOICE CONTROLLER HOST PASSED (mock SDK, not a real-device test)');
}
main().catch(e => { console.error(e); process.exitCode = 1; });
