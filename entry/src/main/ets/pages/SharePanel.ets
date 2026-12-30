// SPDX-License-Identifier: GPL-3.0-or-later
import { fileIo as fs, fileUri, picker } from '@kit.CoreFileKit';
import orchard from 'liborchard.so';

enum Transfer {
  List = 0,
  Import = 1,
  Export = 2,
  Preview = 3,
  WriteText = 4,
  Prepare = 5,
  Targets = 6
}

@Component
export struct SharePanel {
  onClose: () => void = () => {};
  @State items: string[] = [];
  @State notice: string = '';
  @State draft: string = '';
  @State preview: string = '';
  @State busy: boolean = false;
  @State ready: boolean = false;
  @State canPrepare: boolean = false;
  @State choosing: boolean = false;
  @State apps: string[] = [];
  @State target: string = '';
  @State locationName: string = '我的 iPhone';
  private visiblePanel: boolean = false;
  private filesScroller: Scroller = new Scroller();

  aboutToAppear(): void {
    this.visiblePanel = true;
    this.run(Transfer.List);
  }

  aboutToDisappear(): void {
    this.visiblePanel = false;
  }

  private message(code: string): string {
    switch (code) {
      case 'app': return '应用未开启文件共享，或文稿目录不可用。请重新选择位置。';
      case 'manyApps': return '共享应用过多，暂时无法列出。';
      case 'setup': return '请先在 iOS 中打开「文件」，进入「浏览」里的「我的 iPhone」，然后回来刷新。';
      case 'unprepared': return 'iOS 已注册本地文件服务。可以在「我的 iPhone」中创建 OrchardLab 文件夹。';
      case 'folder': return '本地目录不可用，请在 iOS 中检查“我的 iPhone”。';
      case 'exists': return '文件已存在，请换一个名称。';
      case 'read': return '文件无法读取，请确认文件仍在原处。';
      case 'write': return '写入失败，请检查目标位置和可用空间。';
      case 'space': return '空间不足，或文件超过 4 GiB。';
      case 'text': return '仅支持 16 KiB 以内的 UTF-8 纯文本。';
      case 'name': return '不支持该文件名，请重命名后再试。';
      case 'many': return '目录文件超过 200 个，请在 iOS 中整理后刷新。';
      case 'busy': return '正在传输文件，请稍候。';
      case 'offline': return 'iOS 已停止，请重新启动。';
      default: return '传输未完成，请重试。';
    }
  }

  private transfer(action: Transfer, fd: number, arg: string): Promise<string> {
    const target = action === Transfer.Targets ? '' : this.target;
    return orchard.shareFiles(action, fd, target + '\n' + arg);
  }

  private selectLocation(item: string): void {
    if (this.busy) return;
    const fields = item.split('\t');
    this.target = fields[0];
    this.locationName = this.target ? fields[1] + ' 文稿' : '我的 iPhone';
    this.choosing = false;
    this.ready = false;
    this.canPrepare = false;
    this.items = [];
    this.run(Transfer.List);
  }

  private async browse(action: Transfer, name: string): Promise<string> {
    const context = this.getUIContext().getHostContext();
    if (!context) return 'error';
    const browser = new picker.DocumentViewPicker(context);
    const importing = action === Transfer.Import;
    const uris: string[] = importing ? await browser.select({ maxSelectNumber: 1 }) :
      await browser.save({ newFileNames: [name] });
    if (uris.length !== 1 || !this.visiblePanel) return 'cancelled';
    const leaf = importing ? new fileUri.FileUri(uris[0]).name : name;
    const mode = importing ? fs.OpenMode.READ_ONLY : fs.OpenMode.WRITE_ONLY | fs.OpenMode.CREATE;
    try {
      const file = await fs.open(uris[0], mode);
      try {
        return await this.transfer(action, file.fd, leaf);
      } finally {
        await fs.close(file);
      }
    } catch {
      return importing ? 'read' : 'write';
    }
  }

  private async listFiles(): Promise<void> {
    const reply = await this.transfer(Transfer.List, -1, '');
    if (!this.visiblePanel) return;
    const lines = reply.split('\n');
    this.ready = lines[0] === 'ok';
    this.canPrepare = lines[0] === 'unprepared';
    this.items = this.ready ? lines.slice(1) : [];
    if (!this.ready) this.notice = this.message(lines[0]);
  }

  private async run(action: Transfer, name: string = ''): Promise<void> {
    if (!this.visiblePanel || this.busy) return;
    this.busy = true;
    this.notice = '';
    this.preview = '';
    try {
      if (action === Transfer.List) {
        await this.listFiles();
        return;
      }
      const result = action === Transfer.Import || action === Transfer.Export ?
        await this.browse(action, name) : await this.transfer(action, -1, name);
      if (!this.visiblePanel || result === 'cancelled') return;
      if (result !== 'ok' && !result.startsWith('ok\n')) {
        this.notice = this.message(result);
        return;
      }
      if (action === Transfer.Prepare) {
        this.notice = '本地文件夹已就绪。';
        await this.listFiles();
        return;
      }
      if (action === Transfer.Targets) {
        this.apps = result.split('\n').slice(1);
        this.choosing = true;
        this.filesScroller.scrollEdge(Edge.Top);
        this.notice = this.apps.length ? '选择共享位置' : '暂无开启文稿共享的应用。';
        return;
      }
      if (action === Transfer.Preview) {
        this.preview = result.slice(3);
        this.filesScroller.scrollEdge(Edge.Top);
        this.notice = this.preview ? '长按下方文本可复制' : '空文本文件';
        return;
      }
      if (action === Transfer.Export) {
        this.notice = '已保存到所选位置';
        return;
      }
      if (action === Transfer.WriteText) this.draft = '';
      this.notice = this.target ? '已发送到所选应用的文稿文件夹。' : '已发送到 iOS，请在「文件」中下拉刷新。';
      await this.listFiles();
    } catch {
      if (this.visiblePanel) this.notice = '未能完成操作。请检查文件和可用空间。';
    } finally {
      if (this.visiblePanel) this.busy = false;
    }
  }

  build() {
    Column({ space: 12 }) {
      Row() {
        Text('文件与文本').id('share-title').fontSize(20).fontWeight(FontWeight.Bold).fontColor('#133D33')
        Blank()
        Button('关闭').id('share-close').fontSize(14).backgroundColor('#DBECE1').fontColor('#133D33')
          .enabled(!this.busy).onClick(() => { this.onClose(); })
      }.width('100%')
      Row({ space: 8 }) {
        Text(this.locationName + '  /  OrchardLab')
          .id('share-location').layoutWeight(1).fontSize(14).fontColor('#38604F')
          .maxLines(2).textOverflow({ overflow: TextOverflow.Ellipsis })
        Button(this.choosing ? '返回' : '切换位置').id('share-targets').fontSize(14)
          .height(34).padding({ left: 12, right: 12 }).fontColor('#133D33').backgroundColor('#DBECE1')
          .enabled(!this.busy).onClick(() => {
            if (this.choosing) {
              this.choosing = false;
              this.run(Transfer.List);
            } else {
              this.run(Transfer.Targets);
            }
          })
      }.width('100%')
      Row({ space: 10 }) {
        Button('从鸿蒙导入').id('share-import').layoutWeight(1).fontSize(15)
          .backgroundColor('#14614B').enabled(this.ready && !this.busy && !this.choosing)
          .onClick(() => { this.run(Transfer.Import); })
        Button('刷新').id('share-refresh').fontSize(15).fontColor('#133D33').backgroundColor('#DBECE1')
          .enabled(!this.busy).onClick(() => { this.run(this.choosing ? Transfer.Targets : Transfer.List); })
      }.width('100%')
      if (this.busy || this.notice.length) {
        Text(this.busy ? '处理中…' : this.notice).id('share-status').width('100%').fontSize(14)
          .lineHeight(21).fontColor('#38604F')
      }
      List({ space: 10, scroller: this.filesScroller }) {
        if (this.choosing) {
          ListItem() {
            Button('我的 iPhone').id('share-local').width('100%').fontSize(15)
              .enabled(!this.busy).backgroundColor('#14614B')
              .onClick(() => { this.selectLocation(''); })
          }
          ForEach(this.apps, (item: string, index: number) => {
            ListItem() {
              Button() {
                Column({ space: 4 }) {
                  Text(item.split('\t')[1]).width('100%').fontSize(16).fontColor('#133D33')
                  Text(item.split('\t')[0]).width('100%').fontSize(12).fontColor('#38604F')
                    .maxLines(2).textOverflow({ overflow: TextOverflow.Ellipsis })
                }.width('100%').padding(12)
              }.id('share-app-' + index).width('100%').type(ButtonType.Normal).borderRadius(12)
                .backgroundColor(Color.White).enabled(!this.busy)
                .onClick(() => { this.selectLocation(item); })
            }
          }, (item: string) => item)
        }
        if (!this.choosing && this.canPrepare) {
          ListItem() {
            Button('创建本地文件夹').id('share-prepare').width('100%').fontSize(15)
              .backgroundColor('#14614B').enabled(!this.busy)
              .onClick(() => { this.run(Transfer.Prepare); })
          }
        }
        if (!this.choosing && this.ready) {
          ListItem() {
            Column({ space: 8 }) {
              TextArea({ placeholder: '用鸿蒙输入法键入或粘贴文本', text: this.draft }).id('share-text')
                .width('100%').height(92).maxLength(4000).fontSize(15).enabled(!this.busy)
                .fontColor('#123D34').backgroundColor(Color.White).onChange((v: string) => { this.draft = v; })
              Button('另存为 iOS 文本文件').id('share-send-text').width('100%').fontSize(14)
                .enabled(!this.busy && this.draft.length > 0).backgroundColor('#D4E8DD').fontColor('#123D34')
                .onClick(() => { this.run(Transfer.WriteText, this.draft); })
            }.width('100%')
          }
          if (this.preview.length) {
            ListItem() {
              Column({ space: 8 }) {
                if (this.preview.length <= 4000 && !this.draft.length) {
                  Button('放入编辑框').id('share-edit-copy').fontSize(14).height(34)
                    .fontColor('#123D34').backgroundColor('#DBECE1').enabled(!this.busy)
                    .onClick(() => {
                      this.draft = this.preview;
                      this.preview = '';
                      this.notice = '可编辑文字或切换位置，再另存为新文件。';
                      this.filesScroller.scrollEdge(Edge.Top);
                    })
                }
                Text(this.preview).id('share-preview').width('100%').fontSize(16).fontColor('#133D33')
                  .copyOption(CopyOptions.LocalDevice).padding(12).backgroundColor(Color.White).borderRadius(12)
              }.width('100%').alignItems(HorizontalAlign.Start)
            }
          }
          ListItem() {
            Text(this.items.length ? '共享文件  ·  ' + this.items.length : '还没有文件。可导入文件或发送一段文本。')
              .id('share-count').width('100%').fontSize(13).fontColor('#38604F').margin({top: 4})
          }
          ForEach(this.items, (name: string) => {
            ListItem() {
              Row({ space: 6 }) {
                Text(name).fontSize(14).fontColor('#123D34').layoutWeight(1).maxLines(3)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                if (name.toLowerCase().endsWith('.txt')) {
                  Button('查看').fontSize(13).height(32).padding({ left: 10, right: 10 })
                    .fontColor('#133D33').backgroundColor('#DBECE1').enabled(!this.busy)
                    .onClick(() => { this.run(Transfer.Preview, name); })
                }
                Button('导出').fontSize(13).height(32).padding({ left: 10, right: 10 })
                  .backgroundColor('#14614B').enabled(!this.busy)
                  .onClick(() => { this.run(Transfer.Export, name); })
              }.width('100%').padding(10).borderRadius(12).backgroundColor(Color.White)
            }
          }, (name: string) => name)
        }
      }.width('100%').layoutWeight(1)
    }.padding(16).width('100%').height('100%').backgroundColor('#EFF5EF')
  }
}
