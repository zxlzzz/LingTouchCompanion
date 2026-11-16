import { common } from '@kit.AbilityKit';
import { FindSession, FindViewState } from '../find/FindSession';
import { FindTestPage } from '../find/FindTestPage';

@Entry
@ComponentV2
struct FindTest {
  private session: FindSession = new FindSession(true);
  @Local state: FindViewState = this.session.state;

  aboutToAppear(): void { this.session.start(getContext(this) as common.UIAbilityContext); }
  aboutToDisappear(): void { this.session.close(); }

  build() {
    Column() {
      FindTestPage({
        state: this.state,
        standalone: true,
        onSearch: (input: string) => this.session.submitTestTarget(input),
        onEnd: () => this.session.end(),
        onReconnect: () => { this.session.reconnect(); }
      })
    }.width('100%').height('100%')
  }
}
