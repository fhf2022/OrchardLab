// SPDX-License-Identifier: GPL-3.0-or-later
import orchard from 'liborchard.so';
import { deviceInfo } from '@kit.BasicServicesKit';

const labels: Map<string, string> = new Map<string, string>([
  ['support', 'AbilityKit 子进程能力查询'], ['library', '当前进程加载核心库'],
  ['image', '主程序地址预留'], ['stack', '主线程栈地址预留'], ['cache', '共享缓存区抽样'],
  ['comm', '系统共享页地址预留'], ['heap', '堆地址预留'],
  ['macho', 'Mach-O 样本解析'], ['invalid', '截断样本拒绝'],
  ['samecode', '同源函数的 ARM64 指令逐字节比对'], ['native', '签名原生函数读取分发结果'],
  ['kernelargs', '启动栈参数与对齐'], ['stacklimits', '非法启动栈参数拒绝'],
  ['guest', 'iOS 专用样本的静态入口'], ['launch', '17 + 25 和 123 + 456 的运行结果'],
  ['badarg', '非数字参数拒绝'],
  ['imports', 'iOS 入口调用 BSD 与 Mach 时间函数'],
  ['binding', 'Mach-O 导入槽位顺序'], ['bindguard', '异常符号表与入口拒绝'],
  ['client', '直接调用样本的指令比对'], ['gateway', 'ARM64 寄存器与条件标志'],
  ['reply', '直接分发结果读回'], ['guard', '越界及未支持的服务拒绝'],
  ['workers', '同时启动两个工作进程'], ['ipc', '交替处理跨进程请求'],
  ['private', '相同地址的数据隔离'], ['reaped', '工作进程正常退出并回收'],
  ['disconnect', '一方提前退出，另一方继续完成'],
  ['arena', 'iDroid 共享内存预留'], ['recycle', '回收并清零共享内存'],
  ['unmap', '释放共享区域'],
  ['ports', '独立任务与跨任务发送权'], ['messages', '同名端口隔离与完整接收'],
  ['retry', '缓冲区不足时保留消息'],
  ['rights', '端口销毁与失效验证'],
  ['mapped', '同时预留与数据读回'], ['overlap', '地址冲突保护'],
  ['bsd', 'BSD 时间服务'], ['mach', 'Mach 时基服务'], ['bounds', '越界请求拒绝'],
  ['direct', 'BSD 直接分发'], ['indirect', 'BSD 间接分发'],
  ['machframe', 'Mach 调用分发'], ['errorframe', '错误码和进位标志'],
  ['capacity', '按 1 GiB 分块预留及最大连续区间'], ['exclude', '分配器排除已占用的地址'],
  ['allocate', '普通区与堆区分配和读写'], ['release', '回收并复核地址分配表'],
  ['compact', '收窄上限后连续预留'], ['replay', '连续区内重新装载与分发'],
  ['large', '大块虚拟地址分配'], ['reclaim', '连续区释放并重新申请'],
  ['socket', '通信通道'], ['child', 'AbilityKit 原生子进程'], ['page', '内存页大小'],
  ['abi', '结构体转换'], ['atomics', '原子指令'], ['address', '连续地址预留 · 4 至 96 GiB'],
  ['self', '本进程内存读取'], ['fork', 'POSIX 进程复制与共享页'], ['pac', '指针认证查询'],
  ['seccomp', '系统调用通知能力'], ['transport', '报告回传'], ['worker', '检测任务']
]);

const details: Map<string, string> = new Map<string, string>([
  ['false', '系统报告不支持'], ['true', '系统报告支持'],
  ['NCP=16010004', '多进程模式已关闭 · 16010004'],
  ['errno=17', '地址已被占用 · EEXIST (17)'],
  ['3 segments · arm64', 'ARM64 · 3 个段'],
  ['5 regions · readback + BSS', '5 个区域同时预留，读回和零填充正确'],
  ['EEXIST', '已拒绝覆盖现有映射'], ['8 MiB + guard', '8 MiB 加保护页'],
  ['4 GiB sample', '抽样预留 4 GiB'], ['query errno=22', '查询返回 EINVAL (22)'],
  ['TRAP available', '系统报告支持 TRAP'], ['mismatch', '实测结果与预期不符']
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
  @State note: string = '';

  aboutToAppear(): void {
    this.check();
  }

  async check(): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    this.rows = [];
    this.status = '正在检测手机';
    this.note = '';
    try {
      const raw: string = await orchard.run();
      const items: Result[] = raw.trim().split('\n').map((line: string) => new Result(line))
        .filter((r: Result) => labels.has(r.key));
      this.rows = items;
      const issues = items.filter((r: Result) => r.state === 'fail').length;
      const verified = items.filter((r: Result) => r.state === 'ok').length;
      this.status = issues > 0 ? `${verified} 项通过，${issues} 项受阻` : `${verified} 项检测通过`;
      const blocked = items.some((r: Result) => r.key === 'child' && r.detail === 'NCP=16010004');
      const conflict = items.some((r: Result) => r.key === 'address' && r.detail === 'errno=17');
      const compact = items.some((r: Result) => r.key === 'replay' && r.state === 'ok');
      const copied = items.some((r: Result) => r.key === 'fork' && r.state === 'ok');
      const isolated = items.some((r: Result) => r.key === 'private' && r.state === 'ok');
      this.note = (blocked ? 'AbilityKit 子进程不可用。' : '') +
        (isolated ? '两个工作进程已独立完成服务调用。' : copied ? 'POSIX 进程复制和共享页通过。' : '') +
        (conflict ? '原定 92 GiB 地址范围有冲突。' : '') +
        (compact ? '采用 68 GiB 连续区间后，样本装载和调用分发通过。' : '') +
        '本次未启动 iOS。';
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
        Text(details.get(r.detail) ?? r.detail)
          .fontSize(13).fontColor('#536963').copyOption(CopyOptions.LocalDevice)
      }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      Text(r.state === 'ok' ? '通过' : r.state === 'fail' ? '受阻' : '参考')
        .fontSize(13).fontColor(r.state === 'fail' ? '#A5361F' : '#405C54')
    }.padding({ top: 14, bottom: 14 }).width('100%')
  }

  build() {
    Column() {
      Scroll() {
        Column({ space: 16 }) {
          Text('果园实验室     /     P5 · ARM64 样本').fontColor('#286954').fontSize(14).fontWeight(FontWeight.Medium)
          Text(this.status).fontSize(27).fontWeight(FontWeight.Bold).fontColor('#103832')
          Text(`${deviceInfo.productModel}  ·  HarmonyOS API ${deviceInfo.sdkApiVersion}`)
            .fontSize(14).fontColor('#536963')
          if (this.note.length > 0) {
            Text(this.note).fontSize(15).lineHeight(23).fontColor('#405C54')
          }
          Column() {
            ForEach(this.rows, (r: Result, i: number) => {
              if (i > 0) {
                Divider().color('#E3EBE6')
              }
              this.row(r)
            }, (r: Result) => r.key + r.detail)
          }.width('100%').backgroundColor(Color.White).borderRadius(20).padding({ left: 18, right: 18 })
          Text('参考项仅展示接口查询结果。分段预留占用虚拟地址，实际只写入小型测试样本和测试栈。')
            .fontSize(13).lineHeight(21).fontColor('#536963')
        }.width('100%').alignItems(HorizontalAlign.Start).padding({ top: 22, bottom: 20 })
      }.layoutWeight(1).scrollBar(BarState.Off)
      Button(this.busy ? '检测中…' : '重新检测')
        .onClick(() => { this.check(); }).enabled(!this.busy)
        .backgroundColor('#103832').height(50).width('100%').margin({ top: 10, bottom: 16 })
    }.padding({ left: 20, right: 20 }).width('100%').height('100%').backgroundColor('#F5F7F3')
  }
}
