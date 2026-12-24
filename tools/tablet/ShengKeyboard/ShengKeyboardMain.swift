// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sheng launch shell for the unmodified OPPO Pad Mini keyboard core.

import AppKit
import ApplicationServices
import Foundation

@available(macOS 26.0, *)
@MainActor
final class ShengKeyboardAppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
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
        if let button = item.button {
            let image = NSImage(
                systemSymbolName: "keyboard",
                accessibilityDescription: "Sheng 屏幕键盘"
            )
            image?.isTemplate = true
            button.image = image
            button.toolTip = "Sheng 屏幕键盘"
        }
        let menu = NSMenu()
        menu.autoenablesItems = false
        menu.delegate = self
        item.menu = menu
        statusItem = item
        rebuildMenu(menu)
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        rebuildMenu(menu)
    }

    private func rebuildMenu(_ menu: NSMenu) {
        menu.removeAllItems()
        guard let keyboard else { return }

        let toggle = menuItem(
            keyboard.isVisible ? "收起屏幕键盘" : "显示屏幕键盘",
            #selector(toggleKeyboardFromMenu(_:))
        )
        menu.addItem(toggle)
        menu.addItem(.separator())

        let modeRoot = NSMenuItem(title: "键盘形态", action: nil, keyEquivalent: "")
        let modeMenu = NSMenu()
        modeMenu.autoenablesItems = false
        for mode in OPDKeyboardPresentationMode.allCases {
            let title: String
            switch mode {
            case .docked: title = "大键盘 · 底部全宽"
            case .floating: title = "小键盘 · 悬浮可拖动"
            case .split: title = "分裂键盘 · 左右双手"
            }
            let item = menuItem(title, #selector(selectPresentationMode(_:)))
            item.tag = mode.rawValue
            item.state = keyboard.presentationMode == mode ? .on : .off
            modeMenu.addItem(item)
        }
        modeRoot.submenu = modeMenu
        menu.addItem(modeRoot)

        let themeRoot = NSMenuItem(title: "键盘外观", action: nil, keyEquivalent: "")
        let themeMenu = NSMenu()
        themeMenu.autoenablesItems = false
        for theme in OPDKeyboardThemeMode.allCases {
            let item = menuItem(theme.label, #selector(selectThemeMode(_:)))
            item.tag = theme.rawValue
            item.state = keyboard.themeMode == theme ? .on : .off
            themeMenu.addItem(item)
        }
        themeRoot.submenu = themeMenu
        menu.addItem(themeRoot)

        let landscapeRoot = NSMenuItem(title: "横屏布局", action: nil, keyEquivalent: "")
        let landscapeMenu = NSMenu()
        landscapeMenu.autoenablesItems = false
        for style in OPDLandscapeLayoutStyle.allCases {
            let item = menuItem(style.label, #selector(selectLandscapeStyle(_:)))
            item.tag = style.rawValue
            item.state = keyboard.landscapeLayoutStyle == style ? .on : .off
            landscapeMenu.addItem(item)
        }
        landscapeRoot.submenu = landscapeMenu
        menu.addItem(landscapeRoot)

        let shortcutsRoot = NSMenuItem(title: "快捷槽位", action: nil, keyEquivalent: "")
        let shortcutsMenu = NSMenu()
        shortcutsMenu.autoenablesItems = false
        for idx in 0..<min(keyboard.customShortcuts.count, 3) {
            let slot = keyboard.customShortcuts[idx]
            let item = menuItem(
                "槽位 \(idx + 1)：\(slot.label)",
                #selector(cycleShortcutSlot(_:))
            )
            item.tag = idx
            shortcutsMenu.addItem(item)
        }
        shortcutsRoot.submenu = shortcutsMenu
        menu.addItem(shortcutsRoot)

        menu.addItem(.separator())
        addToggle(
            "按键敲击音效", checked: keyboard.keySoundEnabled,
            action: #selector(toggleKeySound(_:)), to: menu
        )
        addToggle(
            "QuickType 英文预测", checked: keyboard.quickTypeEnabled,
            action: #selector(toggleQuickType(_:)), to: menu
        )
        addToggle(
            "QuickPath 滑行输入", checked: keyboard.quickPathEnabled,
            action: #selector(toggleQuickPath(_:)), to: menu
        )
        addToggle(
            "动态相邻热区", checked: keyboard.dynamicHitBiasEnabled,
            action: #selector(toggleDynamicHitBias(_:)), to: menu
        )
        addToggle(
            "屏幕边缘呼出胶囊", checked: keyboard.showEdgeCapsule,
            action: #selector(toggleEdgeCapsule(_:)), to: menu
        )
        addToggle(
            "输入框自动弹出", checked: keyboard.autoPopupEnabled,
            action: #selector(toggleAutoPopup(_:)), to: menu
        )
        addToggle(
            "双击输入框呼出", checked: keyboard.doubleTapToShowEnabled,
            action: #selector(toggleDoubleTap(_:)), to: menu
        )
        addToggle(
            "外接物理键盘时自动隐藏", checked: keyboard.silenceOnExternalKeyboard,
            action: #selector(toggleExternalSilence(_:)), to: menu
        )

        menu.addItem(.separator())
        if AXIsProcessTrusted() {
            let status = NSMenuItem(
                title: "输入框自动弹出权限：已授权",
                action: nil,
                keyEquivalent: ""
            )
            status.isEnabled = false
            menu.addItem(status)
        } else {
            menu.addItem(menuItem(
                "打开输入框自动弹出权限…",
                #selector(openAccessibilitySettings(_:))
            ))
        }
        let hint = NSMenuItem(
            title: "提示：桌面长按「收起」键也可切换形态",
            action: nil,
            keyEquivalent: ""
        )
        hint.isEnabled = false
        menu.addItem(hint)
    }

    private func menuItem(_ title: String, _ action: Selector) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
        item.target = self
        return item
    }

    private func addToggle(
        _ title: String,
        checked: Bool,
        action: Selector,
        to menu: NSMenu
    ) {
        let item = menuItem(title, action)
        item.state = checked ? .on : .off
        menu.addItem(item)
    }

    @objc private func toggleKeyboardFromMenu(_ sender: Any?) {
        _ = sender
        keyboard?.toggle()
    }

    @objc private func selectPresentationMode(_ sender: NSMenuItem) {
        guard let mode = OPDKeyboardPresentationMode(rawValue: sender.tag) else { return }
        keyboard?.presentationMode = mode
    }

    @objc private func selectThemeMode(_ sender: NSMenuItem) {
        guard let theme = OPDKeyboardThemeMode(rawValue: sender.tag) else { return }
        keyboard?.themeMode = theme
    }

    @objc private func selectLandscapeStyle(_ sender: NSMenuItem) {
        guard let style = OPDLandscapeLayoutStyle(rawValue: sender.tag) else { return }
        keyboard?.landscapeLayoutStyle = style
    }

    @objc private func cycleShortcutSlot(_ sender: NSMenuItem) {
        guard let keyboard,
              sender.tag >= 0,
              sender.tag < min(keyboard.customShortcuts.count, OPDCustomShortcut.presets.count) else {
            return
        }
        let idx = sender.tag
        let presets = OPDCustomShortcut.presets
        let currentID = keyboard.customShortcuts[idx].id
        let current = presets.firstIndex(where: { $0.id == currentID }) ?? -1
        var next = keyboard.customShortcuts
        next[idx] = presets[(current + 1) % presets.count]
        keyboard.customShortcuts = next
    }

    @objc private func toggleKeySound(_ sender: Any?) {
        _ = sender
        keyboard?.keySoundEnabled.toggle()
    }

    @objc private func toggleQuickType(_ sender: Any?) {
        _ = sender
        keyboard?.quickTypeEnabled.toggle()
    }

    @objc private func toggleQuickPath(_ sender: Any?) {
        _ = sender
        keyboard?.quickPathEnabled.toggle()
    }

    @objc private func toggleDynamicHitBias(_ sender: Any?) {
        _ = sender
        keyboard?.dynamicHitBiasEnabled.toggle()
    }

    @objc private func toggleEdgeCapsule(_ sender: Any?) {
        _ = sender
        keyboard?.showEdgeCapsule.toggle()
    }

    @objc private func toggleAutoPopup(_ sender: Any?) {
        _ = sender
        keyboard?.autoPopupEnabled.toggle()
    }

    @objc private func toggleDoubleTap(_ sender: Any?) {
        _ = sender
        keyboard?.doubleTapToShowEnabled.toggle()
    }

    @objc private func toggleExternalSilence(_ sender: Any?) {
        _ = sender
        keyboard?.silenceOnExternalKeyboard.toggle()
    }

    @objc private func openAccessibilitySettings(_ sender: Any?) {
        _ = sender
        guard let url = URL(
            string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"
        ) else { return }
        NSWorkspace.shared.open(url)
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
