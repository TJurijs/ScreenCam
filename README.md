# ScreenCam

Share one window or an entire display as a webcam from the Windows 11 system tray. ScreenCam offers 1080p at up to 60 fps, with 1080p30 and 720p30 modes for apps that prefer them.

<p>
  <img src="docs/ready.png" width="330" alt="ScreenCam ready to share a display">
  <img src="docs/live.png" width="330" alt="ScreenCam sharing with the red stop control and elapsed time">
</p>

## Get started

1. Download [ScreenCam-x64.msi](https://github.com/TJurijs/ScreenCam/releases/latest/download/ScreenCam-x64.msi), run it, and approve Windows setup. The installer is unsigned. Install only a copy you trust.
2. Open **ScreenCam** from Start. Click the mint camera in the system tray to reopen it. Check the hidden icons menu if needed.
3. Pick **Screen** to share a display, or **Window** to choose an open window and preview it privately. Click the source name to change the selection.
4. Click **Start sharing**, then choose **ScreenCam Windows Virtual Camera** in the calling app. If its camera list was already open, refresh it.
5. Click **Stop sharing** in the panel or right-click the red tray icon and choose **Stop sharing**.

The camera exists only while sharing. When it disappears, the calling app decides whether to end video or switch to another available camera. Turn off video in the call before stopping if you want to avoid a fallback to your physical webcam.

## What gets shared

- **Screen** includes everything on the selected display, including notifications. ScreenCam asks Windows to exclude its own controls from capture.
- **Window** follows the chosen window, even behind another app. Closing, hiding, or minimizing the window stops sharing. Switching to a different source requires a fresh start.
- Locking or disconnecting the Windows session, suspending the PC, or exiting the tray app stops sharing. Capture never starts automatically.
- Audio stays with your calling app. ScreenCam opens no physical cameras or microphones. It sends frames locally to Windows and makes no recordings or network requests. Other applications with camera access may read the virtual camera while it is active.

The source is fitted to a 16:9 canvas without cropping. Protected content can appear black. Mirroring, resolution limits, frame rate caps, and background effects in a calling app can change how recipients see the picture.

## Requirements and removal

Windows 11 x64, Media Foundation, and a Direct3D 11 GPU supporting feature level 11.0 are required. Setup installs two native files under Program Files, registers the camera source, and adds a Start menu shortcut. There is no separate runtime, permanent capture service, or hardware driver. Use `ScreenCam.exe --tray` to launch with the panel hidden.

For access errors, check **Settings → Privacy & security → Camera** and allow camera access for desktop apps. To remove ScreenCam, exit it from the tray, then uninstall it through **Settings → Apps → Installed apps**.

## Build from source

Use the x64 Native Tools Command Prompt for Visual Studio 2022 with the Desktop development with C++ workload and Windows SDK 10.0.26100.0. Open PowerShell in that prompt. To make the installer, add the WiX 3.14.1 tools directory to PATH.

```powershell
.\build.ps1
.\build.ps1 msi
```

The app, camera source, and MSI are written to `out\`. The app needs the installed COM registration before it can share. A developer build can use `-ToolRoot` with pre-extracted MSVC, Windows SDK and WiX packages. The included multi-resolution icons can be regenerated with `tray\icons.ps1`.

## Verify

Run in a normal interactive Windows session with the camera idle. The capture tests use small synthetic windows. The last test requires the installed MSI and briefly exposes the test colors as a webcam.

```powershell
.\build.ps1 frames-test
.\out\FramesTest.exe
.\build.ps1 tray-test
.\out\TrayTest.exe
.\build.ps1 camera-test
.\out\CameraTest.exe
.\build.ps1 capture-test
.\out\CaptureTest.exe --motion
.\build.ps1 system-test
.\out\SystemTest.exe
```

## Implementation

- `tray/` contains the Win32 popup, icons, source picker, and private DWM window thumbnails.
- `app/` owns the session-scoped [Media Foundation virtual camera](https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera).
- `capture/` uses Windows Graphics Capture and a Direct3D compute shader to fit and convert SDR frames to NV12.
- `shared/` provides a local, access-controlled named pipe with a unique ID per sharing session. The producer keeps only the latest complete frame for delivery.
- `camera/` is the COM source loaded by Windows Camera Frame Server. It responds to sample requests and supplies black frames when its channel is unavailable.
- `installer/` contains the Windows Installer definition. Change both the product ID and the version when releasing an upgrade. Keep the upgrade code stable.
