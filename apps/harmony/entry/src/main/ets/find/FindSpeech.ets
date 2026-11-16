import { speechRecognizer, textToSpeech } from '@kit.CoreSpeechKit';

export class FindSpeech {
  private tts: textToSpeech.TextToSpeechEngine | undefined = undefined;
  private asr: speechRecognizer.SpeechRecognitionEngine | undefined = undefined;
  private finishListen: ((text: string, error?: Error) => void) | undefined = undefined;
  private session: string = '';
  private timer: number = -1;
  private closed: boolean = false;
  private speechId: string = '';
  private speechSequence: number = 0;
  private listenGeneration: number = 0;
  private speechTimer: number = -1;
  onError: (text: string) => void = (_text: string) => {};
  onIdle: () => void = () => {};

  get canListen(): boolean { return this.asr !== undefined && !this.closed; }
  get canSpeak(): boolean { return this.tts !== undefined && !this.closed; }
  get speaking(): boolean { return this.speechId.length > 0; }

  async init(allowMicrophone: boolean = true): Promise<void> {
    this.closed = false;
    await Promise.all([this.initTts(), this.initAsr(allowMicrophone)]);
  }

  private async initTts(): Promise<void> {
    // SDK: online=1 means offline, for both ASR and TTS.
    const ttsParams: textToSpeech.CreateEngineParams = {
      language: 'zh-CN', person: 0, online: 1,
      extraParams: { 'style': 'interaction-broadcast', 'locate': 'CN', 'name': 'lingtouch' }
    };
    let tts: textToSpeech.TextToSpeechEngine;
    try { tts = await textToSpeech.createEngine(ttsParams); }
    catch (e) { console.warn(`find TTS init: ${(e as Error).message}`); return; }
    if (this.closed) { tts.shutdown(); return; }
    this.tts = tts;
    tts.setListener({
      onStart: (_id: string, _r: textToSpeech.StartResponse) => {},
      onComplete: (id: string, r: textToSpeech.CompleteResponse) => {
        if (r.type === 1) { this.finishSpeech(id); }
      },
      onStop: (id: string, _r: textToSpeech.StopResponse) => { this.finishSpeech(id); },
      onData: (_id: string, _a: ArrayBuffer, _r: textToSpeech.SynthesisResponse) => {},
      onError: (id: string, _code: number, _msg: string) => {
        if (id === this.speechId) { this.onError('语音播报暂不可用'); this.finishSpeech(id); }
      }
    });
  }

  private async initAsr(allowMicrophone: boolean): Promise<void> {
    if (!allowMicrophone) { return; }
    const asrParams: speechRecognizer.CreateEngineParams = {
      language: 'zh-CN', online: 1, extraParams: { 'locate': 'CN', 'recognizerMode': 'short' }
    };
    let asr: speechRecognizer.SpeechRecognitionEngine;
    try { asr = await speechRecognizer.createEngine(asrParams); }
    catch (e) { console.warn(`find ASR init: ${(e as Error).message}`); return; }
    if (this.closed) { asr.shutdown(); return; }
    this.asr = asr;
  }

  say(text: string): boolean {
    if (this.closed || this.session.length > 0 || this.speaking) { return false; }
    const tts = this.tts;
    if (tts === undefined) { return false; }
    this.speechId = `find${++this.speechSequence}`;
    this.speechTimer = setTimeout(() => {
      this.stop();
      this.onError('语音播报超时');
      this.onIdle();
    }, 12000);
    const p: textToSpeech.SpeakParams = { requestId: this.speechId,
      extraParams: { 'queueMode': 0, 'speed': 1, 'volume': 2, 'pitch': 1,
        'languageContext': 'zh-CN', 'audioType': 'pcm', 'soundChannel': 3, 'playType': 1 } };
    try { tts.speak(text, p); return true; }
    catch (e) { this.stop(); this.onError('语音播报暂不可用'); return false; }
  }

  async listen(onStart: () => void): Promise<string> {
    const asr = this.asr;
    if (asr === undefined || this.closed) { throw new Error('语音识别尚未就绪'); }
    if (this.session.length > 0 || this.speaking) { throw new Error('请稍后再点说话'); }
    const generation = ++this.listenGeneration;
    // Let the speaker settle after playback before opening the microphone.
    await new Promise<void>((resolve) => { setTimeout(resolve, 180); });
    if (this.closed || generation !== this.listenGeneration) { return ''; }
    this.session = `findAsr${generation}`;
    const sessionId = this.session;
    return new Promise<string>((resolve, reject) => {
      let done = false;
      let started = false;
      const finish = (text: string, error?: Error): void => {
        if (done) { return; } done = true;
        if (this.timer >= 0) { clearTimeout(this.timer); this.timer = -1; }
        this.session = ''; this.finishListen = undefined;
        try { asr.cancel(sessionId); } catch (e) {}
        if (error !== undefined) { reject(error); } else { resolve(text); }
      };
      this.finishListen = finish;
      const startError = '听写启动失败，可以重试或直接选物品';
      const unclear = '没有听清，可以重试或直接选物品';
      try {
        asr.setListener({
          onStart: (id: string, _msg: string) => {
            if (id !== sessionId || done || started) { return; }
            started = true;
            clearTimeout(this.timer);
            this.timer = setTimeout(() => finish('', new Error('听写超时，可以重试或直接选物品')), 8500);
            onStart();
          },
          onEvent: (_id: string, _code: number, _msg: string) => {},
          onResult: (id: string, r: speechRecognizer.SpeechRecognitionResult) => {
            if (id === sessionId && !done && started && r.isLast) { finish(r.result.trim()); }
          },
          onComplete: (id: string, _msg: string) => {
            if (id === sessionId) { finish('', started ? undefined : new Error(startError)); }
          },
          onError: (id: string, _code: number, _msg: string) => {
            if (id === sessionId) { finish('', new Error(started ? unclear : startError)); }
          }
        });
        const p: speechRecognizer.StartParams = { sessionId,
          audioInfo: { audioType: 'pcm', sampleRate: 16000, soundChannel: 1, sampleBit: 16 },
          extraParams: { 'recognitionMode': 0, 'vadBegin': 5000, 'vadEnd': 1200, 'maxAudioDuration': 8000 } };
        this.timer = setTimeout(() => finish('', new Error(startError)), 3000);
        asr.startListening(p);
      } catch (e) { finish('', new Error(startError)); }
    });
  }

  cancelListen(): void { this.listenGeneration++; this.finishListen?.(''); }

  private finishSpeech(id: string): void {
    if (id !== this.speechId || !this.speaking) { return; }
    this.clearSpeech();
    this.onIdle();
  }

  private clearSpeech(): void {
    this.speechId = '';
    if (this.speechTimer >= 0) { clearTimeout(this.speechTimer); this.speechTimer = -1; }
  }

  stop(): void {
    if (!this.speaking) { return; }
    this.clearSpeech();
    try { this.tts?.stop(); } catch (e) {}
  }

  close(): void {
    this.closed = true;
    this.cancelListen();
    this.stop();
    try { this.tts?.shutdown(); } catch (e) {}
    try { this.asr?.shutdown(); } catch (e) {}
    this.tts = undefined; this.asr = undefined;
  }
}
