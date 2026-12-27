// The translation built into macOS. It runs on this computer; only its languages are
// downloaded, once and after the system has asked the user.
import AppKit
import Foundation
import NaturalLanguage
import SwiftUI
import Translation

// The numbers of SystemTranslationResult.
private let done: Int32 = 0
private let missing: Int32 = 1
private let notDownloaded: Int32 = 2
private let unsupported: Int32 = 3
private let failed: Int32 = 4

typealias Answer = @convention(c) (UnsafeMutableRawPointer, Int32, UnsafePointer<CChar>?) -> Void

// Codes such as zh-CN, as the rest of YunDesk uses them.
private func language(_ code: String) -> Locale.Language {
    switch code {
    case "zh-CN": return Locale.Language(identifier: "zh-Hans")
    case "zh-TW": return Locale.Language(identifier: "zh-Hant")
    default: return Locale.Language(identifier: code)
    }
}

@available(macOS 26.0, *)
private func translate(_ text: String, to target: Locale.Language) async -> (Int32, String) {
    let recognizer = NLLanguageRecognizer()
    recognizer.processString(text)
    guard let found = recognizer.dominantLanguage else { return (done, text) }
    let source = Locale.Language(identifier: found.rawValue)
    if source.languageCode == target.languageCode && source.script == target.script { return (done, text) }

    switch await LanguageAvailability().status(from: source, to: target) {
    case .installed: break
    case .supported: return (notDownloaded, "")
    default: return (unsupported, "")
    }
    var lines = text.components(separatedBy: "\n")
    let requests = lines.enumerated().compactMap { index, line in
        line.trimmingCharacters(in: .whitespaces).isEmpty
            ? nil : TranslationSession.Request(sourceText: line, clientIdentifier: String(index))
    }
    do {
        let session = TranslationSession(installedSource: source, target: target)
        for response in try await session.translations(from: requests) {
            if let id = response.clientIdentifier, let index = Int(id), lines.indices.contains(index) {
                lines[index] = response.targetText.replacingOccurrences(of: "\n", with: " ")
            }
        }
        return (done, lines.joined(separator: "\n"))
    } catch {
        return (failed, "")
    }
}

@_cdecl("YunDeskSystemTranslationAvailable")
public func systemTranslationAvailable() -> Bool {
    if #available(macOS 26.0, *) { return true }
    return false
}

// `answer` is called once, on the main thread, with the context.
@_cdecl("YunDeskSystemTranslate")
public func systemTranslate(_ text: UnsafePointer<CChar>, _ target: UnsafePointer<CChar>,
                            _ context: UnsafeMutableRawPointer,
                            _ answer: @escaping @convention(c) (UnsafeMutableRawPointer, Int32, UnsafePointer<CChar>?) -> Void) {
    let text = String(cString: text)
    let target = language(String(cString: target))
    let context = UInt(bitPattern: context)
    Task.detached {
        var result: (Int32, String) = (missing, "")
        if #available(macOS 26.0, *) { result = await translate(text, to: target) }
        let (status, translated) = result
        await MainActor.run {
            translated.withCString { answer(UnsafeMutableRawPointer(bitPattern: context)!, status, $0) }
        }
    }
}

// The system asks for a download only from a window with SwiftUI.
@available(macOS 26.0, *)
private struct Downloader: View {
    let message: String
    let finished: (Bool) -> Void
    let configuration = TranslationSession.Configuration(
        source: Locale.Language(identifier: "zh-Hans"), target: Locale.Language(identifier: "en"))

    var body: some View {
        HStack(spacing: 12) {
            ProgressView().controlSize(.small)
            Text(message).font(.system(size: 13))
        }
        .padding(24)
        .frame(minWidth: 360)
        .translationTask(configuration) { session in
            do {
                try await session.prepareTranslation()
                finished(true)
            } catch {
                finished(false)
            }
        }
    }
}

@MainActor private var window: NSWindow?

@_cdecl("YunDeskDownloadSystemLanguages")
public func downloadSystemLanguages(_ message: UnsafePointer<CChar>, _ context: UnsafeMutableRawPointer,
                                    _ answer: @escaping @convention(c) (UnsafeMutableRawPointer, Int32, UnsafePointer<CChar>?) -> Void) {
    let message = String(cString: message)
    let context = UInt(bitPattern: context)
    MainActor.assumeIsolated {
        guard #available(macOS 26.0, *), window == nil else {
            answer(UnsafeMutableRawPointer(bitPattern: context)!, failed, nil)
            return
        }
        var answered = false
        let finish: (Bool) -> Void = { good in
            DispatchQueue.main.async {
                if answered { return }
                answered = true
                window?.close()
                window = nil
                answer(UnsafeMutableRawPointer(bitPattern: context)!, good ? done : failed, nil)
            }
        }
        let shown = NSWindow(contentViewController: NSHostingController(rootView: Downloader(message: message, finished: finish)))
        shown.title = "YunDesk"
        shown.styleMask = [.titled, .closable]
        shown.isReleasedWhenClosed = false
        shown.center()
        NotificationCenter.default.addObserver(forName: NSWindow.willCloseNotification, object: shown, queue: .main) { _ in
            finish(false)
        }
        window = shown
        NSApp.activate()
        shown.makeKeyAndOrderFront(nil)
    }
}
