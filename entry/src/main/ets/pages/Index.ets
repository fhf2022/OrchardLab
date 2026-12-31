// SPDX-License-Identifier: GPL-3.0-or-later
import orchard from 'liborchard.so';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { SharePanel } from './SharePanel';
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { deviceInfo, systemDateTime } from '@kit.BasicServicesKit';
import batteryInfo from '@ohos.batteryInfo';
import wifiManager from '@ohos.wifiManager';
import radio from '@ohos.telephony.radio';
import sim from '@ohos.telephony.sim';

const runtimeKeys: string[] = ['runtime', 'cachemap', 'cacheindex', 'cacheguard', 'cachefree', 'dyld', 'launchd', 'linkdeps', 'chained', 'fixups', 'linkgraph', 'resolve', 'linkexports', 'linkscope', 'slidepages', 'slidechains', 'slideguard', 'slidelaunch', 'fiximage', 'fixcache', 'fixauth', 'dynamicguest', 'dynamiclibs', 'dynamicguard', 'dynamicbind', 'linkselect', 'dynamickernel', 'dynamicpid', 'bootstart', 'bootcompare', 'bootcpu', 'bootguard', 'bootipc', 'bootservices', 'bootrequest', 'boottest', 'bootcache', 'bootentry', 'bootheap', 'bootunload', 'bootretire', 'bootnoaccess', 'bootconfig', 'bootpost', 'bootvolumes', 'bootfile', 'bootpathguard', 'bootrebase', 'bootbind', 'bootappauth', 'bootsealed', 'bootpager', 'bootapis', 'bootsystem', 'bootstubs', 'bootkernel'];
const labels: Map<string, string> = new Map<string, string>([
  ['nativeios', '原生 ARM64 样本运行'], ['honguo', '鸿果原始地址范围对照'], ['nativemap', '宿主地址映射'],
  ['support', 'AbilityKit 子进程能力查询'], ['library', '当前进程加载核心库'],
  ['image', '主程序地址预留'], ['stack', '主线程栈地址预留'], ['cache', '共享缓存区抽样'],
  ['comm', '系统共享页地址预留'], ['heap', '堆地址预留'],
  ['macho', 'Mach-O 样本解析'], ['invalid', '截断样本拒绝'],
  ['samecode', '同源函数的 ARM64 指令逐字节比对'], ['native', '签名原生函数读取分发结果'],
  ['kernelargs', '启动栈参数与对齐'], ['stacklimits', '非法启动栈参数拒绝'],
  ['guest', 'iOS 专用样本的静态入口'], ['launch', '17 + 25 和 123 + 456 的运行结果'],
  ['badarg', '非数字参数拒绝'],
  ['imports', '时间、进程与标准输出服务'],
  ['interactive', '独立运行与输入边界'],
  ['frames', '工作进程绘制帧与像素校验'],
  ['surfaces', 'iDroid 图形缓冲区与行宽'], ['seeds', '读写锁与画面版本号'],
  ['retired', '释放图形缓冲区并拒绝旧编号'],
  ['handoff', '经 Mach 发送权重新取得图像'],
  ['stream', '双进程连续计算与图像复用'],
  ['authreturn', '编译器生成的返回地址认证'],
  ['binding', 'Mach-O 导入槽位顺序'], ['bindguard', '异常符号表与入口拒绝'],
  ['client', '直接调用样本的指令比对'], ['gateway', 'ARM64 寄存器与条件标志'],
  ['reply', '直接分发结果读回'], ['guard', '越界及未支持的服务拒绝'],
  ['workers', '同时启动两个工作进程'], ['ipc', '交替处理跨进程请求'],
  ['private', '相同地址的数据隔离'], ['reaped', '工作进程正常退出并回收'],
  ['disconnect', '一方提前退出，另一方继续完成'],
  ['arena', 'iDroid 共享内存预留'], ['recycle', '回收并清零共享内存'],
  ['unmap', '释放共享区域'],
  ['stdout', '标准输出、返回值和画面核对'],
  ['dylib', '绘图库导出与跨镜像调用'],
  ['hello', '上游 hello.c 与自编 printf'],
  ['terminal', '运行时修改程序名与读取实际输出'],
  ['runtime', 'iOS 共享缓存与子文件标识'],
  ['cachemap', '原地址只读映射与间隙保护'],
  ['cacheindex', '共享缓存内的 Mach-O 索引'],
  ['cacheguard', '已有地址与越界读取保护'],
  ['cachefree', '完整区域回收与重新预留'],
  ['dyld', '独立与缓存动态链接器的身份和入口'],
  ['launchd', '主程序、动态链接器和启动栈'],
  ['linkdeps', '主程序依赖库与导出表'],
  ['chained', '导入表和绑定位置'],
  ['fixups', '两份独立镜像的链式修正记录'],
  ['linkgraph', '传递依赖与缺失的弱依赖'],
  ['resolve', '主程序导入的符号地址'],
  ['linkexports', '转导出和动态解析函数'],
  ['linkscope', '库别名与缺失符号拒绝'],
  ['slidepages', '共享缓存第 5 版重定位表'],
  ['slidechains', '全量重定位记录和认证标记'],
  ['slideguard', '越界目标与启动范围的交集'],
  ['slidelaunch', '启动依赖和缓存动态链接器的数据页'],
  ['fiximage', '主程序与动态链接器私有页重定位'],
  ['fixcache', '启动依赖的私有缓存页重定位'],
  ['fixauth', '处理器签名并核对指令与数据指针'],
  ['dynamicguest', '原始导入桩、延迟绑定表与相对位置'],
  ['dynamiclibs', '通过共享缓存定位三个导入'],
  ['dynamicguard', '拒绝不完整或错误的绑定信息'],
  ['dynamicbind', '两个进程首次调用与私有绑定表'],
  ['linkselect', '动态解析函数的解释执行与返回地址核对'],
  ['dynamickernel', '解释缓存内的 getpid 和 write'],
  ['dynamicpid', '两个进程分别命中 PID 缓存'],
  ['bootstart', '从 dyld 原始入口执行到首个系统请求'],
  ['bootcompare', '原版 dyld 自重定位与装载器比对'],
  ['bootcpu', '解释器与 CPU 整数运算对照'],
  ['bootguard', '拒绝未支持的操作和越界读写'],
  ['bootipc', '动态链接器的 Mach 任务与回复端口'],
  ['bootservices', '来宾数据页保护和系统随机数请求'],
  ['bootrequest', '原版 dyld 查询共享区域'],
  ['boottest', '原子操作与向量读写边界'],
  ['bootcache', '共享缓存身份和进程映像登记'],
  ['bootentry', '磁盘版 dyld 向缓存版交接'],
  ['bootheap', '启动期间的来宾匿名页分配和回收'],
  ['bootunload', '缓存版 dyld 请求卸载独立映像'],
  ['bootretire', '独立 dyld 的所有段均已卸载'],
  ['bootnoaccess', '旧地址不可读、写、执行或重新赋权'],
  ['bootconfig', '来宾配置与受限策略查询'],
  ['bootpost', '缓存版独立运行到文件请求'],
  ['bootvolumes', '系统卷和共享缓存卷身份'],
  ['bootfile', '读取和释放只读 launchd 映像'],
  ['bootpathguard', '来宾文件路径边界'],
  ['bootrebase', '原版 dyld 写入的主程序本地指针'],
  ['bootbind', '原版 dyld 写入的外部绑定与跳板'],
  ['bootappauth', '主程序认证指针逐项比对'],
  ['bootsealed', '绑定后主程序常量区恢复只读'],
  ['bootpager', '首次访问才重定位缓存数据页'],
  ['bootapis', '动态链接器和 libdyld 交换接口'],
  ['bootsystem', 'libSystem 的入口参数与进程信息'],
  ['bootstubs', '跨子缓存的调用跳板'],
  ['bootkernel', '从 libSystem 调用 libsystem_kernel'],
  ['gueststack', '来宾栈与宿主栈切换'],
  ['processes', '来宾进程号与父进程号'], ['unbound', '退出后清除进程映射'],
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
  ['absent', '未导入固件，保留内置样本测试'],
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

class PhoneSurface extends XComponentController {
  onSurfaceCreated(id: string): void { orchard.panelSurface(id, true); }
  onSurfaceChanged(id: string, _rect: SurfaceRect): void { orchard.panelSurface(id, true); }
  onSurfaceDestroyed(id: string): void { orchard.panelSurface(id, false); }
}

class DisplayController extends XComponentController {
  surface: string = '';
  refresh: () => void = () => {};

  onSurfaceCreated(id: string): void {
    this.surface = id;
    this.refresh();
  }

  onSurfaceDestroyed(id: string): void {
    orchard.release(id);
    if (this.surface === id) this.surface = '';
  }
}

@Entry
@Component
struct Index {
  @State busy: boolean = false;
  @State computing: boolean = false;
  @State expanded: boolean = false;
  @State rows: Result[] = [];
  @State status: string = '';
  @State note: string = '';
  @State ready: boolean = false;
  @State hasRuntime: boolean = false;
  @State left: string = '17';
  @State right: string = '25';
  @State answer: string = '';
  @State sampleNote: string = '';
  @State painted: boolean = false;
  @State showingHello: boolean = false;
  @State guestName: string = 'hello';
  @State transcript: string = '';
  private display: DisplayController = new DisplayController();

  @State phoneAction: number = 0;
  @State volume: string = 'empty';
  @State sessionNote: string = '';
  @State appNote: string = '';
  private previousAppFault: number = 0;
  private appNoteUntil: number = 0;
  @State seconds: number = 0;

  @State checkingNetwork: boolean = false;
  @State sharing: boolean = false;
  private sessionId: number = 0;

  @State importing: boolean = false;
  @State ipaStage: string = '';
  @State canInstall: boolean = false;
  @State hasGraphics: boolean = false;
  @State withGraphics: boolean = false;

  private ipaLabel(stage: string): string {
    switch (stage) {
      case 'staging': return '正在解包';
      case 'queued': return '安装排队中';
      case 'checking': return '校验应用';
      case 'waiting': return '等待安装';
      case 'moving': return '写入应用';
      case 'registering': return '注册应用';
      case 'restoring': return '正在还原';
      case 'recovery': return '重启后恢复';
      default: return '';
    }
  }

  private ipaResult(stage: string): string {
    switch (stage) {
      case 'installed': return '应用已注册。图标可能稍后出现，请在 iOS 主屏幕打开。';
      case 'helpers': return '此构建没有安装服务，请使用带辅助程序的构建。';
      case 'input': return '无法读取所选文件，请重新选择。';
      case 'space': return '可用空间不足，或应用超出 4 GiB 解包上限。';
      case 'unsafe': return '压缩包包含不支持的路径、链接、重复文件或加密条目。';
      case 'invalid': return '应用校验失败。请选择来源可信、未加密的有效 IPA。';
      case 'restored': return '安装中断，已还原旧版本。';
      case 'recovery': return '恢复未完成，请停止并重新启动 iOS。';
      case 'busy': return '上一个安装任务仍在进行。';
      case 'offline': return '请先启动 iOS 并等待主屏幕出现。';
      case 'failed': return 'iOS 安装失败，请检查应用包与可用空间。';
      default: return '无法导入应用，请检查文件及剩余空间。';
    }
  }

  private showIpaResult(result: string): void {
    this.getUIContext().showAlertDialog({
      title: 'IPA 安装',
      message: this.ipaResult(result),
      confirm: { value: '关闭', action: () => {} }
    });
  }

  private observeIpa(resume: boolean = false): void {
    if (this.importing || (!resume && !this.ipaStage)) return;
    const stage = orchard.ipaStatus();
    if (!stage || stage === this.ipaStage) return;
    this.ipaStage = this.ipaLabel(stage) ? stage : '';
    if ((!resume && !this.ipaStage) || stage === 'recovery') this.showIpaResult(stage);
  }

  private async selectIpa(path: string = ''): Promise<void> {
    if (this.importing || this.ipaStage || !this.canInstall || this.phoneAction !== 1) return;
    const session = this.sessionId;
    this.importing = true;
    let result = 'input';
    try {
      if (!path) {
        const context = this.getUIContext().getHostContext();
        if (!context) return;
        const files = await new picker.DocumentViewPicker(context).select({
          maxSelectNumber: 1, fileSuffixFilters: ['iOS 应用|.ipa']
        });
        if (files.length !== 1) return;
        path = files[0];
      }
      if (session !== this.sessionId || this.phoneAction !== 1) return;
      const file = fs.openSync(path, fs.OpenMode.READ_ONLY);
      try {
        this.ipaStage = 'staging';
        result = await orchard.importIpa(file.fd);
      } finally {
        fs.closeSync(file);
      }
    } catch {
      result = 'input';
    } finally {
      this.importing = false;
    }
    if (session !== this.sessionId || this.phoneAction !== 1) return;
    if (result === 'submitted' || result === 'queued' || result === 'busy') {
      this.ipaStage = 'queued';
      this.observeIpa();
      return;
    }
    this.ipaStage = '';
    this.showIpaResult(result);
  }

  private chooseIpa(): void {
    const context = this.getUIContext().getHostContext();
    if (!context) return;
    const local = context.filesDir + '/Import.ipa';
    let available = false;
    try { available = fs.accessSync(local); } catch { available = false; }
    if (!available) {
      this.selectIpa();
      return;
    }
    this.getUIContext().showAlertDialog({
      title: '安装 iOS 应用',
      message: '应用目录中有通过调试工具传入的 Import.ipa。请仅安装来源可信的应用。',
      primaryButton: { value: '选择文件', action: () => { this.selectIpa(); } },
      secondaryButton: { value: '导入本地包', action: () => { this.selectIpa(local); } }
    });
  }

  private networkSummary(result: string): string {
    if (result === 'busy') return '上一次检查还在进行中。';
    if (result === 'offline') return 'iOS 网络检查服务尚未就绪。请使用带辅助程序的构建，在主屏幕出现后重试。';
    if (result === 'timeout') return 'iOS 在 22 秒内没有返回检测结果。';
    if (!result.startsWith('net=')) return '无法读取本次网络检查结果。';
    const stage = result.substring(4);
    const link = stage[0] === '+' ? '已连接' : '未连接';
    const lookup = stage[1] === '+' ? '成功' : stage[1] === '-' || stage[1] === 'D' ? '失败' : '超时';
    const web = stage[2] === '+' ? '成功' : stage[2] === 'H' ? '服务器返回非 2xx 状态' :
      stage[2] === 'S' ? 'TLS 连接失败' : stage[2] === '-' ? '请求失败' :
        stage[1] === '+' || stage[1] === 'D' ? '超时' : '未执行';
    return `iOS 网卡　${link}\nDNS 解析　${lookup}\nHTTPS　${web}\n\n由来宾系统访问 example.com。`;
  }

  private async checkNetwork(): Promise<void> {
    if (this.checkingNetwork || this.phoneAction !== 1) return;
    const session = this.sessionId;
    this.checkingNetwork = true;
    let result: string = '';
    try {
      result = await orchard.session(5);
    } catch {
      result = 'error';
    } finally {
      this.checkingNetwork = false;
    }
    if (this.phoneAction === 1 && session === this.sessionId) {
      this.getUIContext().showAlertDialog({
        title: 'iOS 网络检测',
        message: this.networkSummary(result),
        confirm: { value: '关闭', action: () => {} }
      });
    }
  }

  private phoneScreen: PhoneSurface = new PhoneSurface();
  private contacts: Map<number, number> = new Map<number, number>();
  private channel: number = 0;
  @State panelSize: number = 1170 / 2532;
  @State panelW: number = 0;
  @State panelH: number = 0;
  @State displayNote: string = '等待显示服务';
  @State havePicture: boolean = false;
  @State waitingForDesktop: boolean = false;

  private clearTouches(): void {
    if (this.channel) orchard.panelEvent(8, 0, 0, 0, 0, 0, this.channel);
    this.contacts.clear();
  }

  onPageHide(): void {
    this.clearTouches();
    orchard.panelForeground(false);
  }

  onPageShow(): void {
    orchard.panelForeground(true);
  }

  private updateAppFault(event: number): void {
    if (event && event !== this.previousAppFault) {
      this.previousAppFault = event;
      this.appNoteUntil = this.seconds + 12;
      const code = event & 127;
      this.appNote = code === 4 ? 'iOS 应用异常退出 · 非法指令 (SIGILL)' :
        code === 11 || code === 10 ? 'iOS 应用异常退出 · 内存访问错误' :
          'iOS 应用异常退出 · 信号 ' + code;
    } else if (this.appNote && this.seconds >= this.appNoteUntil) {
      this.appNote = '';
    }
  }

  private updatePanel(): void {
    const panel = orchard.panelState();
    this.updateAppFault(panel.appFault);
    if (this.channel !== panel.panelConnection) {
      this.contacts.clear();
      this.channel = panel.panelConnection;
    }
    if (panel.panelWidth > 0 && panel.panelHeight > 0) this.panelSize = panel.panelWidth / panel.panelHeight;
    this.havePicture = panel.connected && panel.frames > 0;
    this.waitingForDesktop = this.havePicture &&
      (panel.firstScreenFrame === 0 || this.sessionNote === 'SpringBoard 重新启动中');
    this.canInstall = this.havePicture && !this.waitingForDesktop && this.sessionNote === 'SpringBoard 启动完成';
    this.displayNote = panel.displayError ? '显示错误 ' + panel.displayError :
      this.havePicture ? `${panel.panelWidth} × ${panel.panelHeight}  ·  ${panel.frames} 帧` :
        panel.connected ? '显示通道已连接，等待首帧' : '等待显示服务';
  }

  private sendTouch(event: TouchEvent): void {
    if (this.sharing || !this.havePicture || !this.channel || !this.panelW || !this.panelH) return;
    if (event.type === TouchType.Cancel) {
      this.clearTouches();
      return;
    }
    const phase = event.type === TouchType.Down ? 0 : event.type === TouchType.Move ? 1 : 2;
    const stamp = systemDateTime.getUptime(systemDateTime.TimeType.ACTIVE, true);
    for (const point of event.changedTouches) {
      let slot = this.contacts.get(point.id);
      if (phase === 0 && slot === undefined) {
        const occupied = Array.from(this.contacts.values());
        slot = 0;
        while (slot < 10 && occupied.includes(slot)) slot++;
        if (slot >= 10) continue;
        this.contacts.set(point.id, slot);
      }
      if (slot === undefined) continue;
      const x = Math.max(0, Math.min(1, point.x / this.panelW));
      const y = Math.max(0, Math.min(1, point.y / this.panelH));
      const rc = orchard.panelEvent(1, slot, phase, x, y, stamp, this.channel);
      if (phase === 2 || rc !== 0) this.contacts.delete(point.id);
    }
  }

  @Builder
  liveScreen() {
    Column({ space: 10 }) {
      Row() {
        Text(this.ipaLabel(this.ipaStage) || (this.withGraphics ? 'iOS · GPU' : 'iOS 27.2.1')).id('ipa-state').fontSize(16)
          .fontWeight(FontWeight.Bold).fontColor('#133D33').maxLines(1)
          .layoutWeight(1).minFontSize(11).maxFontSize(16).textOverflow({ overflow: TextOverflow.Ellipsis })
        Text(`${this.seconds} 秒`).fontSize(12).fontColor('#38604F').margin({ left: 6 })
        Button('IPA').id('guest-ipa').height(36).width(44).padding(0).margin({ left: 6 })
          .fontSize(14).fontColor('#123D34').backgroundColor('#DBECE1')
          .enabled(this.canInstall && !this.importing && !this.ipaStage && !this.sharing)
          .onClick(() => { this.chooseIpa(); })
        Button('文件').id('guest-files').height(36).width(46).padding(0).margin({ left: 5 })
          .fontSize(14).fontColor('#123D34').backgroundColor('#DBECE1')
          .enabled(!this.sharing && !this.importing && !this.ipaStage && this.havePicture && !this.waitingForDesktop)
          .onClick(() => { this.clearTouches(); this.sharing = true; })
        Button(this.checkingNetwork ? '检测中' : '网络').id('guest-network')
          .height(36).width(48).padding(0).margin({ left: 5 })
          .fontSize(14).fontColor('#123D34').backgroundColor('#DBECE1')
          .enabled(!this.checkingNetwork && !this.sharing).onClick(() => { this.checkNetwork(); })
        Button('停止').id('stop-session').height(36).width(48).padding(0).margin({ left: 5 })
          .enabled(!this.importing && !this.sharing).fontSize(14)
          .backgroundColor('#953C2C').onClick(() => { this.clearTouches(); orchard.stop(); })
      }.width('100%')
      Stack() {
        Stack() {
          XComponent({ id: 'ios-display', type: XComponentType.SURFACE, controller: this.phoneScreen })
            .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
          Text('').width('100%').height('100%').id('ios-touch')
            .onTouch((ev: TouchEvent) => { this.sendTouch(ev); })
        }.width(this.panelW).height(this.panelH).backgroundColor(Color.Black)
        if (this.waitingForDesktop) {
          Column() {
            Blank()
            Text('正在等待桌面显示').id('guest-waiting').fontColor('#DAE9E5').fontSize(13)
              .padding({ left: 14, right: 14, top: 9, bottom: 9 }).borderRadius(16)
              .backgroundColor('#99000000').margin({ bottom: 36 })
          }.width('100%').height('100%').hitTestBehavior(HitTestMode.None)
        }
        if (this.havePicture && this.appNote) {
          Column() {
            Blank()
            Text(this.appNote).id('app-fault').fontColor(Color.White).fontSize(13)
              .padding({ left: 14, right: 14, top: 9, bottom: 9 })
              .borderRadius(12).backgroundColor('#E2833227').margin({ bottom: 32 })
          }.width('100%').height('100%').hitTestBehavior(HitTestMode.None)
        }
        if (!this.havePicture) {
          Column({ space: 16 }) {
            LoadingProgress().width(36).height(36).color('#AAECC9')
            Text(this.displayNote).fontSize(14).fontColor('#F3FFFA')
          }.hitTestBehavior(HitTestMode.None)
        }
        if (this.sharing) {
          SharePanel({ onClose: () => { this.sharing = false; } })
        }
      }.width('100%').layoutWeight(1).backgroundColor('#0D1915').borderRadius(16).clip(true)
        .onAreaChange((before: Area, area: Area) => {
          const w = Number(area.width);
          const h = Number(area.height);
          if (w > 0 && h > 0) {
            this.panelW = Math.min(w, h * this.panelSize);
            this.panelH = this.panelW / this.panelSize;
          }
        })
      Text(this.displayNote + '  ·  ' + this.sessionNote).id('panel-state')
        .fontSize(13).fontColor('#37584B').maxLines(2)
    }.width('100%').height('100%').padding({ top: 12, bottom: 12 })
  }

  private volumeLabel(): string {
    if (this.volume === 'installed') return '系统卷已安装';
    if (this.volume === 'diagnostic') return '仅有诊断文件，请安装系统';
    return '等待导入镜像';
  }

  private reportWifi(): void {
    try {
      const powered = wifiManager.isWifiActive();
      const connected = powered && wifiManager.isConnected();
      if (!connected) {
        orchard.wifiStatus(powered ? 1 : 0, 0, 0, 0, 0, 0, 0, -1);
        return;
      }
      const link = wifiManager.getLinkedInfoSync();
      let ip = 0;
      let mask = 0;
      let gateway = 0;
      try {
        const route = wifiManager.getIpInfo();
        ip = route.ipAddress;
        mask = route.netmask;
        gateway = route.gateway;
      } catch {}
      const signal = link.rssi >= -127 && link.rssi < 0 ? link.rssi : 0;
      let level: number = -1;
      if (signal < 0) {
        try {
          level = wifiManager.getSignalLevel(signal, link.band);
        } catch {}
      }
      orchard.wifiStatus(2, signal, Math.max(0, link.frequency), Math.max(0, link.linkSpeed), ip, mask, gateway, level);
    } catch {
      orchard.wifiStatus(-1, 0, 0, 0, 0, 0, 0, -1);
    }
  }

  // The guest receives only a radio family and the measured bar count.
  // Do not request phone numbers, carrier names or subscriber identifiers.
  private signalForSlot(slot: number): number {
    try {
      if (!sim.isSimActiveSync(slot)) return 0;
      const readings = radio.getSignalInformationSync(slot);
      let best: number = 0;
      for (const item of readings) {
        if (item.signalType >= radio.NetworkType.NETWORK_TYPE_GSM &&
            item.signalType <= radio.NetworkType.NETWORK_TYPE_NR && item.signalLevel > 0) {
          best = Math.max(best, item.signalType * 8 + Math.min(4, item.signalLevel));
        }
      }
      return best;
    } catch {
      return 0;
    }
  }

  private reportPhoneStatus(): void {
    this.reportWifi();
    let slots: number = 0;
    try {
      slots = sim.getMaxSimCount();
    } catch {}
    orchard.radioStatus(slots > 0 ? this.signalForSlot(0) : 0, slots > 1 ? this.signalForSlot(1) : 0);
    let zone = '';
    try {
      zone = systemDateTime.getTimezoneSync();
    } catch {}
    try {
      const source = batteryInfo.pluggedType;
      const charge = batteryInfo.chargingStatus;
      const plug = source === batteryInfo.BatteryPluggedType.WIRELESS ? 4 :
        source === batteryInfo.BatteryPluggedType.USB ? 2 : source === batteryInfo.BatteryPluggedType.AC ? 1 : 0;
      const state = charge === batteryInfo.BatteryChargeState.FULL ? 5 :
        charge === batteryInfo.BatteryChargeState.ENABLE ? 2 :
          charge === batteryInfo.BatteryChargeState.DISABLE ? (plug === 0 ? 3 : 4) : 1;
      const voltage = batteryInfo.voltage;
      const current = batteryInfo.nowCurrent;
      orchard.phoneStatus(zone, batteryInfo.batterySOC, state, plug, batteryInfo.isBatteryPresent ? 1 : 0,
        batteryInfo.batteryTemperature, voltage > 100000 ? Math.round(voltage / 1000) : Math.max(0, voltage),
        Math.abs(current) <= 100000 ? current : 0);
    } catch {
      orchard.phoneStatus(zone, -1, 1, 0, 0, 0, 0, 0);
    }
  }

  private async startSession(action: number, lean: boolean = false, graphics: boolean = false): Promise<void> {
    if (this.busy || this.computing || this.phoneAction || this.importing) return;
    const started = systemDateTime.getUptime(systemDateTime.TimeType.ACTIVE, false);
    let firstMs = -1;
    let readyMs = -1;
    let displayMs = -1;
    let capturedAt = -1;
    this.channel = 0;
    this.contacts.clear();
    this.havePicture = false;
    this.waitingForDesktop = false;
    this.sharing = false;
    this.appNote = '';
    this.previousAppFault = 0;
    this.displayNote = '等待显示服务';
    this.sessionId++;
    this.withGraphics = graphics;
    this.canInstall = false;
    this.ipaStage = '';
    if (action === 1) {
      this.reportPhoneStatus();
      this.observeIpa(true);
    }
    this.phoneAction = action;
    this.seconds = 0;
    this.sessionNote = action === 1 ? '正在加载内核' : '正在读取固件';
    const timer = setInterval(() => {
      this.seconds++;
      this.sessionNote = orchard.sessionStatus();
      if (action === 1) {
        if (this.seconds % 10 === 0) this.reportPhoneStatus();
        this.updatePanel();
        // Sample on the device. HDC may disconnect while iOS keeps running.
        // A notification and two frames still need a visual and input check.
        if (this.sessionNote === 'SpringBoard 重新启动中') {
          displayMs = -1;
          readyMs = -1;
          capturedAt = -1;
        }
        if (displayMs < 0) {
          const ms = systemDateTime.getUptime(systemDateTime.TimeType.ACTIVE, false) - started;
          if (firstMs < 0 && this.havePicture) firstMs = ms;
          if (this.sessionNote !== 'SpringBoard 启动完成') {
            readyMs = -1;
          } else if (readyMs < 0) {
            readyMs = ms;
          }
          if (this.canInstall && firstMs >= 0 && readyMs >= 0) {
            displayMs = ms;
            capturedAt = this.seconds;
          }
        }
        // Under boot load hilog may drop the first sample. Repeat its
        // original timestamps once during the 12 s verification window.
        if (capturedAt >= 0 && (this.seconds === capturedAt || this.seconds === capturedAt + 8) && this.canInstall) {
          hilog.info(0x3100, 'OrchardStartup',
            'session=%{public}d firstMs=%{public}d readyMs=%{public}d displayMs=%{public}d',
            this.sessionId, firstMs, readyMs, displayMs);
        }
        this.observeIpa();
      }
    }, 1000);
    try {
      const result: string = await orchard.session(graphics ? 6 : lean ? 4 : action);
      this.sessionNote = result === 'installed' ? '安装完成，可以启动系统' :
        result === 'verified' ? '设备树和系统扩展卷可读' :
        result === 'stopped' ? '已停止' :
        result.startsWith('boot ') ? '来宾已退出 · ' + result.slice(5) : result;
    } catch {
      this.sessionNote = '无法启动原生会话';
    } finally {
      clearInterval(timer);
      if (action === 1) this.clearTouches();
      this.sharing = false;
      this.phoneAction = 0;
      this.volume = orchard.sessionStatus();
    }
  }

  @Builder
  phonePanel() {
    Column({ space: 10 }) {
      Row() {
        Text('iPhone 14  ·  iOS 27.2.1').fontSize(17).fontWeight(FontWeight.Bold).fontColor('#123D34')
        Blank()
        Text('ARM64').fontSize(12).fontColor('#38604F')
      }.width('100%')
      Text(this.volumeLabel() + (this.phoneAction ? '  ·  ' + this.seconds + ' 秒' : ''))
        .fontSize(14).fontColor('#486256')
      if (!this.phoneAction && this.volume === 'installed') {
        Text(this.hasGraphics ? '精简 GPU 支持 Metal 测试。进入桌面后，点「文件」可在鸿蒙与 iOS 应用之间传输文稿。' :
          '建议精简启动。进入桌面后，点「文件」可在鸿蒙与 iOS 应用之间传输文稿。')
          .fontSize(13).lineHeight(19).fontColor('#486256')
      }
      if (this.sessionNote.length) {
        Text(this.sessionNote).fontSize(13).lineHeight(19).fontColor('#294E41').id('session-note')
      }
      if (this.phoneAction) {
        Button('停止').id('stop-volume').height(40).width('100%')
          .backgroundColor('#953C2C').onClick(() => { orchard.stop(); })
      } else {
        Row({ space: 8 }) {
          if (this.volume === 'installed') {
            Button(this.hasGraphics ? '精简 CPU' : '精简启动').id('run-light').height(40).layoutWeight(1).padding(0).fontSize(14)
              .enabled(!this.busy && !this.computing)
              .backgroundColor('#145641').onClick(() => { this.startSession(1, true); })
            if (this.hasGraphics) {
              Button('精简 GPU').id('run-gpu').height(40).layoutWeight(1).padding(0).fontSize(14)
                .enabled(!this.busy && !this.computing)
                .backgroundColor('#DBECE1').fontColor('#123D34').onClick(() => { this.startSession(1, true, true); })
            }
            Button('标准启动').id('run-system').height(40).layoutWeight(1).padding(0).fontSize(14)
              .enabled(!this.busy && !this.computing)
              .backgroundColor('#DBECE1').fontColor('#123D34').onClick(() => { this.startSession(1); })
          } else {
            Button('安装系统').id('install-system').height(40).layoutWeight(1)
              .enabled(!this.busy && !this.computing)
              .backgroundColor('#145641').onClick(() => { this.startSession(2); })
          }
          Button('检查卷').id('probe-volume').height(40).layoutWeight(1).padding(0).fontSize(14)
            .enabled(!this.busy && !this.computing)
            .backgroundColor('#DBECE1').fontColor('#123D34').onClick(() => { this.startSession(3); })
        }.width('100%')
      }
    }.width('100%').padding(16).alignItems(HorizontalAlign.Start)
      .backgroundColor(Color.White).borderRadius(20)
  }

  aboutToAppear(): void {
    this.volume = orchard.sessionStatus();
    this.hasGraphics = orchard.graphicsAvailable();
    this.display.refresh = () => { this.presentFrame(); };
  }

  presentFrame(): void {
    this.painted = false;
    if (!this.answer.length || !this.display.surface.length) return;
    this.painted = orchard.present(this.display.surface);
    this.sampleNote = this.painted ? '双进程画面一致，已核对标准输出和返回值' : '画面提交失败，请重新运行';
  }

  valid(): boolean {
    return /^[0-9]{1,4}$/.test(this.left) && /^[0-9]{1,4}$/.test(this.right);
  }

  async evaluate(): Promise<void> {
    if (this.busy || this.computing || !this.ready || !this.valid()) return;
    this.computing = true;
    this.answer = '';
    this.sampleNote = '正在运行两个工作进程';
    try {
      this.getUIContext().getFocusController().clearFocus();
      const value: number = await orchard.sum(this.left, this.right);
      if (value >= 0) {
        this.answer = value.toString();
        this.sampleNote = '正在连接显示窗口';
        this.presentFrame();
      } else {
        this.sampleNote = value === -1 ? '请输入 0 至 9999 的整数' : '运行失败，请重新检测';
      }
    } catch (_) {
      this.sampleNote = '样本执行出错，请重新检测';
    } finally {
      this.computing = false;
    }
  }

  validName(): boolean {
    return /^[A-Za-z0-9_-]{1,16}$/.test(this.guestName);
  }

  async greet(): Promise<void> {
    if (!this.ready || this.busy || this.computing || !this.validName()) return;
    this.computing = true;
    this.transcript = '';
    try {
      this.getUIContext().getFocusController().clearFocus();
      const output: string = await orchard.hello(this.guestName);
      this.transcript = output.length ? output.trimEnd() : '输出核对失败，请重新检测';
    } catch (_) {
      this.transcript = '程序执行出错，请重新检测';
    } finally {
      this.computing = false;
    }
  }

  async check(): Promise<void> {
    if (this.busy || this.computing || this.phoneAction) return;
    this.busy = true;
    this.showingHello = false;
    this.transcript = '';
    this.ready = false;
    this.hasRuntime = false;
    this.expanded = false;
    this.rows = [];
    this.answer = '';
    this.sampleNote = '正在检查运行环境';
    this.status = '正在检测手机';
    this.note = '';
    try {
      const raw: string = await orchard.run();
      const items = raw.trim().split('\n').map((line: string) => new Result(line))
        .filter((r: Result) => r.key !== 'start' && r.key !== 'end');
      const control = (r: Result): boolean => r.state === 'fail' &&
        ((r.key === 'child' && r.detail === 'NCP=16010004') ||
          (r.key === 'address' && r.detail === 'errno=17'));
      const passed = (key: string): boolean =>
        items.filter((r: Result) => r.key === key && r.state === 'ok').length === 1;
      const optional: string[] = ['nativemap', 'honguo', 'support', 'library', 'socket', 'child', 'address', 'transport',
        'worker', 'capacity', 'pac', 'seccomp'];
      const noImage = items.some((r: Result) => r.key === 'runtime' && r.state === 'info' && r.detail === 'absent');
      if (noImage) optional.push(...runtimeKeys);
      const required = Array.from(labels.keys()).filter((key: string) => !optional.includes(key));
      const verified = required.filter(passed).length;
      const controls = items.filter(control);
      const issues = items.filter((r: Result) => r.state === 'fail' && !control(r));
      const host = passed('library') && controls.some((r: Result) => r.key === 'child');
      const child = passed('child') && passed('transport');
      const conflict = controls.some((r: Result) => r.key === 'address');
      this.ready = issues.length === 0 && verified === required.length &&
        (host || child) && (conflict || passed('address'));
      this.hasRuntime = this.ready && !noImage;
      this.status = this.ready ? `${verified} 项必检通过` : `${verified} / ${required.length} 项通过，请查看明细`;
      this.note = (host ? 'AbilityKit 子进程不可用。' : '') +
        (conflict ? '原定 92 GiB 地址区间有冲突。' : '') +
        (this.ready ? (noImage ? '已验证 POSIX 进程复制和 68 GiB 连续虚拟地址预留。' :
          'ARM64 样本返回 42。系统启动进度请看上方会话。') : '');
      controls.forEach((r: Result) => { r.state = 'control'; });
      const passedRows = items.filter((r: Result) => r.state === 'ok' || r.state === 'info');
      this.rows = issues.concat(passedRows.filter((r: Result) => runtimeKeys.includes(r.key)),
        controls, passedRows.filter((r: Result) => !runtimeKeys.includes(r.key)));
      this.expanded = !this.ready;
      this.sampleNote = this.ready ? '' : '检查未通过，暂不能运行样本';
    } catch (_) {
      this.status = '检测未完成，请重试';
      this.sampleNote = '检测未完成';
    } finally {
      this.busy = false;
    }
    if (this.ready) await this.evaluate();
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
      Text(r.state === 'ok' ? '通过' : r.state === 'fail' ? '未通过' : r.state === 'control' ? '对照' : '参考')
        .fontSize(13).fontColor(r.state === 'fail' ? '#A5361F' : '#405C54')
    }.padding({ top: 14, bottom: 14 }).width('100%')
  }

  @Builder
  operand(first: boolean) {
    TextInput({ text: first ? this.left : this.right, placeholder: '0–9999' })
      .id(first ? 'operand-left' : 'operand-right')
      .type(InputType.Number).inputFilter('[0-9]').maxLength(5)
      .fontSize(21).fontWeight(FontWeight.Medium).fontColor('#103832')
      .placeholderFont({ size: 14 }).placeholderColor('#63766F')
      .padding({ left: 4, right: 4 }).textAlign(TextAlign.Center)
      .layoutWeight(1).height(52).borderRadius(13).backgroundColor('#F6FAF4')
      .enabled(this.ready && !this.computing)
      .onChange((value: string) => {
        // Recreating the tab can re-emit the current text without an edit.
        if (value === (first ? this.left : this.right)) return;
        if (first) this.left = value;
        else this.right = value;
        this.answer = '';
        this.sampleNote = this.valid() ? '点击运行样本，查看新的返回值' : '每个数可输入 1 至 4 位数字';
      })
      .onSubmit(() => { this.evaluate(); })
  }

  @Builder
  switcher(hello: boolean) {
    Button(hello ? '上游 hello.c' : '加法绘图')
      .id(hello ? 'mode-hello' : 'mode-sum').layoutWeight(1).height(36)
      .fontSize(15).fontWeight(FontWeight.Medium)
      .backgroundColor(this.showingHello === hello ? '#F5FAF5' : Color.Transparent)
      .fontColor(this.showingHello === hello ? '#123D34' : '#CBE7D6')
      .enabled(!this.computing && !this.busy)
      .onClick(() => {
        if (this.showingHello === hello) return;
        this.getUIContext().getFocusController().clearFocus();
        this.showingHello = hello;
        if (hello && !this.transcript.length) this.greet();
      })
  }

  @Builder
  terminal() {
    Column({ space: 12 }) {
      Row({ space: 12 }) {
        Text('程序名').fontSize(15).fontColor('#D4E9DD')
        TextInput({ text: this.guestName, placeholder: '1 至 16 个字符' })
          .id('hello-name').maxLength(16).inputFilter('[A-Za-z0-9_-]')
          .fontSize(17).fontColor('#123D34').backgroundColor('#F6FAF4')
          .layoutWeight(1).height(42).borderRadius(12).enabled(this.ready && !this.computing)
          .onChange((value: string) => {
            if (value === this.guestName) return;
            this.guestName = value;
            this.transcript = '';
          })
          .onSubmit(() => { this.greet(); })
      }.width('100%')
      Text(this.transcript.length ? this.transcript :
        this.computing ? '正在读取标准输出…' : '可输入字母、数字、短横线和下划线')
        .id('hello-output').fontFamily('monospace').fontSize(13).lineHeight(20)
        .fontColor('#D4FF97').backgroundColor('#092C25').width('100%').borderRadius(12)
        .padding(12).copyOption(CopyOptions.LocalDevice)
      Text(this.hasRuntime ? '共享缓存提供 getpid 和 write。printf 由工程提供。' :
        '未导入固件。当前使用内置服务和自编 printf。')
        .fontSize(13).lineHeight(20).fontColor('#D4E9DD')
      Button(this.computing ? '正在运行…' : '运行 hello.c')
        .id('hello-run').enabled(this.ready && this.validName() && !this.computing)
        .onClick(() => { this.greet(); })
        .backgroundColor('#C6F58F').fontColor('#133D33').height(46).width('100%')
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  sample() {
    Column({ space: 16 }) {
      Row({ space: 4 }) {
        this.switcher(false)
        this.switcher(true)
      }.width('100%').padding(4).borderRadius(24).backgroundColor('#0A2E27')
      if (this.showingHello) {
        this.terminal()
      } else {
        this.calculator()
      }
    }.width('100%').alignItems(HorizontalAlign.Start).padding(19).borderRadius(22).backgroundColor('#123D34')
  }

  @Builder
  metric(value: string, name: string) {
    Column({ space: 4 }) {
      Text(value).fontSize(18).fontWeight(FontWeight.Bold).fontColor('#133D33')
      Text(name).fontSize(12).fontColor('#496659')
    }.layoutWeight(1)
  }

  @Builder
  runtimeSummary() {
    Column({ space: 15 }) {
      Row() {
        Text('动态链接与共享缓存').fontSize(16).fontWeight(FontWeight.Bold).fontColor('#123D34')
        Blank()
        Text('24B156').fontSize(12).fontColor('#376954')
      }.width('100%')
      Row() {
        this.metric('82', '缓存文件')
        Divider().vertical(true).height(31).color('#CADFD4')
        this.metric('4,766', '镜像索引')
        Divider().vertical(true).height(31).color('#CADFD4')
        this.metric('707 / 707', '已解析导入')
      }.width('100%')
    }.id('runtime-summary').backgroundColor('#E5F1E9').width('100%').padding(16).borderRadius(18)
  }

  @Builder
  calculator() {
    Column({ space: 16 }) {
      Row({ space: 8 }) {
        this.operand(true)
        Text('+').fontSize(22).fontColor('#D1EEE0')
        this.operand(false)
        Text('=').fontSize(22).fontColor('#D1EEE0')
        Stack() {
          XComponent({ id: 'orchard-frame', type: XComponentType.TEXTURE, controller: this.display })
            .id('guest-answer').width('100%').aspectRatio(272 / 96)
            .opacity(this.answer.length && this.painted ? 1 : 0)
            .accessibilityText(this.answer)
          if (!this.answer.length || !this.painted) {
            Text('—').fontSize(24).fontColor('#D4FF97')
          }
        }.layoutWeight(1.45).height(52)
      }.width('100%')
      Text(this.sampleNote).fontSize(13).lineHeight(20).fontColor('#D4E9DD')
      Button(this.computing ? '正在运行…' : '运行样本')
        .id('guest-run').enabled(this.ready && this.valid() && !this.computing)
        .onClick(() => { this.evaluate(); })
        .backgroundColor('#C6F58F').fontColor('#133D33').height(46).width('100%')
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  build() {
    Column() {
      if (this.phoneAction === 1) {
        this.liveScreen()
      } else {
      Scroll() {
        Column({ space: 18 }) {
          Row() {
            Text('果园实验室').fontColor('#133D33').fontSize(26).fontWeight(FontWeight.Bold)
            Blank()
            Text('P28').fontColor('#286954').fontSize(14).fontWeight(FontWeight.Medium)
          }.width('100%')
          Text(`${deviceInfo.productModel}  ·  HarmonyOS API ${deviceInfo.sdkApiVersion}  ·  原生 HAP`)
            .fontSize(14).fontColor('#536963')
          this.phonePanel()
          if (this.phoneAction === 0 && (this.ready || this.busy)) {
            this.sample()
          }
          if (this.hasRuntime) {
            this.runtimeSummary()
          }
          if (!this.status.length) {
            if (this.volume === 'installed' && !this.phoneAction) {
              Column({ space: 8 }) {
                Text('操作提示').fontSize(16).fontWeight(FontWeight.Medium).fontColor('#133D33')
                Text('首次启动可能需要几分钟。看到苹果标志后，请继续等待主屏幕出现。')
                  .fontSize(14).lineHeight(22).fontColor('#465F57')
                Text('从来宾画面底部向上滑动可回到主屏幕。点击右上角的停止可结束会话，保留系统和数据。')
                  .fontSize(14).lineHeight(22).fontColor('#465F57')
              }.width('100%').alignItems(HorizontalAlign.Start)
                .padding(16).backgroundColor('#E5F1E9').borderRadius(18)
            }
          } else {
            Column({ space: 10 }) {
              Row({ space: 10 }) {
                Row().width(9).height(9).borderRadius(5)
                  .backgroundColor(this.ready ? '#128561' : this.busy ? '#758787' : '#B6442A')
                Text(this.status).fontSize(18).fontWeight(FontWeight.Bold).fontColor('#163E34')
              }.width('100%')
              if (this.note.length > 0) {
                Text(this.note).fontSize(14).lineHeight(22).fontColor('#465F57')
              }
              if (this.rows.length > 0) {
                Divider().color('#E2ECE6')
                Button(this.expanded ? '收起检测明细' : '展开检测明细')
                  .type(ButtonType.Normal).fontColor('#14654A').height(38).width('100%')
                  .backgroundColor(Color.Transparent).onClick(() => { this.expanded = !this.expanded; })
              }
              if (this.expanded) {
                Column() {
                  ForEach(this.rows, (r: Result, i: number) => {
                    if (i > 0) {
                      Divider().color('#E3EBE6')
                    }
                    this.row(r)
                  }, (r: Result) => r.key + r.detail)
                }
              }
            }.width('100%').alignItems(HorizontalAlign.Start).backgroundColor(Color.White)
              .borderRadius(20).padding({ left: 18, right: 18, top: 18, bottom: 10 })
          }
          Text('系统直接运行 ARM64 代码。诊断按需运行，包含解释器测试和独立样本。')
            .fontSize(13).lineHeight(21).fontColor('#536963')
        }.width('100%').alignItems(HorizontalAlign.Start).padding({ top: 22, bottom: 16 })
      }.layoutWeight(1).scrollBar(BarState.Off)
      Button(this.busy ? '检测中…' : this.rows.length ? '重新检测' : '运行诊断').id('run-check')
        .onClick(() => { this.check(); }).enabled(!this.busy && !this.computing && this.phoneAction === 0)
        .backgroundColor('#DBECE1').fontColor('#123D34').height(48).width('100%').margin({ top: 8, bottom: 16 })
      }
    }.padding({ left: 20, right: 20 }).width('100%').height('100%').backgroundColor('#F4F7F3')
  }
}
