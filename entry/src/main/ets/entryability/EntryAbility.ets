import { UIAbility } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(stage: window.WindowStage): void {
    void stage.loadContent('pages/Index').catch(() => {
      hilog.error(0x3100, 'OrchardLab', '主界面加载失败');
    });
  }
}
