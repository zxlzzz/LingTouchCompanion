import { UIAbility } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { BusinessError } from '@kit.BasicServicesKit';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(windowStage: window.WindowStage): void {
    try {
      windowStage.getMainWindowSync().setWindowSystemBarProperties({
        statusBarColor: '#FFF7EF', navigationBarColor: '#FFF7EF',
        statusBarContentColor: '#29241F', navigationBarContentColor: '#29241F'
      }).catch((err: BusinessError) => console.warn(`system bar colors failed ${err.code}`));
    } catch (e) {
      console.warn('system bar colors unavailable');
    }
    try {
      windowStage.getMainWindowSync().setWindowKeepScreenOn(true)
        .catch((err: BusinessError) => console.warn(`keep screen on failed ${err.code}`));
    } catch (e) {
      console.warn('keep screen on unavailable');
    }
    try {
      const page = this.context?.applicationInfo.name === 'com.lingtouch.companion.findtest' ?
        'pages/FindTest' : 'pages/Home';
      windowStage.loadContent(page, (err: BusinessError) => {
        if (err.code) {
          console.error(`load content failed ${err.code}`);
        }
      });
    } catch (e) {
      console.error('load content failed');
    }
  }
}
