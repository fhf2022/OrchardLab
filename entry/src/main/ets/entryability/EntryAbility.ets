import { UIAbility } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(stage: window.WindowStage): void {
    // Keep only the foreground diagnostic window awake. Leave the device timeout alone.
    const main = stage.getMainWindowSync();
    void main.setWindowKeepScreenOn(true).then(() => {
      const on = main.getWindowProperties().isKeepScreenOn;
      hilog.info(0x3100, 'OrchardLab', 'keepScreenOn=%{public}s', on.toString());
    }).catch(() => {
      hilog.error(0x3100, 'OrchardLab', '无法保持调试窗口常亮');
    });
    void stage.loadContent('pages/Index').catch(() => {
      hilog.error(0x3100, 'OrchardLab', '主界面加载失败');
    });
  }
}
