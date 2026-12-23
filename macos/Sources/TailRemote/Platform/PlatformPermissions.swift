import AppKit
import ApplicationServices
import ScreenCaptureKit

enum PlatformPermissions {
    static func status() -> [String: Bool] {
        ["screen": CGPreflightScreenCaptureAccess(), "control": AXIsProcessTrusted()]
    }

    /// Consent for a locally launched CLI. Uses system prompts only, never a
    /// remote request or an application window. The user must grant access.
    @MainActor static func requestMissingForStandalone(prompt: Bool) -> [String: Bool] {
        if prompt {
            if !CGPreflightScreenCaptureAccess() {
                _ = CGRequestScreenCaptureAccess()
            }
            if !CGPreflightPostEventAccess() {
                _ = CGRequestPostEventAccess()
            }
        }
        return ["screen": CGPreflightScreenCaptureAccess(), "control": CGPreflightPostEventAccess()]
    }

    private static let screenPromptedKey = "TailRemote.screenPermissionPrompted"
    private static let controlPromptedKey = "TailRemote.controlPermissionPrompted"

    @MainActor static func request(_ name: String) -> Bool {
        defer { PlatformStatusCache.shared.invalidate() }
        switch name {
        case "screen":
            if CGPreflightScreenCaptureAccess() { return true }
            SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { _, _ in }
            if !UserDefaults.standard.bool(forKey: screenPromptedKey) {
                UserDefaults.standard.set(true, forKey: screenPromptedKey)
                return CGRequestScreenCaptureAccess()
            }
            NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture")!)
            return false
        case "control":
            if AXIsProcessTrusted() { return true }
            if !UserDefaults.standard.bool(forKey: controlPromptedKey) {
                UserDefaults.standard.set(true, forKey: controlPromptedKey)
                return AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true] as CFDictionary)
            }
            NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
            return false
        default:
            return false
        }
    }
}
