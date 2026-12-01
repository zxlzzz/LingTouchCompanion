# 安卓0.1.1语音测试包（2026-12-01）

用户反馈华为平板测试“效果不错”，随后明确要求将同样流程用于安卓手机并生成APK。本次按该授权打包；同目录较早的“只编译、不生成安装包”记录对应此前轮次。

安卓端已同步自动准备离线语音资源、运行时麦克风授权、点击开始直接说话、“灵触随行”前台唤醒及开关、退出前台停止监听、播报前释放被动监听并在播放结束恢复。使用和华为端相同的共用Agent/Session/唤醒门控与17份语音资源，保留连续分句的前视音频；不需要用户手动加载资源。

本轮核对已有实现，将安卓版本从0.1.0/versionCode1提升至0.1.1/versionCode2，便于区分旧包。没有重写已在华为验证的共用逻辑，没有修改鸿蒙源码或重新构建HAP。

## 安装文件

- 文件（仓库根起）：`apps/android/app/build/outputs/apk/debug/LingTouch-0.1.1-voice-wake-debug.apk`。
- 调试签名，包名`com.lingtouch.companion`；Android10/API29及以上，ARM64手机，target API35。
- 大小67,040,379字节（约67.0 MB），其中语音资源45,667,257字节。
- SHA256：`edead5d60ff5edfcbda043bb9e8ddcaa5816187b66a9ebb2a9629f5fd1a71453`。
- APK与构建缓存保留在Git忽略目录；源码、说明和验证日志留在工作区，未创建commit或推送。

## 验证

| 项目 | 结果 | 记录 |
|---|---|---|
| assembleDebug与lintDebug（离线构建） | 通过，0错误19警告 | apk-build-and-lint.txt |
| 实际VoiceController的主机生命周期 | 4组通过：结束后取消、创建中取消、前后台切换、麦克风拒绝；平台/原生接口为模拟 | apk-voice-host.txt |
| APK安装签名 | v2校验通过 | apk-signature.txt |
| ZIP及4个原生库ELF的16KB对齐 | 通过 | apk-alignment.txt、apk-package-check.json |
| 语音资源、运行库、许可证和模型卡 | 17个资源全部SHA256一致，依赖齐全；Android/Harmony源资源一致 | apk-package-check.json、apk-delivery.json |
| 版本、架构和权限 | 0.1.1/code2，min29，arm64-v8a，包含RECORD_AUDIO；无INTERNET权限 | apk-metadata.txt |
| 最新功能进入安装包 | DEX含唤醒开关和开始说话文案，无手动加载按钮；原生库与旧APK不同；运行库导出所需17个ASR/TTS接口 | apk-delivery.json |

当前电脑没有连接安卓手机，未安装或代做真机测试。华为结果是用户的现场反馈，不能代替安卓手机验证，也没有据此声称真人唤醒准确率、耗时、功耗或噪声测试通过。既有共用核心/合成回放结果见仓库根core/tests/records/2026-12-01/与apps/harmony/test-records/2026-12-01/voice-fix.md，本轮未重复无改动的核心测试。

## 手机检查顺序

1. 安装后允许系统麦克风授权，等首次自动准备完成，应显示等待“灵触随行”，无需加载按钮。
2. 点击“开始说话”，说“你能做什么”，检查识别与实际播报。
3. 说“灵触随行”，再说“你能做什么”；再试连着说“灵触随行，你能做什么”。
4. 不说唤醒词的普通谈话不应执行指令；关闭唤醒开关后仍可点击开始说话。
5. 切到其他应用或锁屏后停止监听，回到前台恢复；再检查取消重开、麦克风拒绝及断网使用。

相机、手柄与语音并发，以及手机实际响应、误唤醒和电量消耗留待真机记录。
