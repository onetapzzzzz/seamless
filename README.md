<div align="center">

<!-- Add the project logo here when the asset is ready. -->

# Seamless

**Mouse sharing, drag-and-drop file transfer and remote app windows between macOS and Windows.**

[Getting started](#getting-started) · [Features](#features) · [Build from source](#build-from-source)

<img alt="macOS" src="https://img.shields.io/badge/macOS-000000?logo=apple&logoColor=white">
<img alt="Windows" src="https://img.shields.io/badge/Windows-0078D4">
<img alt="Rust" src="https://img.shields.io/badge/Rust-CE422B?logo=rust&logoColor=white">

</div>

<!-- Add a recording of the cursor crossing between two computers and a file being dropped on the other desktop.
![Seamless demo](docs/screenshots/demo.gif)
-->

Seamless connects a Mac and a Windows PC on the same local network. Move the mouse past the edge of your screen to control the other computer. Drag a file across the same edge to copy it, or send an application window to the other display and work with it remotely.

Both computers can send and receive files. The clients are native desktop applications written in C and Objective-C, with a shared Rust core.

## Features

| Feature | Behavior |
| --- | --- |
| Mouse sharing | Use one mouse on both computers. Click, scroll and drag on the remote desktop. |
| Cross-platform file sharing | Copy files and folders between Finder and Windows File Explorer by dragging them across the screen edge. |
| Remote window streaming | View and control an individual application window on the other computer. |
| File inbox | Drop files into the app to send them to the receiving computer's Downloads folder. |
| Local network discovery | Find compatible devices and reconnect to a previously paired computer. |
| Encrypted connections | Paired clients use the Noise protocol with X25519 and ChaCha20-Poly1305. |

## Getting started

Run matching versions of the client on both computers. For v0.11.0, the builds are:

- macOS: `Seamless-0.11.0.app`
- Windows: `Seamless-0.11.0.exe`

See [Build from source](#build-from-source) if you need to compile the clients.

1. Open both apps while connected to the same trusted local network. Grant local network access if requested.
2. Wait for the connected status. Two new clients pair automatically if each finds only one eligible device on the other platform. Select the peer manually in Settings if more than one device is available.
3. Set the position of the other computer in each app. If the Mac is on the right, select the right-hand neighbor on Windows and the left-hand neighbor on macOS.
4. On macOS, grant Accessibility permission in System Settings → Privacy & Security. Grant Input Monitoring if requested and restart the app if the system requires it.

## Using the app

### Mouse sharing

Move the cursor past the configured edge of the primary display with all mouse buttons released. The cursor appears at the corresponding position on the other screen.

You can left-click, right-click, middle-click, double-click, scroll and drag objects on the remote desktop. To return, cross the screen edge in the opposite direction or press Esc on either computer. If the connection drops, the receiving client releases any pressed buttons.

Select the mouse-off option in Settings to disable mouse sharing on that device.

### Drag-and-drop file transfer

<!-- ![File transfer between Finder and Windows File Explorer](docs/screenshots/file-transfer.png) -->

Select files or folders in Finder or File Explorer. Hold the left mouse button, drag the selection across the screen edge, then drop it onto the desktop or into an open folder on the other computer.

- Transfers work in both directions, including when using the mouse from the other computer.
- Each gesture supports up to 64 selected files and folders.
- Files are copied. The originals stay in place.
- Nested folders and empty directories are preserved. Symbolic links and Windows reparse points are skipped.
- Press Esc before releasing the mouse button to cancel the transfer.

As an alternative, drop files into the app window. The receiver stores them in `Downloads/Seamless` in the user's home directory.

### Remote application windows

<!-- ![An application window streamed between macOS and Windows](docs/screenshots/window-streaming.png) -->

Drag an application window by its title bar toward the configured screen edge and release it. A remote view opens on the other computer, with mouse and keyboard input forwarded to the original app.

For a maximized window or an app without a title bar, use the shortcut while it is active:

| Windows | macOS |
| --- | --- |
| `Alt + Shift + F10` | `Option + Shift + F10` |

The application stays running on the source computer. Only its window is streamed. Close the remote view or press the shortcut again on the source to end the session.

Window streaming supports up to 1280 pixels on the longest side at up to 25 FPS. Audio redirection is available on supported operating system versions.

## Network and security

Device discovery uses UDP. Transfers use TCP port 42761. If broadcast discovery is blocked, set the `SEAMLESS_PEER` environment variable to the other computer's IPv4 address before launching the client.

Automatic pairing is intended for trusted local networks. The first pairing derives a shared key using X25519 and HKDF-SHA256, with mutual selection and HMAC confirmation. Subsequent sessions use Noise NNpsk0 with X25519 and ChaCha20-Poly1305.

The clients remember peer keys and reconnect after IP address changes. To connect a different device, forget the current peer in Settings.

Files are sent in 32 KiB chunks and written to temporary files before the receiver acknowledges delivery. If a name is taken, the receiver adds a numbered suffix instead of overwriting an existing file.

## Compatibility

- Mouse sharing currently works between the primary displays. The keyboard stays local outside remote window sessions.
- Windows lock screens, secure desktops and elevated applications are outside the supported mouse-sharing scenario.
- Streaming windows from a Mac requires macOS 13 or later and Screen Recording permission.
- macOS audio redirection requires macOS 14.2 or later. Windows application audio capture requires build 20348 or later.
- Exclusive fullscreen games, protected video and applications requiring hardware-only input may need windowed mode or may be unsupported. Audio can resume on the source if muting it interrupts capture.

## Build from source

The clients share a Rust core. The macOS interface uses Objective-C and AppKit; the Windows interface uses C and Win32.

### macOS

Requirements: Rust, Xcode command-line tools and Python 3.

From the project root:

```sh
./scripts/package-mac.sh
```

The script generates a locally signed `dist/Seamless-<version>.app` and a macOS ZIP archive. The build architecture follows the active compiler target.

### Windows

Requirements: Rust with the MSVC toolchain, Visual Studio Build Tools with C++ and Windows SDK components, and Python 3.

```powershell
py -3 scripts/package.py
```

The executable is written to `dist/Seamless-<version>.exe`. Both build scripts read the version from `Cargo.toml`.

## Feedback

For bugs and feature requests, open an issue. Include the client version, both operating system versions, steps to reproduce and relevant logs with private information removed.
