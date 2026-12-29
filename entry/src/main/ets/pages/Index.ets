// SPDX-License-Identifier: GPL-3.0-or-later
import orchard from 'liborchard.so';
import { deviceInfo } from '@kit.BasicServicesKit';

const labels: Map<string, string> = new Map<string, string>([
  ['support', '系统报告支持原生子进程'], ['library', '当前进程加载核心库'],
  ['image', '主程序地址预留'], ['stack', '主线程栈地址预留'], ['cache', '共享缓存区抽样'],
  ['comm', '系统共享页地址预留'], ['heap', '堆地址预留'],
  ['socket', '通信通道'], ['child', '原生子进程'], ['page', '内存页大小'],
  ['abi', '结构体转换'], ['atomics', '原子指令'], ['address', '虚拟地址预留'],
  ['self', '本进程内存读取'], ['fork', '进程间共享页'], ['pac', '指针认证查询'],
  ['seccomp', '系统调用通知能力'], ['transport', '报告回传'], ['worker', '检测任务']
]);

class Result {
  state: string;
  key: string;
  detail: string;
  constructor(line: string) {
    const parts = line.split('|');
    this.state = parts[0];
    this.key = parts[1];
    this.detail = parts[2];
  }
}

@Entry
@Component
struct Index {
  @State busy: boolean = false;
  @State rows: Result[] = [];
  @State status: string = '准备检测';

  aboutToAppear(): void {
    this.check();
  }

  async check(): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    this.rows = [];
    this.status = '正在检测手机';
    try {
      const raw: string = await orchard.run();
      const items: Result[] = raw.trim().split('\n').map((line: string) => new Result(line))
        .filter((r: Result) => labels.has(r.key));
      this.rows = items;
      const issues = items.filter((r: Result) => r.state === 'fail').length;
      const verified = items.filter((r: Result) => r.state === 'ok').length;
      this.status = issues > 0 ? `${issues} 项需要检查` : `${verified} 项检测通过`;
    } catch (_) {
      this.status = '检测未完成，请重试';
    } finally {
      this.busy = false;
    }
  }

  @Builder
  row(r: Result) {
    Row({ space: 12 }) {
      Row().width(8).height(8).borderRadius(4)
        .backgroundColor(r.state === 'ok' ? '#117357' : r.state === 'fail' ? '#B6442A' : '#758787')
      Column({ space: 4 }) {
        Text(labels.get(r.key) ?? r.key).fontSize(16).fontWeight(FontWeight.Medium).fontColor('#172F2B')
        Text(r.detail === 'NCP=16010004' ? '多进程模式已关闭 · 16010004' : r.detail)
          .fontSize(13).fontColor('#536963').copyOption(CopyOptions.LocalDevice)
      }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      Text(r.state === 'ok' ? '通过' : r.state === 'fail' ? '异常' : '参考')
        .fontSize(13).fontColor(r.state === 'fail' ? '#A5361F' : '#405C54')
    }.padding({ top: 14, bottom: 14 }).width('100%')
  }

  build() {
    Column() {
      Scroll() {
        Column({ space: 16 }) {
          Text('果园实验室     /     P1').fontColor('#286954').fontSize(14).fontWeight(FontWeight.Medium)
          Text(this.status).fontSize(31).fontWeight(FontWeight.Bold).fontColor('#103832')
          Text(`${deviceInfo.productModel}  ·  HarmonyOS API ${deviceInfo.sdkApiVersion}`)
            .fontSize(14).fontColor('#536963')
          Column() {
            ForEach(this.rows, (r: Result, i: number) => {
              if (i > 0) {
                Divider().color('#E3EBE6')
              }
              this.row(r)
            }, (r: Result) => r.key + r.detail)
          }.width('100%').backgroundColor(Color.White).borderRadius(20).padding({ left: 18, right: 18 })
          Text('本次只检测原生宿主。参考项仅显示接口查询结果，尚未验证 iOS 启动。')
            .fontSize(13).lineHeight(21).fontColor('#536963')
        }.width('100%').alignItems(HorizontalAlign.Start).padding({ top: 22, bottom: 20 })
      }.layoutWeight(1).scrollBar(BarState.Off)
      Button(this.busy ? '检测中…' : '重新检测')
        .onClick(() => { this.check(); }).enabled(!this.busy)
        .backgroundColor('#103832').height(50).width('100%').margin({ top: 10, bottom: 16 })
    }.padding({ left: 20, right: 20 }).width('100%').height('100%').backgroundColor('#F5F7F3')
  }
}
