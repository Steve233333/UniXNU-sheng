// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal Sheng launch shell for the unmodified OPPO Pad Mini keyboard core.

import AppKit
import Foundation

@available(macOS 26.0, *)
@MainActor
final class ShengKeyboardDiagnosticHUD {
    private let panel: OPDNonActivatingPanel
    private let label: NSTextField
    private let lockScreenSpace = OPDLockScreenSpace()
    private var lockScreenRaised = false

    init() {
        panel = OPDNonActivatingPanel(
            contentRect: NSRect(x: 0, y: 0, width: 560, height: 30),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = false
        panel.hidesOnDeactivate = false
        panel.ignoresMouseEvents = true
        panel.canBecomeVisibleWithoutLogin = true
        panel.level = NSWindow.Level(
            rawValue: Int(CGWindowLevelForKey(.assistiveTechHighWindow)) + 3
        )
        panel.collectionBehavior = [
            .canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle,
        ]
        let container = NSView(frame: NSRect(x: 0, y: 0, width: 560, height: 30))
        container.wantsLayer = true
        container.layer?.backgroundColor = NSColor.black.withAlphaComponent(0.72).cgColor
        container.layer?.cornerRadius = 8
        label = NSTextField(labelWithString: "HID waiting")
        label.frame = NSRect(x: 10, y: 5, width: 540, height: 20)
        label.alignment = .center
        label.font = NSFont.monospacedSystemFont(ofSize: 12.5, weight: .semibold)
        label.textColor = .white
        label.lineBreakMode = .byTruncatingTail
        container.addSubview(label)
        panel.contentView = container
    }

    func update(text: String, lockScreenActive: Bool) {
        label.stringValue = text
        let screen = NSScreen.main ?? NSScreen.screens.first
        let sf = screen?.frame ?? NSRect(x: 0, y: 0, width: 1600, height: 900)
        let width = min(640, max(300, sf.width - 24))
        panel.setFrame(
            NSRect(x: round(sf.midX - width * 0.5), y: round(sf.maxY - 42),
                   width: width, height: 30),
            display: false
        )
        label.frame = NSRect(x: 10, y: 5, width: width - 20, height: 20)
        if lockScreenActive {
            if !lockScreenRaised {
                lockScreenRaised = lockScreenSpace.raise([panel])
            }
            panel.orderFrontRegardless()
        } else {
            if lockScreenRaised {
                lockScreenSpace.lower()
                lockScreenRaised = false
            }
            panel.orderFrontRegardless()
        }
    }
}

@available(macOS 26.0, *)
@MainActor
final class ShengKeyboardAppDelegate: NSObject, NSApplicationDelegate {
    private let isLoginWindowSession = geteuid() < 500
    private var bridge: OPDTouchBridge?
    private var keyboard: OPDKeyboardController?
    private var focusMonitor: OPDFocusMonitor?
    private var lockScreenCoordinator: OPDLockScreenCoordinator?
    private var statusItem: NSStatusItem?
    private var observers: [NSObjectProtocol] = []
    private var diagnosticHUD: ShengKeyboardDiagnosticHUD?
    private var diagnosticTimer: Timer?

    func applicationDidFinishLaunching(_ notification: Notification) {
        _ = notification
        let bridge = OPDTouchBridge()
        let keyboard = OPDKeyboardController(bridge: bridge)
        let focusMonitor = OPDFocusMonitor(keyboard: keyboard, bridge: bridge)
        keyboard.focusMonitor = focusMonitor

        let coordinator = OPDLockScreenCoordinator(
            keyboard: keyboard,
            bridge: bridge,
            isLoginWindow: isLoginWindowSession,
            isOPDUnlockActive: { false }
        )
        focusMonitor.onLockScreenTouch = { [weak coordinator] inside in
            coordinator?.noteTouch(insideKeyboard: inside)
        }
        keyboard.onLockScreenToggle = { [weak coordinator] in
            coordinator?.toggleRequested()
        }
        keyboard.onManualDismiss = { [weak focusMonitor, weak coordinator] in
            focusMonitor?.noteManualDismiss()
            coordinator?.noteManualDismiss()
        }

        self.bridge = bridge
        self.keyboard = keyboard
        self.focusMonitor = focusMonitor
        self.lockScreenCoordinator = coordinator
        diagnosticHUD = ShengKeyboardDiagnosticHUD()

        bridge.start()
        keyboard.start()
        focusMonitor.start()
        coordinator.start()

        let timer = Timer(timeInterval: 0.25, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.refreshDiagnosticHUD()
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        diagnosticTimer = timer
        refreshDiagnosticHUD()

        let distributed = DistributedNotificationCenter.default()
        for name in [
            "com.apple.screenIsLocked",
            "com.apple.screenIsUnlocked",
            "com.apple.sessionDidBecomeActive",
            "com.apple.sessionDidResignActive",
        ] {
            observers.append(distributed.addObserver(
                forName: Notification.Name(name),
                object: nil,
                queue: .main
            ) { [weak self] _ in
                Task { @MainActor [weak self] in
                    self?.lockScreenCoordinator?.refresh()
                }
            })
        }

        if !isLoginWindowSession {
            installStatusItem()
        }
    }

    private func installStatusItem() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        item.button?.image = NSImage(
            systemSymbolName: "keyboard",
            accessibilityDescription: "Sheng 屏幕键盘"
        )
        item.button?.toolTip = "Sheng 屏幕键盘"
        item.button?.target = self
        item.button?.action = #selector(toggleKeyboardFromStatusItem(_:))
        statusItem = item
    }

    @objc private func toggleKeyboardFromStatusItem(_ sender: Any?) {
        _ = sender
        keyboard?.toggle()
    }

    private func refreshDiagnosticHUD() {
        let summary = bridge?.diagnosticSummary() ?? "HID bridge=nil"
        diagnosticHUD?.update(
            text: summary,
            lockScreenActive: keyboard?.isLockScreenActive ?? false
        )
    }
}

@main
struct ShengKeyboardMain {
    @MainActor
    static func main() {
        let application = NSApplication.shared
        let delegate = ShengKeyboardAppDelegate()
        application.setActivationPolicy(.accessory)
        application.delegate = delegate
        withExtendedLifetime(delegate) {
            application.run()
        }
    }
}
