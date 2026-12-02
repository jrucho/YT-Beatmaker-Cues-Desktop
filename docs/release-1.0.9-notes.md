# Beatmaker Cues 1.0.9

Tap the **dice** between **Zoom** and **Mark** in the native Cues workspace.
It picks attacks from the loaded song and places cues at nearby audio zero
crossings, without changing the song or moving playback. It updates only the
selected bank’s cue pads and skips sample and looper pads. If there are fewer
clean attacks than eligible pads, the remaining pads stay unchanged. **Undo**
restores the whole bank in one step.

The native editions keep the 1.0.8-r2 search pagination, **Songs to sample**,
clean Now Playing artwork, and layout improvements. The **full desktop studio**
is identical to the 1.0.8-r2 studio except for the version number. It does not
include the dice. The experimental desktop-layout beta is not included.

## Native standalone apps and plug-ins

| Platform | Downloads |
| --- | --- |
| macOS universal (Apple Silicon and Intel) | [AU + VST3](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plug-ins-1.0.9-macOS-universal.zip) · [Standalone](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plugin-Standalone-1.0.9-macOS-universal.zip) |
| Windows x64 | [VST3](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plug-ins-1.0.9-Windows-x64.zip) · [Standalone](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plugin-Standalone-1.0.9-Windows-x64.zip) |
| Linux x64 | [Debian VST3 + standalone](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plug-ins-1.0.9-Linux-x64.deb) · [VST3 ZIP](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plug-ins-1.0.9-Linux-x64.zip) · [Standalone ZIP](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plugin-Standalone-1.0.9-Linux-x64.zip) |
| Android arm64 | [Release-signed APK](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-1.0.9-Android-arm64.apk) |
| iOS/iPadOS + AUv3 | [Unsigned IPA](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-1.0.9-iOS-unsigned.ipa) · [Portable Xcode project](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plugin-Xcode-1.0.9.zip) |

Android uses the existing signing certificate; install over the current app
without uninstalling. The iOS app and AUv3 require your own signing. The Mac
packages are ad-hoc signed, not notarized. The Linux native packages target
Ubuntu 24.04-compatible x64 systems with X11/XWayland.

## Full desktop studio

| Platform | Downloads |
| --- | --- |
| macOS | [Apple Silicon DMG](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-macOS-arm64.dmg) · [Intel DMG](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-macOS-x64.dmg) |
| Windows x64 | [Installer](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-Windows.exe) |
| Linux x64 | [AppImage](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-Linux-x64.AppImage) · [.deb](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-Linux-x64.deb) |
| Linux ARM64 | [AppImage](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-Linux-arm64.AppImage) · [.deb](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/YT-Beatmaker-Cues-Desktop-1.0.9-Linux-arm64.deb) |

## Sources and verification

[SHA-256 checksums](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/SHA256SUMS-1.0.9.txt) ·
[Build record](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Release-Build-1.0.9.json) ·
[Native source](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Source-1.0.9.zip) ·
[Native source with dependencies](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Plugin-Source-1.0.9.zip) ·
[Studio source](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/download/v1.0.9/Beatmaker-Cues-Desktop-Source-1.0.9.zip)

The [1.0.8 and 1.0.8-r2 downloads](https://github.com/jrucho/YT-Beatmaker-Cues-Desktop/releases/tag/v1.0.8) are still available.
