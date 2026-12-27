import { tr } from './Localization';
import { deviceInfo, pasteboard } from '@kit.BasicServicesKit';
import { MobileStore } from './MobileStore';
import bridge from 'libcrossdesk.so';

export interface ClipDevice { key: string; name: string; linked: boolean; }
export interface ClipNearby { instance: string; name: string; }
export interface ClipText { id: string; device: string; text: string; ready: boolean; }
export interface ClipPairing { open: boolean; nearby: ClipNearby[]; peer: string; digits: string; confirmed: boolean; }
interface ClipSnapshot { running: boolean; devices: ClipDevice[]; items: ClipText[]; sent: number; pairing: ClipPairing; }
interface ClipCommand { op: string; seed?: string; folder?: string; name?: string; text?: string; open?: boolean; target?: string; nearby?: boolean; same?: boolean; key?: string; }

@Observed
export class ClipboardState {
  enabled: boolean = false;
  running: boolean = false;
  devices: ClipDevice[] = [];
  items: ClipText[] = [];
  pairing: ClipPairing = { open: false, nearby: [], peer: '', digits: '', confirmed: false };
}

/**
 * Texts between this phone and paired computers, while the app is open.
 *
 * Reading the clipboard needs a permission that only a few apps get, so the
 * user taps the system's paste button for every text that is sent. What arrives
 * stays in a list, and is copied from there.
 */
export class ClipboardSync {
  readonly state: ClipboardState = new ClipboardState();
  private running: boolean = false;
  private starting: boolean = false;
  private sent: number = 0;
  private store: MobileStore;
  private toast: (text: string) => void;
  constructor(store: MobileStore, toast: (text: string) => void) {
    this.store = store; this.toast = toast;
    this.state.enabled = store.flag('clipboardSync');
  }
  private send(command: ClipCommand): void { bridge.mobileClipCommand(JSON.stringify(command)); }

  setEnabled(enabled: boolean): void {
    this.store.put('clipboardSync', enabled); this.state.enabled = enabled;
    if (enabled) { this.resume(); } else { this.stop(); }
  }
  /** Consent to use the network has been given and the app is in front. */
  async resume(): Promise<void> {
    if (!this.state.enabled || this.starting) return;
    if (this.running) { this.send({ op: 'foreground' }); return; }
    this.starting = true;
    try {
      const seed = await this.store.trustKey();
      if (!this.state.enabled) return;
      this.running = true; this.sent = 0;
      this.send({ op: 'start', seed: seed, folder: `${this.store.directory}/clipboard`, name: deviceInfo.marketName || 'HarmonyOS' });
    } catch { this.toast(tr("安全存储不可用，请解锁设备后重试")); }
    finally { this.starting = false; }
  }
  background(): void { if (this.running) this.send({ op: 'background' }); }
  stop(): void {
    if (!this.running) return;
    this.running = false; this.send({ op: 'stop' }); this.poll();
  }
  poll(): void {
    if (!this.running && !this.state.running) return;
    const text = bridge.mobileClipPoll();
    if (!text) return;
    const now = JSON.parse(text) as ClipSnapshot;
    this.state.running = now.running; this.state.devices = now.devices; this.state.items = now.items; this.state.pairing = now.pairing;
    if (now.sent > this.sent) this.toast(tr("已发送到你的设备"));
    this.sent = now.sent;
  }

  /** After a tap on the system's paste button. */
  async sendClipboard(): Promise<void> {
    try {
      const data = await pasteboard.getSystemPasteboard().getData();
      const text = data.getPrimaryText();
      if (!text) { this.toast(tr("剪贴板中没有文本")); return; }
      if (!this.state.devices.some((device: ClipDevice) => device.linked)) { this.toast(tr("没有已连接的设备")); return; }
      this.send({ op: 'send', text: text });
    } catch { this.toast(tr("无法访问剪贴板，请重试。")); }
  }
  async copy(item: ClipText): Promise<void> {
    try {
      await pasteboard.getSystemPasteboard().setData(pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, item.text));
      this.toast(tr("已复制到剪贴板"));
    } catch { this.toast(tr("复制失败，请重试")); }
  }
  setPairing(open: boolean): void { if (this.running) this.send({ op: 'pairing', open: open }); }
  pair(device: ClipNearby): void { this.send({ op: 'pair', target: device.instance, nearby: true }); }
  /** For a device that cannot be found, with or without a port. */
  pairAddress(address: string): void { if (address.trim()) this.send({ op: 'pair', target: address.trim() }); }
  confirm(same: boolean): void { this.send({ op: 'confirm', same: same }); }
  unpair(key: string): void { this.send({ op: 'unpair', key: key }); }
}
