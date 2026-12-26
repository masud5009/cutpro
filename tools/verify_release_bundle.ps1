param(
    [Parameter(Mandatory = $true)]
    [string]$BundleDir,
    [switch]$AllowDebug,
    [switch]$RequireNoPdb,
    [switch]$SkipSmokeTest
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path $BundleDir -PathType Container)) {
    throw "Bundle directory not found: $BundleDir"
}

$resolved = (Resolve-Path $BundleDir).Path
$failures = New-Object System.Collections.Generic.List[string]

function Assert-FileExists([string]$Pattern, [string]$Label) {
    $hits = Get-ChildItem -Path $resolved -Filter $Pattern -File -ErrorAction SilentlyContinue
    if (-not $hits) {
        $failures.Add("Missing required file: $Label ($Pattern)")
    }
}

function Assert-DirExists([string]$RelativePath) {
    $full = Join-Path $resolved $RelativePath
    if (-not (Test-Path $full -PathType Container)) {
        $failures.Add("Missing required directory: $RelativePath")
    }
}

Write-Output "Verifying CutPro bundle at: $resolved"

# 1. Required top-level files and folders
Assert-FileExists "CutPro.exe" "Main executable"
Assert-FileExists "THIRD_PARTY_LICENSES.md" "Third-party license inventory"
Assert-DirExists "assets"
Assert-DirExists "licenses"

# 2. Required license texts
foreach ($lic in @(
    "LGPL-2.1.txt",
    "LGPL-3.0.txt",
    "GPL-3.0.txt",
    "FFmpeg-NOTICE.txt",
    "MIT-whisper-cpp.txt",
    "MIT-ggml.txt",
    "MIT-libvpl.txt",
    "AMD-AMF-NOTICE.txt",
    "MIT-nlohmann-json.txt",
    "miniaudio-LICENSE.txt",
    "Zlib.txt",
    "MIT-onnxruntime.txt",
    "MIT-directml.txt",
    "DirectML-NOTICE.txt"
)) {
    if (-not (Test-Path (Join-Path $resolved "licenses\$lic") -PathType Leaf)) {
        $failures.Add("Missing license text: licenses\$lic")
    }
}

# 3. Required dynamic runtime DLLs (LGPLv2.1+ FFmpeg, LGPLv3 Qt6, MIT whisper/ggml/ORT/DML/vpl, Zlib)
foreach ($pair in @(
    @("avcodec-*.dll", "FFmpeg avcodec"),
    @("avformat-*.dll", "FFmpeg avformat"),
    @("avutil-*.dll", "FFmpeg avutil"),
    @("swresample-*.dll", "FFmpeg swresample"),
    @("swscale-*.dll", "FFmpeg swscale"),
    @("whisper.dll", "whisper.cpp"),
    @("ggml.dll", "GGML"),
    @("ggml-base.dll", "GGML base"),
    @("ggml-cpu.dll", "GGML CPU"),
    @("onnxruntime.dll", "ONNX Runtime"),
    @("onnxruntime_providers_shared.dll", "ONNX Runtime providers shared"),
    @("DirectML.dll", "DirectML"),
    @("libvpl*.dll", "Intel oneVPL"),
    @("libz*.dll", "zlib")
)) {
    Assert-FileExists $pair[0] $pair[1]
}

if ($AllowDebug) {
    Assert-FileExists "Qt6Core*.dll" "Qt6Core"
    Assert-FileExists "Qt6Gui*.dll" "Qt6Gui"
    Assert-FileExists "Qt6Qml*.dll" "Qt6Qml"
    Assert-FileExists "Qt6Quick*.dll" "Qt6Quick"
    Assert-FileExists "Qt6QuickControls2*.dll" "Qt6QuickControls2"
} else {
    foreach ($qt in @("Qt6Core.dll", "Qt6Gui.dll", "Qt6Qml.dll", "Qt6Quick.dll", "Qt6QuickControls2.dll", "vcruntime140.dll", "msvcp140.dll")) {
        Assert-FileExists $qt $qt
    }
}

# 4. Forbidden GPL / non-free / test / build-tool binaries
$forbiddenRegex = '(?i)(x264|x265|fdk[-_]?aac|frei0r|vidstab|rubberband|gtest|gmock|pkgconf|Qt6Charts|Qt6DataVisualization|Qt6Lottie)'
$allFiles = Get-ChildItem -Path $resolved -Recurse -File
foreach ($f in $allFiles) {
    if ($f.Name -match $forbiddenRegex -and $f.Extension -in '.dll', '.exe') {
        $failures.Add("Forbidden binary found: $($f.FullName.Substring($resolved.Length + 1))")
    }
}

# 5. Leaked source / link / build artifacts
$forbiddenExts = @('.cpp', '.cc', '.cxx', '.c', '.h', '.hpp', '.cmake', '.lib', '.exp', '.obj', '.iss')
if ($RequireNoPdb) {
    $forbiddenExts += '.pdb'
}
foreach ($f in $allFiles) {
    if ($f.Extension -in $forbiddenExts) {
        $failures.Add("Unexpected dev/build artifact in bundle: $($f.FullName.Substring($resolved.Length + 1))")
    }
}

# 6. Debug DLL check for release bundles
if (-not $AllowDebug) {
    foreach ($f in $allFiles) {
        if ($f.Name -match '^(Qt6.*d|vcruntime140d|msvcp140d|ucrtbased)\.dll$') {
            $failures.Add("Debug DLL found in release bundle: $($f.Name)")
        }
    }
}

# 7. Standalone smoke-exit launch with stripped PATH (no Qt / vcpkg / build dir on PATH)
if (-not $SkipSmokeTest -and (Test-Path (Join-Path $resolved "CutPro.exe"))) {
    $origPath = $env:PATH
    $errFile = Join-Path $env:TEMP "cutpro_bundle_smoke_stderr.txt"
    $outFile = Join-Path $env:TEMP "cutpro_bundle_smoke_stdout.txt"
    try {
        $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\Wbem"
        Remove-Item $errFile, $outFile -ErrorAction SilentlyContinue
        $proc = Start-Process -FilePath (Join-Path $resolved "CutPro.exe") `
            -ArgumentList "--smoke-exit" `
            -WorkingDirectory $resolved `
            -NoNewWindow -Wait -PassThru `
            -RedirectStandardError $errFile `
            -RedirectStandardOutput $outFile
        $errText = if (Test-Path $errFile) { Get-Content -Raw $errFile } else { "" }
        if ($proc.ExitCode -ne 0) {
            $failures.Add("Standalone CutPro.exe --smoke-exit exited with code $($proc.ExitCode)")
        }
        if ($errText -and $errText.Trim().Length -gt 0) {
            $failures.Add("Standalone CutPro.exe --smoke-exit produced stderr: $errText")
        }
    } finally {
        $env:PATH = $origPath
        Remove-Item $errFile, $outFile -ErrorAction SilentlyContinue
    }
}

if ($failures.Count -gt 0) {
    Write-Output "BUNDLE VERIFICATION FAILED ($($failures.Count) issues):"
    foreach ($msg in $failures) {
        Write-Output "  - $msg"
    }
    exit 1
}

$totalBytes = ($allFiles | Measure-Object -Property Length -Sum).Sum
$totalMb = [math]::Round($totalBytes / 1MB, 1)
Write-Output "BUNDLE VERIFICATION PASSED: $($allFiles.Count) files, $totalMb MB, standalone --smoke-exit OK."
exit 0
