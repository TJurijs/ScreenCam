param(
    [ValidateSet('all','app','camera','tray-test','camera-test','capture-test','frames-test','gesture-test','system-test','msi')]
    [string]$Target = 'all',
    [string]$ToolRoot = $env:SCREENCAM_BUILD_TOOLS
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if ($ToolRoot) {
    $vc = (Get-ChildItem "$ToolRoot\Contents\VC\Tools\MSVC" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
    $sdk = "$ToolRoot\c"
    $inc = "$sdk\Include\10.0.26100.0"
    $env:PATH = "$vc\bin\Hostx64\x64;$sdk\bin\10.0.26100.0\x64;$ToolRoot\wix;$ToolRoot\wix\tools;$env:PATH"
    $env:INCLUDE = "$vc\include;$inc\ucrt;$inc\shared;$inc\um;$inc\winrt;$inc\cppwinrt"
    $env:LIB = "$vc\lib\x64;$sdk\ucrt\x64;$sdk\um\x64"
}
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    throw 'Launch this script from the x64 Native Tools Command Prompt for VS 2022.'
}
$libs = 'kernel32 user32 gdi32 ole32 runtimeobject shell32 shcore shlwapi advapi32 gdiplus dwmapi comctl32 uuid mfplat mf mfuuid mfsensorgroup mfreadwrite d3d11 dxgi windowsapp wtsapi32' -split ' ' | ForEach-Object {"$_.lib"}
$flags = '/nologo /std:c++20 /utf-8 /EHsc /permissive- /Zc:__cplusplus /O2 /MT /W3 /Gy /guard:cf /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /DNTDDI_VERSION=0x0A000010' -split ' '
function Invoke-ScreenCamBuild([string]$name, [string[]]$files, [string[]]$linkOptions=@(), [string[]]$extra=@()) {
    $obj = "build\$name"
    New-Item -ItemType Directory -Force -Path $obj | Out-Null
    if ($files -contains 'capture/capture.cpp') {
        fxc.exe /nologo /T cs_5_0 /E main /O3 /Vn kConvertShader /Fh "$obj\convert.h" capture\convert.hlsl
        if ($LASTEXITCODE) {throw 'Shader compilation failed'}
        $extra += "/I$obj"
    }
    if ($files -contains 'app/app.rc') {
        rc.exe /nologo "/fo$obj\app.res" app/app.rc
        if ($LASTEXITCODE) {throw 'Resource compilation failed'}
        $files = @($files | Where-Object {$_ -ne 'app/app.rc'}) + @("$obj\app.res")
    }
    cl.exe @flags @extra /MP "/Fo$obj\\" "/Feout\$name" @files /link /INCREMENTAL:NO /OPT:REF /OPT:ICF /GUARD:CF /DYNAMICBASE /NXCOMPAT @linkOptions @libs
    if ($LASTEXITCODE) {throw "Compilation of $name failed"}
}
New-Item -ItemType Directory -Force -Path out | Out-Null
if ($Target -in 'all','camera','camera-test') {
    Invoke-ScreenCamBuild ScreenCamSource.dll @('camera/camera.cpp','shared/frames.cpp') @('/DLL','/DEF:camera/camera.def','/IMPLIB:build\ScreenCamSource.lib') @('/LD')
}
if ($Target -in 'all','app') {
    Invoke-ScreenCamBuild ScreenCam.exe @('app/main.cpp','app/engine.cpp','tray/tray.cpp','present/gestures.cpp','capture/capture.cpp','shared/frames.cpp','app/app.rc') @('/SUBSYSTEM:WINDOWS')
}
switch ($Target) {
    'frames-test'  { Invoke-ScreenCamBuild FramesTest.exe @('shared/test.cpp','shared/frames.cpp') }
    'gesture-test' { Invoke-ScreenCamBuild GestureTest.exe @('present/test.cpp','present/gestures.cpp','capture/capture.cpp','shared/frames.cpp') @() @('/DSCREENCAM_TEST') }
    'tray-test'    { Invoke-ScreenCamBuild TrayTest.exe @('tray/test.cpp','tray/tray.cpp','present/gestures.cpp','app/app.rc') @() @('/DSCREENCAM_TEST') }
    'capture-test' { Invoke-ScreenCamBuild CaptureTest.exe @('capture/test.cpp','capture/capture.cpp','shared/frames.cpp') @() @('/DSCREENCAM_CAPTURE_TEST') }
    'camera-test'  { Invoke-ScreenCamBuild CameraTest.exe @('camera/test.cpp','shared/frames.cpp') }
    'system-test'  { Invoke-ScreenCamBuild SystemTest.exe @('app/test.cpp','app/engine.cpp','capture/capture.cpp','shared/frames.cpp') }
    'msi' {
        candle.exe -nologo -arch x64 -out build\ScreenCam.wixobj installer\ScreenCam.wxs
        if ($LASTEXITCODE) {throw 'Installer compilation failed'}
        light.exe -nologo -spdb -out out\ScreenCam-x64.msi build\ScreenCam.wixobj
        if ($LASTEXITCODE) {throw 'Installer packaging failed'}
    }
}
