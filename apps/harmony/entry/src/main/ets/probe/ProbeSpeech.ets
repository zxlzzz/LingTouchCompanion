/**
 * 平板一次测全：系统语音播报和语音识别（Core Speech Kit）。参数照 9/29 比赛版 voice/SpeechOutput.ets、SpeechInput.ets。
 */
import { speechRecognizer, textToSpeech } from '@kit.CoreSpeechKit';
import { errText, ProbeLog, sleepMs } from './ProbeLog';

let ttsEngine: textToSpeech.TextToSpeechEngine | undefined = undefined;
let ttsSeq: number = 0;

async function ensureTts(log: ProbeLog): Promise<textToSpeech.TextToSpeechEngine | undefined> {
  if (ttsEngine !== undefined) {
    return ttsEngine;
  }
  const extra: Record<string, Object> = { 'style': 'interaction-broadcast', 'locate': 'CN', 'name': 'lingtouch' };
  const params: textToSpeech.CreateEngineParams = { language: 'zh-CN', person: 0, online: 1, extraParams: extra };
  const t = Date.now();
  try {
    ttsEngine = await textToSpeech.createEngine(params);
    log.add(`播报引擎：建好了，${Date.now() - t} ms`);
  } catch (e) {
    log.add(`播报引擎建不起来：${errText(e as Object)}`);
    return undefined;
  }
  return ttsEngine;
}

/** 说一句。返回 Promise，在播完、被停或出错时结束。 */
export async function speakOnce(log: ProbeLog, text: string, quiet: boolean): Promise<void> {
  const engine = await ensureTts(log);
  if (engine === undefined) {
    return;
  }
  ttsSeq++;
  const id = `probe${Date.now()}_${ttsSeq}`;
  const t = Date.now();
  return new Promise<void>((resolve) => {
    let done = false;
    const finish = (why: string) => {
      if (done) {
        return;
      }
      done = true;
      if (!quiet) {
        log.add(`播报「${text}」：${why}，${Date.now() - t} ms`);
      }
      resolve();
    };
    const listener: textToSpeech.SpeakListener = {
      onStart: (_id: string, _r: textToSpeech.StartResponse) => {
        if (!quiet) {
          log.add(`播报开始出声，距调用 ${Date.now() - t} ms`);
        }
      },
      onComplete: (_id: string, r: textToSpeech.CompleteResponse) => {
        if (r.type === 1) {
          finish('播完');
        }
      },
      onStop: (_id: string, _r: textToSpeech.StopResponse) => finish('被停止'),
      onData: (_id: string, _a: ArrayBuffer, _r: textToSpeech.SynthesisResponse) => {
      },
      onError: (_id: string, code: number, msg: string) => finish(`出错 ${code} ${msg}`)
    };
    engine.setListener(listener);
    const extra: Record<string, Object> = {
      'queueMode': 0,
      'speed': 1,
      'volume': 2,
      'pitch': 1,
      'languageContext': 'zh-CN',
      'audioType': 'pcm',
      'soundChannel': 3,
      'playType': 1
    };
    const sp: textToSpeech.SpeakParams = { requestId: id, extraParams: extra };
    try {
      engine.speak(text, sp);
    } catch (e) {
      finish(`speak 抛错 ${errText(e as Object)}`);
    }
    setTimeout((): void => finish('20 秒没等到结束回调'), 20000);
  });
}

export async function probeTts(log: ProbeLog): Promise<void> {
  await speakOnce(log, '灵触测试。杯子在右前方，约一米五。', false);
  const engine = ttsEngine;
  if (engine === undefined) {
    return;
  }
  try {
    const q: textToSpeech.VoiceQuery = { requestId: `voices${Date.now()}`, online: 1 };
    const voices = await engine.listVoices(q);
    const names: string[] = [];
    for (const v of voices) {
      names.push(JSON.stringify(v));
    }
    log.add(`可用音色 ${voices.length} 个：${names.join('，')}`);
  } catch (e) {
    log.add(`列音色失败：${errText(e as Object)}`);
  }
}

/**
 * 听一次。mode：'short' 说完一句自动结束；'long' 连续听。listenMs 到了就主动结束。
 * 返回最后识别到的文字。
 */
export async function listenOnce(log: ProbeLog, mode: string, listenMs: number): Promise<string> {
  const extra: Record<string, Object> = { 'locate': 'CN', 'recognizerMode': mode };
  const params: speechRecognizer.CreateEngineParams = { language: 'zh-CN', online: 1, extraParams: extra };
  let engine: speechRecognizer.SpeechRecognitionEngine;
  const t0 = Date.now();
  try {
    engine = await speechRecognizer.createEngine(params);
    log.add(`识别引擎（${mode}）：建好了，${Date.now() - t0} ms`);
  } catch (e) {
    log.add(`识别引擎（${mode}）建不起来：${errText(e as Object)}`);
    return '';
  }
  const id = `asr${Date.now()}`;
  const t = Date.now();
  let last = '';
  const text = await new Promise<string>((resolve) => {
    let done = false;
    const finish = (why: string) => {
      if (done) {
        return;
      }
      done = true;
      log.add(`识别（${mode}）结束：${why}，${Date.now() - t} ms，最后文字「${last}」`);
      resolve(last);
    };
    const listener: speechRecognizer.RecognitionListener = {
      onStart: (_id: string, msg: string) => {
        log.add(`识别开始收音：${msg}`);
      },
      onEvent: (_id: string, code: number, msg: string) => {
        log.add(`识别事件 ${code} ${msg}`);
      },
      onResult: (_id: string, result: speechRecognizer.SpeechRecognitionResult) => {
        if (result.result !== last) {
          last = result.result;
          log.add(`识别到「${last}」${result.isFinal ? '（一句完）' : ''}${result.isLast ? '（全部完）' : ''}，${Date.now() - t} ms`);
        }
        if (result.isLast) {
          finish('引擎说结束');
        }
      },
      onComplete: (_id: string, msg: string) => finish(`完成 ${msg}`),
      onError: (_id: string, code: number, msg: string) => finish(`出错 ${code} ${msg}`)
    };
    engine.setListener(listener);
    const audio: speechRecognizer.AudioInfo = { audioType: 'pcm', sampleRate: 16000, soundChannel: 1, sampleBit: 16 };
    const startExtra: Record<string, Object> = {
      'recognitionMode': 0,
      'vadBegin': 5000,
      'vadEnd': 1200,
      'maxAudioDuration': mode === 'long' ? 60000 : 20000
    };
    try {
      const sp: speechRecognizer.StartParams = { sessionId: id, audioInfo: audio, extraParams: startExtra };
      engine.startListening(sp);
    } catch (e) {
      finish(`startListening 抛错 ${errText(e as Object)}`);
    }
    setTimeout(() => {
      if (!done) {
        try {
          engine.finish(id);
        } catch (e) {
        }
        setTimeout((): void => finish('到时间主动结束'), 1500);
      }
    }, listenMs);
  });
  try {
    engine.shutdown();
  } catch (e) {
  }
  return text;
}

/** 边播边听：看识别会不会把平板自己播的话听进去（决定能不能"直接开口说"） */
export async function probeTalkOver(log: ProbeLog): Promise<void> {
  log.add('边播边听：这段你别说话，只看平板自己播的话会不会被识别进去');
  const listening = listenOnce(log, 'long', 9000);
  await sleepMs(800);
  await speakOnce(log, '现在是边播边听测试。前方两米有障碍，请向左绕行。', false);
  await listening;
}
