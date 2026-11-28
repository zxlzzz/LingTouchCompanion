// Run the production ArkTS controller with independently delayed SDK operations.
// Virtual 200 ms ticks exercise long-run resource bounds, not real-device timing.
// node apps/harmony/tools/preview_host_test.js <repo root>
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const { stripTypeScriptTypes } = require('node:module');
const root = process.argv[2] || '.';
let source = fs.readFileSync(root + '/apps/harmony/entry/src/main/ets/camera/CameraPreview.ets', 'utf8');
source += '\n' + fs.readFileSync(root + '/apps/harmony/entry/src/main/ets/camera/PreviewSurface.ets', 'utf8');
source = source.replace(/^import .*;\r?$/gm, '').replace(/^export /gm, '') +
  '\nglobalThis.CameraPreview = CameraPreview; globalThis.PreviewSurface = PreviewSurface; globalThis.PreviewTile = PreviewTile; globalThis.inspectDepthPixels = inspectDepthPixels;';
source = stripTypeScriptTypes(source);
const flush = async () => { for (let i = 0; i < 12; i++) await Promise.resolve(); };
function deferred() { let resolve; const promise = new Promise(r => { resolve = r; }); return { promise, resolve }; }
function harness() {
  const h = { now: 1000, id: 1, state: { receiving: true, previewEpoch: 1 },
    maps: [], sources: [], updates: [], requests: [], colorJobs: 0, depthJobs: 0,
    colorHook: null, depthHook: null, sourceReleaseHook: null, mapReleaseHook: null,
    rejectColor: false, rejectDepth: false, live: 0, maxLive: 0, loadedCallbacks: true,
    sampleDepth: false, corruptDepth: false, corruptTransit: false, pixelReadHook: null, pixelReads: 0, logs: [] };
  function pixelMap(lane, id, pixels) {
    h.live++; h.maxLive = Math.max(h.maxLive, h.live);
    const map = { lane, id, releases: 0, released: false, release: async () => {
      map.releases++;
      if (h.mapReleaseHook) await h.mapReleaseHook(map);
      map.released = true; h.live--;
    } };
    map.getImageInfo=async()=>({size:{width:2,height:2},pixelFormat:3});
    map.getBytesNumberPerRow=()=>8;map.getPixelBytesNumber=()=>16;
    map.readPixelsToBuffer=async buffer=>{h.pixelReads++;if(h.pixelReadHook)await h.pixelReadHook();
      new Uint8Array(buffer).set(new Uint8Array(pixels));if(h.corruptDepth)new Uint8Array(buffer).fill(0);};
    h.maps.push(map); return map;
  }
  const core = {
    cameraStatus: () => ({ ...h.state }),
    cameraPreview: (after, channels = 3) => {
      h.requests.push(channels);
      const depthRgba=new Uint8Array(channels & 2 ? [32,32,32,255,128,128,128,255,255,255,255,255,0,0,0,255] : []);
      if(h.corruptTransit)depthRgba.fill(0);
      return h.id > after ? { epoch: h.state.previewEpoch, frameId: h.id,
        captureAgeMs: 25, workerSentAtMs: h.now,
        colorJpeg: new ArrayBuffer(channels & 1 ? 4 : 0),
        depthRgba: depthRgba.buffer, depthWidth: 2, depthHeight: 2,
        depthDiagnostics: h.sampleDepth && channels & 2 ? {pixels:4,zeroPixels:1,belowPreviewPixels:0,
          inPreviewPixels:3,abovePreviewPixels:0,minNonZeroMm:100,maxMm:5000,samplesMm:[5000,100],
          previewPixels:4,previewNonBlackPixels:3,previewMinGray:0,previewMaxGray:255,previewGrayHash:1121136098} : undefined } : undefined;
    }
  };
  const image = {
    PixelMapFormat: { RGBA_8888: 3 }, AlphaType: { OPAQUE: 1 },
    createImageSource: () => {
      const id = h.id;
      const s = { releases: 0, createPixelMap: async () => {
        h.colorJobs++;
        if (h.colorHook) await h.colorHook();
        if (h.rejectColor) throw new Error('bad JPEG');
        return pixelMap('color', id);
      }, release: async () => { s.releases++; if (h.sourceReleaseHook) await h.sourceReleaseHook(); } };
      h.sources.push(s); return s;
    },
    createPixelMap: async buffer => {
      const id = h.id; h.depthJobs++;
      if (h.depthHook) await h.depthHook();
      if (h.rejectDepth) throw new Error('bad RGBA');
      return pixelMap('depth', id, buffer);
    }
  };
  const context = { core, image, Date: { now: () => h.now },
    console:{info:line=>h.logs.push(line),warn:line=>h.logs.push(line)} };
  vm.runInNewContext(source, context);
  h.views = {}; h.commits = [];
  h.preview = new context.CameraPreview((images, message) => {
    h.updates.push({ images, message });
    if (!images) { h.surfaces.color.clear(); h.surfaces.depth.clear(); return; }
    for (const name of ['color','depth']) if (images[name])
      h.surfaces[name].offer(new context.PreviewTile(images[name+'Token'], images[name]));
  }, core);
  h.surfaces = Object.fromEntries(['color','depth'].map(name => [name,new context.PreviewSurface(view => {
    h.views[name] = view;
    h.commits.push(() => h.surfaces[name].committed(view.revision));
  }, token => h.preview.attached(token), token => h.preview.detached(token),
    token => h.preview[name+'Displayed'](token), (token,message) => h.preview[name+'Rejected'](token,message),
    revision => h.commits.push(() => h.surfaces[name].committed(revision)))]));
  h.last = () => h.updates.at(-1);
  h.inspectDepthPixels=context.inspectDepthPixels;
  h.render = () => {
    let count = 0;
    while (h.commits.length) {
      assert(count++ < 50);
      // Real Image callbacks are a distinct source of evidence, not something
      // production code can infer from an idle UI frame.
      if (h.loadedCallbacks) h.loadImages();
      h.commits.shift()();
    }
  };
  h.loadImages = () => {
    for (const name of ['color','depth']) {
      const surface=h.surfaces[name];
      if (surface.phase !== 'load') continue;
      const token=surface.slots[surface.back].token;
      surface.loaded(surface.back,token,1,2,2,2,2);
    }
  };
  h.visible = name => {
    const view=h.views[name];
    return !view || view.front<0 ? undefined : (view.front===0?view.first.map:view.second.map);
  };
  h.tick = async (render = true) => {
    h.now += 200; h.id++;
    await h.preview.update();
    await flush();
    if (render) h.render();
    await flush();
  };
  h.finish = async () => {
    h.preview.stop(); await flush();
    h.render(); await flush();
    assert(h.maps.every(m => m.releases === 1 && m.released), 'every PixelMap must be released exactly once');
    assert(h.sources.every(s => s.releases === 1), 'every ImageSource must be released once');
    assert.equal(h.live, 0);
  };
  return h;
}
(async () => {
  {
    const h=harness();h.preview.start();h.sampleDepth=true;await h.tick();
    assert.equal(h.pixelReads,1);assert.match(h.logs[0],/"matches":true/);
    assert.match(h.preview.diagnostics(),/零值 25.0%.*显示范围内 75.0%.*像素一致/);
    h.corruptDepth=true;await h.tick();
    assert.match(h.logs.at(-1),/"matches":false/,'real black PixelMap must not pass based on Image load success');
    assert.equal(JSON.parse(h.preview.metrics()).depthPixelCheck,'像素不一致');
    assert.equal(h.visible('depth').id,h.id,'diagnostics must not discard otherwise loadable maps');
    h.corruptDepth=false;h.corruptTransit=true;await h.tick();
    assert.match(h.logs.at(-1),/"sourceMatchesNative":false/);
    assert.equal(JSON.parse(h.preview.metrics()).depthPixelCheck,'传入缓冲不一致');
    h.corruptTransit=false;h.pixelReadHook=()=>{throw new Error('pixel read failed');};await h.tick();
    assert.match(h.logs.at(-1),/pixel read failed/);assert.equal(h.visible('depth').id,h.id);
    const padded=new Uint8Array([32,32,32,255,128,128,128,255,99,99,99,99,255,255,255,255,0,0,0,255]);
    const summary=h.inspectDepthPixels(padded.buffer,2,2,12);
    assert.equal(summary.grayHash,1121136098);assert.equal(summary.pixels,4);
    assert.throws(()=>h.inspectDepthPixels(new ArrayBuffer(4),2,2,8),/尺寸异常/);
    await h.finish();
  }
  {
    const h=harness(),gate=deferred();h.preview.start();h.sampleDepth=true;h.pixelReadHook=()=>gate.promise;
    await h.tick();h.sampleDepth=false;h.pixelReadHook=null;
    for(let i=0;i<20;i++)await h.tick();
    assert.equal(h.visible('depth').id,h.id,'a stuck diagnostic read cannot block the replacement depth lane');
    gate.resolve();await flush();h.render();await flush();
    assert.equal(h.logs.length,0,'quarantined read must not overwrite the current lane diagnostics');
    await h.finish();
  }
  {
    const h=harness(),gate=deferred();h.preview.start();h.sampleDepth=true;h.pixelReadHook=()=>gate.promise;
    await h.tick();assert(h.last().images.color);assert.equal(h.last().images.depth,undefined);
    h.state={receiving:false,previewEpoch:2};await h.preview.update();h.render();
    gate.resolve();await flush();h.render();await flush();
    assert.equal(h.visible('depth'),undefined,'late diagnostic read cannot revive an unplugged image');
    assert.equal(h.logs.length,0,'late pixel read must not report a newer session');
    await h.finish();
  }
  // Positive UI-frame callbacks alone used to report successful presentation
  // while the real tablet was black. Require the independent Image event.
  {
    const h=harness();h.preview.start();h.loadedCallbacks=false;
    await h.tick();
    assert.equal(h.visible('color'),undefined);
    assert.equal(JSON.parse(h.preview.metrics()).colorPresented,0);
    const surface=h.surfaces.color,slot=surface.back,token=surface.slots[slot].token;
    assert.equal(surface.loaded(slot,token,0,2,2,2,2),false,'data loaded is not decoded success');
    assert.equal(surface.loaded(slot,token,1,0,0,2,2),false,'zero source size cannot acknowledge an image');
    assert.equal(surface.loaded(slot,token,1,NaN,2,2,2),false);
    assert.equal(surface.loaded(1-slot,token,1,2,2,2,2),false);
    assert.equal(surface.loaded(slot,token+100,1,2,2,2,2),false);
    h.render();assert.equal(h.visible('color'),undefined);
    assert.equal(surface.loaded(slot,token,1,2,2,0,0),true,'decoded source may precede layout, but still needs a UI commit');
    assert.equal(h.visible('color'),undefined,'Image callback must defer observable updates until a UI frame');
    h.render();await flush();assert.equal(h.visible('color').id,h.id);
    assert.equal(surface.loaded(slot,token,1,2,2,2,2),false,'duplicate success cannot increment counters');
    assert.equal(JSON.parse(h.preview.metrics()).colorPresented,1);
    await h.finish();
  }
  // A rejected back image must be unbound before release while the successful
  // front remains visible; the next good frame can then recover that channel.
  {
    const h=harness();h.preview.start();await h.tick();const front=h.visible('color');
    h.loadedCallbacks=false;await h.tick(false);
    const surface=h.surfaces.color,slot=surface.back,token=surface.slots[slot].token;
    const failed=h.last().images.color;
    assert(surface.failed(slot,token,'simulated Image binding failure'));
    assert.equal(surface.loaded(slot,token,1,2,2,2,2),false,'late success cannot revive a failed source');
    surface.committed(h.views.color.revision);
    assert.equal(failed.releases,0,'failed source clear has not committed');
    assert.equal(h.visible('color'),front);
    h.render();await flush();
    assert.equal(failed.releases,1);assert.equal(front.releases,0);
    assert.match(h.last().message,/图像控件加载失败/);
    assert.equal(JSON.parse(h.preview.metrics()).colorImageErrors,1);
    h.loadedCallbacks=true;h.loadImages();h.render();await flush();await h.tick();
    assert.equal(h.visible('color').id,h.id);assert.equal(front.releases,1);
    assert.equal(surface.failed(slot,token,'late old error'),false);
    await h.finish();
  }
  {
    const h=harness();h.preview.start();h.loadedCallbacks=false;await h.tick();
    const surface=h.surfaces.color,oldSlot=surface.back,oldToken=surface.slots[oldSlot].token;
    h.state={receiving:false,previewEpoch:2};await h.preview.update();await flush();
    h.state={receiving:true,previewEpoch:3};h.id++;await h.preview.update();await flush();
    assert.equal(surface.loaded(oldSlot,oldToken,1,2,2,2,2),false,'late Image completion cannot cross sessions');
    assert.equal(surface.failed(oldSlot,oldToken,'old error'),false);
    h.loadedCallbacks=true;h.render();await flush();assert.equal(h.visible('color').id,h.id);
    await h.finish();
  }
  // Check every stage, not just the settled state: keep the old source visible,
  // then commit the new front, then unbind the old source, then release it.
  {
    const h=harness();h.preview.start();await h.tick();const old=h.visible('color');
    const stale=h.views.color.revision;
    await h.tick(false);const load=h.views.color;
    h.surfaces.color.committed(stale);assert.equal(h.visible('color'),old);
    h.surfaces.color.committed(load.revision);
    assert.equal(h.visible('color'),old,'UI commit alone cannot promote an unloaded image');
    h.surfaces.color.loaded(h.surfaces.color.back,h.surfaces.color.slots[h.surfaces.color.back].token,1,2,2,2,2);
    h.surfaces.color.committed(load.revision);const swap=h.views.color;
    assert.equal(h.visible('color').id,h.id);assert.equal(old.releases,0);
    h.surfaces.color.committed(load.revision);assert.equal(old.releases,0,'duplicate old revision must be ignored');
    h.surfaces.color.committed(swap.revision);const clear=h.views.color;
    assert.equal(old.releases,0,'empty old source has not committed yet');
    h.surfaces.color.committed(clear.revision);await flush();assert.equal(old.releases,1);
    const metrics=JSON.parse(h.preview.metrics());
    assert.equal(metrics.colorPresentedFrame,h.id);assert.equal(metrics.colorUiAgeMs,25);
    h.render();await h.finish();
  }
  {
    const h=harness();h.preview.start();await h.tick();await h.tick(false);
    const stale=h.views.color.revision;
    h.state={receiving:false,previewEpoch:2};await h.preview.update();await flush();
    h.state={receiving:true,previewEpoch:3};h.id++;await h.preview.update();await flush();
    h.surfaces.color.committed(stale);h.render();await flush();
    assert.equal(h.visible('color').id,h.id,'a new session may queue behind a real unbind acknowledgement');
    await h.finish();
  }
  {
    const h = harness(); h.preview.start(); await h.tick();
    const old = h.last().images;
    await h.tick(false);
    const current = h.last().images;
    h.preview.colorDisplayed(old.colorToken); await flush();
    assert.equal(old.color.releases, 0, 'stale renderer token cannot acknowledge a newer source');
    assert.equal(h.visible('color'),old.color,'keep front image while replacement is staged');
    h.render(); await flush();
    assert.equal(old.color.releases, 1);
    const bound = current.color;
    h.preview.stop();
    assert.equal(bound.releases, 0, 'clearing state must wait until the UI unbinds its current source');
    await flush(); assert.equal(bound.releases,0,'a Promise tick is not a UI commit');
    h.render(); await flush(); assert.equal(bound.releases, 1);
    await h.finish();
  }
  {
    const h = harness();
    await h.preview.update(); assert.equal(h.colorJobs, 0);
    h.preview.start(); await h.preview.update(); await flush(); h.render(); await flush();
    const first = h.last().images;
    await h.preview.update(); assert.equal(h.colorJobs, 1, 'deduplicate each capture group');
    await h.tick(false);
    assert.equal(first.color.releases, 0, 'keep previous images until the renderer consumes replacements');
    h.render(); await flush(); assert.equal(first.color.releases, 1);
    await h.finish();
  }
  // A never-resolving color decoder used to hold the shared busy flag and
  // prevent depth creation. Depth must continue with no additional color jobs.
  for (const blocked of ['color', 'depth']) {
    const h = harness(), gate = deferred(); h.preview.start();
    h[blocked + 'Hook'] = () => gate.promise;
    const work = h.preview.update(); await flush(); h.render(); await flush();
    const other = blocked === 'color' ? 'depth' : 'color';
    assert.equal(h.last().images[other].id, 1);
    for (let i = 0; i < 40; i++) {
      await h.tick();
      assert.equal(h.last().images[other].id, h.id, 'one stalled lane must not stop the other');
    }
    assert.equal(h[blocked + 'Jobs'], 2, 'one quarantined job and one replacement, never a third stuck job');
    assert(h.updates.some(u => /超时/.test(u.message)));
    assert.equal(h.requests.at(-1), blocked === 'color' ? 2 : 1, 'do not copy the blocked lane data');
    h[blocked + 'Hook'] = null; gate.resolve(); await work; await flush();
    assert(h.maps.filter(m => m.lane === blocked).every(m => m.released), 'discard late timed-out results');
    await h.tick(); assert.equal(h.last().images[blocked].id, h.id, 'resume after the real SDK job finishes');
    await h.finish();
  }
  {
    const h = harness(), gate = deferred(); h.preview.start();
    h.sourceReleaseHook = () => gate.promise;
    const work = h.preview.update(); await flush(); h.render(); await flush();
    assert(h.last().images.color, 'present a decoded map before waiting for source cleanup');
    for (let i = 0; i < 40; i++) await h.tick();
    assert.equal(h.colorJobs, 2); assert.equal(h.last().images.depth.id, h.id);
    assert(h.updates.some(u => /隔离旧任务/.test(u.message)));
    h.sourceReleaseHook = null; gate.resolve(); await work; await flush();
    await h.tick(); await h.finish();
  }
  {
    const h = harness(), gate = deferred(); h.preview.start();
    h.colorHook = h.depthHook = () => gate.promise;
    const old = h.preview.update(); await flush();
    h.state = { receiving: false, previewEpoch: 2 }; await h.preview.update();
    assert.equal(h.last().images, undefined);
    h.state = { receiving: true, previewEpoch: 3 }; await h.preview.update();
    gate.resolve(); await old; await flush();
    assert.equal(h.last().images, undefined, 'reconnect cannot revive old decoded maps');
    h.colorHook = h.depthHook = null; await h.tick();
    h.colorHook = () => (h.hideGate = deferred()).promise;
    h.id++; const hideWork = h.preview.update(); await flush();
    h.preview.stop(); h.hideGate.resolve(); await hideWork; await flush();
    assert.equal(h.last().images, undefined, 'late decode cannot revive a hidden page');
    h.colorHook = null; h.preview.start(); await h.tick(); await h.finish();
  }
  {
    const h = harness(); h.preview.start(); h.rejectColor = true;
    await h.tick(); assert(h.last().images.depth); assert.equal(h.last().images.color, undefined);
    assert.match(h.last().message, /彩色预览解码失败/);
    h.rejectColor = false; h.rejectDepth = true; await h.tick();
    assert(h.last().images.color); assert.match(h.last().message, /深度预览生成失败/);
    await h.finish();
  }
  // 30 virtual minutes at five updates per second with renderer completions.
  {
    const h = harness(); h.preview.start();
    for (let i = 0; i < 9000; i++) await h.tick();
    assert.equal(h.colorJobs, 9000); assert.equal(h.depthJobs, 9000);
    assert(h.maxLive <= 4, 'long runs must not retain a growing list of PixelMaps');
    await h.finish();
  }
  // Missing real UI commits preserve the front image and bound resources;
  // a timeout cannot free a still-bound map or blink by clearing the source.
  {
    const h = harness(); h.preview.start();
    await h.tick(); const front=h.visible('color');
    for (let i = 0; i < 400; i++) await h.tick(false);
    assert(h.maxLive <= 4); assert(h.colorJobs <= 2, 'do not allocate replacements behind unacknowledged UI work');
    assert.equal(h.visible('color'),front); assert.equal(front.releases,0);
    assert.match(h.preview.diagnostics(), /显示等待 [1-9]/);
    h.render(); await flush(); await h.tick(); assert.equal(h.visible('color').id,h.id);
    await h.finish();
  }
  // Even a stuck PixelMap.release must not cause unlimited native allocation.
  {
    const h = harness(), gate = deferred(); h.preview.start();
    h.mapReleaseHook = m => m.lane === 'color' ? gate.promise : Promise.resolve();
    for (let i = 0; i < 100; i++) await h.tick();
    assert(h.colorJobs <= 6); assert.equal(h.last().images.depth.id, h.id);
    assert(h.maxLive <= 8); assert.match(h.last().message, /释放较慢/);
    h.mapReleaseHook = null; gate.resolve(); await flush();
    await h.tick(); await h.finish();
  }
  // One permanently stuck decoder must not freeze that channel forever.
  {
    const h = harness(), gate = deferred(); h.preview.start();
    h.colorHook = () => gate.promise;
    await h.tick(); h.colorHook = null;
    for (let i = 0; i < 100; i++) await h.tick();
    assert.equal(h.last().images.color.id, h.id);
    assert.equal(h.last().images.depth.id, h.id);
    assert.match(h.preview.diagnostics(), /预览重建 1\/0/);
    h.state.previewEpoch++; await h.tick();
    gate.resolve(); await flush(); await h.tick(); await h.finish();
  }
  console.log('PREVIEW HOST TEST PASSED: independent Image-ready gate, load errors keep front, late callback rejection, fixed double buffers, independent SDK stalls, 9000-frame virtual run');
})().catch(error => { console.error(error); process.exitCode = 1; });
