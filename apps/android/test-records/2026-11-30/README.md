# 安卓接入记录（2026-11-30）

实现：JNI接共用Interaction/Session、SW1、当前模式编码、旧待发画面检查；文字指令、离线录音/识别/播报、资源校验。语音与相机分线程，麦克风单独授权，退出前台取消收音，首版不声明后台语音可用。

| 项目 | 状态 |
|---|---|
| assembleDebug + lintDebug --offline | 通过，0错误19警告；build-and-lint.txt |
| 原有Kotlin预览生命周期 | 5/5通过；preview-host.txt |
| 新增语音取消生命周期 | 2/2通过，实际VoiceController配模拟Android/原生接口；voice-host.txt |
| 共用核心/USB/Agent/Session | 主机21/21；core/tests/records/2026-11-30/ |
| 调试签名、资源/库、16KB对齐 | 签名v2、ZIP和4个原生库ELF对齐通过；17个资源SHA256一致；apk-signature.txt、apk-alignment.txt、package-check.json |
| 真机安装、录音、手柄和相机闭环 | 未测试；用户决定后续做 |

使用JDK21、SDK35、NDK27.0.12077973、CMake3.22.1、AGP8.7.3。检查器曾将BLE返回值与0比较判为WrongConstant，改用BluetoothStatusCodes.SUCCESS，发送逻辑不变。SDK XML工具版本提示及19项警告保留。

本机产物（仓库根起）：apps/android/app/build/outputs/apk/debug/app-debug.apk，不提交安装包或模型。新检出需先执行python agent/native/tools/prepare_speech.py --platform android再构建，否则文字功能可用，语音报缺资源。

后续逐项记机型/系统/代码版本：断网冷启动；拒麦克风但设备仍能工作；9类指令与否定/改口；快速取消/重开；播报中开始录音；退出前台；真实相机→Session→手柄ACK与实际声音；耳机切换、噪声、前台30分钟、后台10分钟。缺少生产者的功能不得标为实机跑通。

交付前补查修复：结束说话后识别仍可能在处理，取消操作必须继续通知核心；取消标记不能被重复的结束操作撤销。录音对象创建期间取消也不能再启动麦克风。主机测试用门闩延迟实际VoiceController的录音创建/识别过程，核对取消、禁止重开、释放一次及销毁前排空；Android SDK和原生接口为模拟，不代表实际麦克风检查。修复后assembleDebug和lintDebug再次通过（0错误19警告）。

复现：`powershell -File apps/android/tools/run_voice_host_test.ps1`，使用本机构建缓存，可用参数指定JDK、Gradle缓存和Android SDK jar。打包检查用`python agent/native/tools/check_voice_package.py --platform android --report apps/android/test-records/2026-11-30/package-check.json`，另用SDK的apksigner和zipalign检查签名/ZIP对齐。APK中的ONNX库经过Gradle去符号，校验对比打包前的去符号构建输入，未声称它与下载原库逐字节相同。
