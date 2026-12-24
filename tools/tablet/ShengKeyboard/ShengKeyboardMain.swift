// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal Sheng launch shell for the unmodified OPPO Pad Mini keyboard core.

import AppKit
import Foundation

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

        bridge.start()
        keyboard.start()
        focusMonitor.start()
        coordinator.start()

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
