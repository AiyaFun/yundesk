import Foundation
import UniformTypeIdentifiers

// Gets files out of the clipboard or a share sheet without reading them into
// memory. Where the system allows it they are used in place; otherwise it hands
// over a temporary copy, which is moved, not copied once more.
enum ClipFileLoader {
    // The format that the item was made in: the first one that is a file.
    static func type(among types: [String]) -> String? {
        let known = types.compactMap { name in UTType(name).map { (name, $0) } }
            .filter { !$0.0.hasPrefix("dyn.") && !$0.1.conforms(to: .url) }
        let media = known.first { $0.1.conforms(to: .image) || $0.1.conforms(to: .audiovisualContent) }
        return (media ?? known.first { $0.1.conforms(to: .data) || $0.1.conforms(to: .directory) })?.0
    }

    // `completion` runs on the main queue, with the files in their order.
    static func load(_ providers: [NSItemProvider], into folder: URL, completion: @escaping ([URL]) -> Void) {
        // Hundreds of photos may be shared at once. A sheet that asks for all of
        // them together is ended for the memory it takes.
        load(ArraySlice(providers), into: folder, found: [], completion: completion)
    }
    private static let together = 4
    private static func load(_ rest: ArraySlice<NSItemProvider>, into folder: URL, found: [URL],
                             completion: @escaping ([URL]) -> Void) {
        guard !rest.isEmpty else { return completion(found) }
        batch(rest.prefix(together), into: folder) { files in
            load(rest.dropFirst(together), into: folder, found: found + files, completion: completion)
        }
    }
    private static func batch(_ providers: ArraySlice<NSItemProvider>, into folder: URL,
                              completion: @escaping ([URL]) -> Void) {
        let group = DispatchGroup()
        let lock = NSLock()
        var found: [Int: URL] = [:]
        for (index, provider) in zip(providers.indices, providers) {
            guard let type = type(among: provider.registeredTypeIdentifiers) else {
                // Some apps share nothing but the address of a file.
                guard provider.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) else { continue }
                group.enter()
                _ = provider.loadObject(ofClass: URL.self) { url, _ in
                    defer { group.leave() }
                    guard let url, url.isFileURL else { return }
                    _ = url.startAccessingSecurityScopedResource()
                    lock.lock()
                    found[index] = url
                    lock.unlock()
                }
                continue
            }
            let suggested = provider.suggestedName
            group.enter()
            provider.loadInPlaceFileRepresentation(forTypeIdentifier: type) { url, inPlace, _ in
                defer { group.leave() }
                guard let url else { return }
                let file: URL?
                if inPlace {
                    // Held until this process ends: a computer may ask for it later.
                    _ = url.startAccessingSecurityScopedResource()
                    file = url
                } else {
                    file = keep(url, as: name(suggested, for: url, type: type), in: folder.appendingPathComponent(String(index)))
                }
                lock.lock()
                found[index] = file
                lock.unlock()
            }
        }
        group.notify(queue: .main) { completion(found.sorted { $0.key < $1.key }.map(\.value)) }
    }

    // The temporary copy is gone as soon as the callback returns.
    static func keep(_ url: URL, as name: String, in folder: URL) -> URL? {
        let target = folder.appendingPathComponent(name)
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            do { try FileManager.default.moveItem(at: url, to: target) } catch {
                // Not ours to move, for example on another volume.
                try FileManager.default.copyItem(at: url, to: target)
            }
            return target
        } catch {
            return nil
        }
    }
    // "IMG_0001" becomes "IMG_0001.HEIC".
    static func name(_ suggested: String?, for url: URL, type: String) -> String {
        let own = url.lastPathComponent
        guard let suggested = suggested?.replacingOccurrences(of: "/", with: "-"), !suggested.isEmpty else { return own }
        guard (suggested as NSString).pathExtension.isEmpty else { return suggested }
        let suffix = url.pathExtension.isEmpty ? UTType(type)?.preferredFilenameExtension ?? "" : url.pathExtension
        return suffix.isEmpty ? suggested : suggested + "." + suffix
    }
}
