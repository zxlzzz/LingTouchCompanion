准备0.1.1安卓离线语音与前台唤醒测试版

- 安卓同步自动资源准备、麦克风授权、手动直接说话与“灵触随行”前台唤醒；保留唤醒开关及前后台/播报隔离。
- 使用最新共用Agent/Session/连续分句门控与相同离线模型；移除手动加载入口。
- versionName改为0.1.1、versionCode改为2，以区分旧测试包。

验证：assembleDebug和lintDebug通过（0错误19警告）；安卓语音生命周期4组主机测试通过；17份资源SHA256、运行库依赖/接口、v2签名、ZIP及ELF16KB对齐通过。

记录见apps/android/test-records/2026-12-01/apk-delivery.md及apk-*.txt/json。用户已反馈华为平板效果不错；安卓手机实测待用户进行，不以主机测试替代。APK留在忽略的构建目录，不随源码提交。

这是提交说明草稿，未创建commit或推送。
