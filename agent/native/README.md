# 离线 Agent、语音与 Session 接入

当前链路：中文本地语音识别/合成（sherpa-onnx 2.0.3 C API）→ 句式 Agent → 共用 Session → 新板触点与播报。不依赖后端、联网解析或语言模型。

| 位置 | 内容 |
|---|---|
| src/agent.cpp | make_agent()；九类用户意图、目标提取、否定/改口/复句、拒识 |
| src/speech.cpp | 本地 ASR/TTS、16 kHz PCM、最终识别与 WAV 合成 |
| src/wake.cpp | “灵触随行”完整前缀门控与局部同音转写容错 |
| include/lingtouch/agent/interaction.h | 两端共用门面，实现在仓库根 core/src/interaction.cpp |
| 仓库根 core/include/lingtouch/session.h | Session 接口、消费者结果结构和待定规则 |
| 仓库根 core/src/session.cpp | 模式、画面、预警覆盖/恢复、实际感知描述、播报节流、迟到结果隔离 |
| tools/prepare_speech.py | 明确执行的固定版本资源准备与 SHA256 校验 |

## 准备资源

在仓库根执行（Python ≥ 3.12，仅标准库）：

```powershell
python agent/native/tools/prepare_speech.py --platform android
python agent/native/tools/prepare_speech.py --platform harmony
# Windows 主机音频文件验证时：
python agent/native/tools/prepare_speech.py --platform windows
```

只有准备步骤访问网络，App 运行期只读本地文件。归档保存在本机忽略的 .deps/，模型/运行库放进两个 App 各自忽略的资源目录。普通检出仍能编译和使用文字指令；没有准备资源时语音明确报缺失，不转在线服务。准备后重新构建才能将模型和 .so 打入安装包。

源码、地址、SHA256、许可证和日志提交；权重、运行库、SDK、构建缓存和安装包不混入普通源码提交。当前候选模型：

- ASR：sherpa-onnx-streaming-zipformer-zh-14M-2023-02-23-mobile，量化 encoder/joiner，两个 CPU 线程，少量项目热词。
- TTS：vits-piper-zh_CN-xiao_ya-medium-int8，22,050 Hz 单声道，短提示使用低随机度。模型资源合计约45.7 MB，不含运行库。
- ASR包README标注Apache-2.0；TTS包MODEL_CARD将训练数据标为非商业用途。资源包保留模型卡与许可证，当前用于项目研究联调，不据此声称任意商业分发权利。
- C API 头文件及运行库固定2.0.3，加载时检查版本，避免不同版本结构体混用。
- sherpa许可证在third_party/sherpa-onnx/；ONNX Runtime MIT许可证保留Microsoft原文，来自公开源码镜像raymondxyang/onnxruntime的master/LICENSE。两份许可证随安装资源保留。

## 使用和行为

两个App均有文字指令、开始说话、结束并执行、取消收音，以及“前台语音唤醒：灵触随行”开关。资源随应用提供，首次使用自动安装并加载；已移除手动加载入口。第一次准备需要时间，界面显示进度或具体失败原因，失败可点击“开始说话”重试。例如：

```text
切到出行图 / 看一下高度
帮我找水杯 / 看看钥匙在哪 / 不找了
帮我对准楼梯 / 不用对准了
前面有什么 / 再说一遍 / 你能做什么
不是找杯子，是找水瓶
灵触随行 / （然后说）帮我找水杯
灵触随行，帮我找水杯
```

Agent只输出UserCommand已有指令；含糊、缺参数或复句包含不支持内容时澄清，不只执行前半句。完整重播句式允许同音“再/在”和次数词重复；保留原始转写，不全局替字或改物品名。

按用户确认，唤醒仅在前台使用：麦克风授权后默认等待“灵触随行”；未唤醒时不执行普通谈话中的指令。点击“开始说话”可直接下指令，不必先说唤醒词。可关闭唤醒开关保留按键收音，退出前台或锁屏引起页面隐藏时停止录音。安卓麦克风权限单独申请，拒绝不影响原有设备与文字功能。

唤醒复用本地流式ASR，加四音节前缀门控，未引入联网或新的模型。只对完整唤醒前缀容忍常见同音/声调转写误差（例如“灵处随行”“领处随行”），不全局替字、不改寻物目标，不接受句中引用或前置否定。普通唤醒等待中的转写不显示/保存；唤醒后无指令约8秒返回等待。它不是专用低功耗关键词引擎，平板功耗、延迟与误唤醒率须实测。

语音与相机线程分离；每个指令只执行一个最终结果，单段最多15秒，超限不执行截断半句；被动唤醒等待会在分句或段长上限后继续。连续分句使用SherpaOnnxOnlineStreamReset保留前视音频；新的物理录音/取消后再开始则彻底清空旧流。播报前释放被动监听的麦克风，播报结束再恢复等待，减少自身播报回灌。停止但未释放时不能重开录音；迟到识别/合成结果失效，待播仅保留最新一句。

## 感知边界与待定项

Interaction::update接Engine::latest_grid并去重，两端相机停止/重启时清缓存。height、find、stairs、scene、hazard方法是对接实际感知生产者的入口。

- 没有实现高度图、寻物、楼梯检测算法，没有修改perception/。当前生产感知只提供出行图；其他结果缺失时报告不可用，不生成假结果。
- 正确目标仓库zxlzzz/main已提供types.h::StairUpdate/HazardAlert和StairView/HazardWatch声明；Session::on_stair_update接正式楼梯结果，旧SessionStairUpdate入口保留兼容，不实现检测算法。
- 正式楼梯face_deg默认仅明确为0时判为正对，非零容差须由调用者显式配置；旧输入使用提供者aligned。正对后从主阵近端中心按run_deg画方向线，0°向前，90°向右，无箭头，信号位平；对准前全平。
- 取消对准回出行图；SW1在出行/高度间切换，在寻物/对准任务中退出回出行图，不重启旧搜索。
- 按zxlzzz/main的c58662d规则，高度图信号位全平，寻物未走近时整帧全平；换模式默认播报。实际高度结果缺失或画面过期仍明确反馈，不编造感知数据。
- 普通出行/高度图下同段楼梯不反复报；失去楼梯后重新看到或结果间隔超过有效期，视为新一段。“前面有什么”同时使用新鲜出行图和楼梯结果。
- 求助调用SessionCallbacks::on_help_request，Interaction状态增加helpRequestId供App消费；具体联系方式/求助动作由App定义，当前不擅自拨号或发送消息。
- 时间戳用同一主机单调时钟纳秒；默认数据有效期3秒，可通过SessionOptions配置；远处寻物每3秒报方向/距离。
- 类别只在同帧SessionSceneUpdate实际提供时说出，否则只报告障碍方向与距离，不承诺安全通行。

Session::stop等待执行中的回调结束，返回后不再回调，支持回调内停止/改模式。平台回调应短小，不在其中等待另一线程调用Session。新任务排除旧的同名目标结果。旧蓝牙待发画面需重新核对当前模式/编码，在途刷新仍等确认。

## 验证

```sh
cmake -S core -B build/core
cmake --build build/core
ctest --test-dir build/core --output-on-failure
```

Windows文件级工具：

```powershell
.build/interaction-verified/tests/speech_smoke.exe agent/native/.runtime/voice <16kHz单声道PCM16-WAV> <输出WAV>
.build/interaction-verified/tests/speech_roundtrip.exe agent/native/.runtime/voice
```

speech_roundtrip为合成→ASR→Agent冒烟，不是用户准确率。首轮日志与结论见仓库根core/tests/records/2026-11-30/，两端分别见apps/android/test-records/2026-11-30/、apps/harmony/test-records/2026-11-30/。12月1日定位并修复平板File exists后，用户反馈华为平板测试效果不错；安卓0.1.1交付后又反馈测试效果不错。这里记录用户基础使用反馈，未采集真人/噪声准确率、P95延迟、耳机、自播回灌和长期并发的量化验收数据。

打包后可用`python agent/native/tools/check_voice_package.py --platform android --report <输出JSON>`核对资源清单、SHA256、许可证/模型卡和ARM64运行库；鸿蒙改为`--platform harmony`。安卓还检查ELF16KB对齐，APK签名与ZIP对齐另用SDK工具检查。控制器取消/资源主机测试分别为`powershell -File apps/android/tools/run_voice_host_test.ps1`和`node apps/harmony/tools/voice_host_test.js`，测试使用模拟平台接口，不能当作实机跑通记录。

12月1日修复与唤醒记录见apps/harmony/test-records/2026-12-01/voice-fix.md，该轮仅编译而未打包。随后按用户明确要求生成安卓0.1.1测试APK，交付记录见apps/android/test-records/2026-12-01/apk-delivery.md；再收到用户测试效果不错的反馈后整理本次Git提交。以后生成安装包仍须用户明确要求，模型、安装包和本机签名继续保存在忽略目录。完整提交说明见COMMIT_MESSAGE.md。

目标原仓库为zxlzzz/LingTouchCompanion，用户要求从Z-HUI-Z fork发Pull Request。保留上游两个既有更新并对齐正式接口及现行显示规则，补做仅编译/主机回归，见core/tests/records/2026-12-01/zxlzzz-sync.md。此前包和用户反馈对应合并前版本，本轮没有重新生成安装包。
