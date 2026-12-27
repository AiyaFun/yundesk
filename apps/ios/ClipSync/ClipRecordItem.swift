import Foundation

extension ClipRecord {
    init(item: ClipItem, device: String, fetching: Bool, now: Date) {
        self.init(id: item.identifier,
                  kind: item.kind == .text ? .text : item.kind == .image ? .image : .files,
                  device: device, arrived: now)
        mime = item.mime
        size = item.size
        count = Int(item.count)
        width = Int(item.width)
        height = Int(item.height)
        durationMs = item.durationMs
        names = item.names
        previewText = item.previewText
        thumbnail = item.thumbnail
        state = fetching ? .receiving : .waiting
    }
}

extension ClipSyncConfiguration {
    convenience init(options: ClipSyncOptions, store: ClipSyncStore, deviceName: String) {
        self.init()
        self.deviceName = deviceName
        inbox = store.inbox
        savedDevices = store.loadDevices()
        text = options.text
        images = options.images
        files = options.files
    }
}
