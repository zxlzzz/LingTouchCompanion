import { vibrator } from '@kit.SensorServiceKit';
import { accessibility } from '@kit.AccessibilityKit';

export function shortVibration(): void {
  try {
    vibrator.startVibration({ type: 'time', duration: 30 }, { usage: 'touch' })
      .catch((error: Error) => console.warn(`Touch vibration: ${error.message}`));
  } catch (error) {
    console.warn(`Touch vibration unavailable: ${error}`);
  }
}

export function announce(text: string): void {
  if (text.length === 0) { return; }
  try {
    accessibility.sendAccessibilityEvent({
      type: 'announceForAccessibility', bundleName: 'com.lingtouch.companion',
      triggerAction: 'common', textAnnouncedForAccessibility: text
    }).catch((error: Error) => console.warn(`Accessibility announcement: ${error.message}`));
  } catch (error) {
    console.warn(`Accessibility announcement unavailable: ${error}`);
  }
}
