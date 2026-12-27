import { tr } from './Localization';
import { ClipboardState, ClipboardSync, ClipDevice, ClipNearby, ClipText } from './ClipboardSync';
import { MobileTheme } from './MobileWidgets';

@Component
export struct ClipboardPage {
  @ObjectLink state: ClipboardState;
  sync?: ClipboardSync;
  @State private address: string = '';
  aboutToDisappear(): void { this.sync?.setPairing(false); }

  @Builder
  Title(label: string) {
    Text(label).fontSize(13).fontColor(MobileTheme.secondary).width('100%').padding({ left: 16, top: 16, bottom: 8 })
  }
  @Builder
  Link(label: string, action: () => void, danger: boolean = false) {
    Button(label, { type: ButtonType.Normal }).fontSize(15).fontColor(danger ? MobileTheme.red : MobileTheme.blue)
      .backgroundColor(Color.Transparent).height(40).padding({ left: 8, right: 8 }).onClick(action)
  }
  @Builder
  Rule() { Divider().strokeWidth(0.5).color(MobileTheme.line) }

  @Builder
  Devices() {
    this.Title(tr("我的设备"))
    Column() {
      ForEach(this.state.devices, (device: ClipDevice) => {
        Row({ space: 8 }) {
          Column({ space: 2 }) {
            Text(device.name || 'YunDesk').fontSize(16).fontColor(MobileTheme.ink)
            Text(device.linked ? tr("已连接") : tr("未找到，可能不在同一网络")).fontSize(13)
              .fontColor(device.linked ? MobileTheme.green : MobileTheme.secondary)
          }.alignItems(HorizontalAlign.Start).layoutWeight(1)
          this.Link(tr("解除配对"), () => this.sync?.unpair(device.key), true)
        }.width('100%').padding({ left: 16, right: 8, top: 10, bottom: 10 })
        this.Rule()
      }, (device: ClipDevice) => device.key + device.name + device.linked)
      if (this.state.pairing.digits) {
        Column({ space: 14 }) {
          Text(this.state.pairing.peer).fontSize(16).fontWeight(600).fontColor(MobileTheme.ink)
          Text(this.state.pairing.digits.replace(/^(.{3})/, '$1 ')).fontSize(38).fontWeight(700).fontColor(MobileTheme.ink)
          if (this.state.pairing.confirmed) {
            Text(tr("等待对方确认…")).fontSize(14).fontColor(MobileTheme.secondary)
          } else {
            Text(tr("两台设备显示的数字一样吗？")).fontSize(14).fontColor(MobileTheme.secondary)
            Row({ space: 24 }) {
              this.Link(tr("不一样"), () => this.sync?.confirm(false), true)
              this.Link(tr("一样"), () => this.sync?.confirm(true))
            }
          }
        }.width('100%').padding(16)
      } else if (this.state.pairing.open) {
        ForEach(this.state.pairing.nearby, (device: ClipNearby) => {
          Row() { this.Link(device.name || 'YunDesk', () => this.sync?.pair(device)) }.width('100%').padding({ left: 8 })
        }, (device: ClipNearby) => device.instance + device.name)
        Text(tr("正在查找附近的设备…")).fontSize(14).fontColor(MobileTheme.secondary).width('100%').padding({ left: 16, right: 16, top: 12 })
        Row({ space: 8 }) {
          TextInput({ text: this.address, placeholder: '192.168.1.5' }).fontSize(15).height(44).layoutWeight(1)
            .backgroundColor(MobileTheme.background).borderRadius(12).onChange((value: string) => this.address = value)
          this.Link(tr("添加"), () => this.sync?.pairAddress(this.address))
        }.width('100%').padding({ left: 16, right: 8, top: 12, bottom: 12 })
      } else {
        Row() { this.Link(tr("配对新设备"), () => this.sync?.setPairing(true)) }.width('100%').padding({ left: 8, top: 4, bottom: 4 })
      }
    }.width('100%').backgroundColor(Color.White).borderRadius(26).clip(true).border({ width: 0.5, color: MobileTheme.line })
    if (this.state.pairing.open && !this.state.pairing.digits) {
      Text(tr("在对方设备上也打开这里并点“配对新设备”，然后在下面选择它。")).fontSize(12).lineHeight(18)
        .fontColor(MobileTheme.secondary).width('100%').padding({ left: 16, right: 16, top: 8 })
    }
  }
  @Builder
  Received() {
    this.Title(tr("最近收到"))
    Column() {
      if (!this.state.items.length) {
        Text(tr("还没有收到内容")).fontSize(15).fontColor(MobileTheme.secondary).width('100%').padding(16)
      }
      ForEach(this.state.items, (item: ClipText) => {
        Row({ space: 8 }) {
          Column({ space: 2 }) {
            Text(item.text).fontSize(15).fontColor(MobileTheme.ink).maxLines(4).textOverflow({ overflow: TextOverflow.Ellipsis })
            Text(tr("来自 {0}", [item.device || 'YunDesk'])).fontSize(12).fontColor(MobileTheme.secondary)
          }.alignItems(HorizontalAlign.Start).layoutWeight(1)
          if (item.ready) { this.Link(tr("复制"), () => { this.sync?.copy(item); }) }
        }.width('100%').padding({ left: 16, right: 8, top: 10, bottom: 10 })
        this.Rule()
      }, (item: ClipText) => item.id + item.ready)
    }.width('100%').backgroundColor(Color.White).borderRadius(26).clip(true).border({ width: 0.5, color: MobileTheme.line })
  }

  build() {
    Column() {
      Column() {
        Row() {
          Text(tr("在我的设备之间共用剪贴板")).fontSize(16).fontColor(MobileTheme.ink).layoutWeight(1)
          Toggle({ type: ToggleType.Switch, isOn: this.state.enabled }).selectedColor(MobileTheme.green)
            .onChange((value: boolean) => { if (value !== this.state.enabled) this.sync?.setEnabled(value); })
            .accessibilityText(tr("在我的设备之间共用剪贴板"))
        }.width('100%').padding({ left: 16, right: 16, top: 12, bottom: 12 })
        if (this.state.enabled) {
          this.Rule()
          Row() {
            Text(tr("发送剪贴板到电脑")).fontSize(16).fontColor(MobileTheme.ink).layoutWeight(1)
            // A tap on this button is the user's permission to read the clipboard once.
            PasteButton().onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
              if (result === PasteButtonOnClickResult.SUCCESS) this.sync?.sendClipboard();
            })
          }.width('100%').padding({ left: 16, right: 16, top: 12, bottom: 12 })
        }
      }.width('100%').backgroundColor(Color.White).borderRadius(26).clip(true).border({ width: 0.5, color: MobileTheme.line })
      Text(tr("应用打开时，和已配对的电脑互传文字。点系统的粘贴按钮发出，收到的留在下面，点“复制”后使用。")).fontSize(12).lineHeight(18)
        .fontColor(MobileTheme.secondary).width('100%').padding({ left: 16, right: 16, top: 8 })
      if (this.state.enabled) {
        this.Devices()
        this.Received()
      }
    }.width('100%').padding({ bottom: 24 })
  }
}
