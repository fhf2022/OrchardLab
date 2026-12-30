// SPDX-License-Identifier: GPL-3.0-or-later
import { UIAbility } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(stage: window.WindowStage): void {
    // Keep only the foreground diagnostic window awake. Leave the device timeout alone.
    void stage.getMainWindow().then(async (main: window.Window) => {
      await main.setWindowKeepScreenOn(true);
      hilog.info(0x3100, 'OrchardLab', 'keepScreenOn=%{public}s', main.getWindowProperties().isKeepScreenOn.toString());
    }).catch(() => {
      hilog.error(0x3100, 'OrchardLab', '无法保持调试窗口常亮');
    });
    void stage.loadContent('pages/Index').catch(() => {
      hilog.error(0x3100, 'OrchardLab', '主界面加载失败');
    });
  }
}
