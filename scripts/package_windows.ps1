<#
.SYNOPSIS
    一键构建并打包 云画 (Yunhua) Windows x64 Release 绿色便携包 (.zip) 与安装程序 (.exe)。
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1 -SkipBuild
#>
[CmdletBinding()]
param(
    [string]$Preset = "ninja-release",
    [string]$OutputDir = "",
    [string]$VcRedistPath = "",
    [string]$IsccPath = "",
    [switch]$SkipBuild,
    [switch]$SkipZip,
    [switch]$SkipInstaller
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot "out\package"
} elseif (-not [System.IO.Path]::IsPathRooted($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot $OutputDir
}

function Import-VsDevEnvironment {
    if ((Get-Command cl.exe -ErrorAction SilentlyContinue) -and (Get-Command cmake.exe -ErrorAction SilentlyContinue)) {
        return
    }
    $vsCandidates = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
    $vcvars = $vsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $vcvars) {
        throw "未找到 Visual Studio 2022 vcvars64.bat，请先安装 VS 2022 C++ 生成工具或在 Developer PowerShell 中运行。"
    }
    Write-Host "[package] 加载 VS 2022 x64 构建环境: $vcvars" -ForegroundColor Cyan
    $envLines = cmd.exe /c "call `"$vcvars`" >nul && set"
    if ($LASTEXITCODE -ne 0) {
        throw "加载 vcvars64.bat 失败（退出码 $LASTEXITCODE）。"
    }
    foreach ($line in $envLines) {
        $eq = $line.IndexOf('=')
        if ($eq -gt 0) {
            $name = $line.Substring(0, $eq)
            $val = $line.Substring($eq + 1)
            [System.Environment]::SetEnvironmentVariable($name, $val, "Process")
        }
    }
}

function Get-ProjectVersion {
    $cmakeFile = Join-Path $RepoRoot "CMakeLists.txt"
    $text = Get-Content -Path $cmakeFile -Raw -Encoding UTF8
    $m = [regex]::Match($text, 'project\s*\(\s*yunhua[\s\S]*?VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)')
    if ($m.Success) {
        return $m.Groups[1].Value
    }
    return "0.1.0"
}

function Find-VcRedist {
    param([string]$Explicit)
    if (-not [string]::IsNullOrWhiteSpace($Explicit)) {
        if (-not (Test-Path $Explicit)) {
            throw "指定的 VcRedistPath 不存在: $Explicit"
        }
        return (Resolve-Path $Explicit).Path
    }
    $roots = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Redist\MSVC",
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Redist\MSVC",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Redist\MSVC"
    )
    foreach ($r in $roots) {
        $v143 = Join-Path $r "v143\vc_redist.x64.exe"
        if (Test-Path $v143) { return $v143 }
        if (Test-Path $r) {
            $found = Get-ChildItem -Path $r -Filter "vc_redist.x64.exe" -Recurse -ErrorAction SilentlyContinue |
                Sort-Object FullName -Descending | Select-Object -First 1
            if ($found) { return $found.FullName }
        }
    }
    return ""
}

function Find-Iscc {
    param([string]$Explicit)
    if (-not [string]::IsNullOrWhiteSpace($Explicit)) {
        if (-not (Test-Path $Explicit)) {
            throw "指定的 IsccPath 不存在: $Explicit"
        }
        return (Resolve-Path $Explicit).Path
    }
    $cmd = Get-Command iscc.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
        "C:\Program Files\Inno Setup 6\ISCC.exe",
        (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe")
    )
    return ($candidates | Where-Object { Test-Path $_ } | Select-Object -First 1)
}

Import-VsDevEnvironment

$AppVersion = Get-ProjectVersion
$BuildDir = Join-Path $RepoRoot ("build\" + $Preset)
$StageDir = Join-Path $OutputDir ("stage\yunhua-" + $AppVersion + "-win64")
$ZipPath = Join-Path $OutputDir ("yunhua-" + $AppVersion + "-win64-portable.zip")
$IssFile = Join-Path $RepoRoot "packaging\windows\yunhua.iss"
$IconFile = Join-Path $RepoRoot "resources\icons\yunhua.ico"

Write-Host "============================================================" -ForegroundColor Green
Write-Host " 云画 (Yunhua) Windows 打包流程 | 版本: $AppVersion | 预设: $Preset" -ForegroundColor Green
Write-Host "============================================================" -ForegroundColor Green

# 1. 配置与构建 Release
if (-not $SkipBuild) {
    Write-Host "[1/4] 配置并构建 Release 目标 yunhua..." -ForegroundColor Cyan
    Push-Location $RepoRoot
    try {
        & cmake --preset $Preset -DYUNHUA_BUILD_TESTS=OFF
        if ($LASTEXITCODE -ne 0) { throw "cmake --preset $Preset 失败（退出码 $LASTEXITCODE）。" }

        & cmake --build --preset $Preset --target yunhua
        if ($LASTEXITCODE -ne 0) { throw "cmake --build --preset $Preset 失败（退出码 $LASTEXITCODE）。" }
    } finally {
        Pop-Location
    }
} else {
    Write-Host "[1/4] 跳过构建（-SkipBuild），复用现有产物: $BuildDir" -ForegroundColor Yellow
}

# 2. 通过 cmake --install 生成干净独立的 Staging 发布目录
Write-Host "[2/4] 安装并收集完整运行时依赖至: $StageDir" -ForegroundColor Cyan
if (Test-Path $StageDir) {
    Remove-Item -Path $StageDir -Recurse -Force
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

& cmake --install $BuildDir --prefix $StageDir
if ($LASTEXITCODE -ne 0) {
    throw "cmake --install 失败（退出码 $LASTEXITCODE）。"
}

# 校验 Release 发布目录未混入任何 Debug Qt DLL
if ($Preset -notmatch "debug") {
    $debugQtDlls = Get-ChildItem -Path $StageDir -Filter "Qt6*d.dll" -Recurse -ErrorAction SilentlyContinue
    if ($debugQtDlls) {
        $names = ($debugQtDlls | ForEach-Object { $_.Name }) -join ", "
        throw "发布目录意外混入 Debug Qt DLL: $names"
    }
}

$stageFiles = Get-ChildItem -Path $StageDir -Recurse -File
$stageSizeMb = [math]::Round((($stageFiles | Measure-Object -Property Length -Sum).Sum / 1MB), 2)
Write-Host "    已就绪：$($stageFiles.Count) 个文件，共 $stageSizeMb MB" -ForegroundColor DarkGray

# 3. 打包绿色便携版 ZIP
if (-not $SkipZip) {
    Write-Host "[3/4] 打包绿色便携版 ZIP: $ZipPath" -ForegroundColor Cyan
    if (Test-Path $ZipPath) {
        Remove-Item -Path $ZipPath -Force
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $StageDir,
        $ZipPath,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $true
    )
    $zipSizeMb = [math]::Round(((Get-Item $ZipPath).Length / 1MB), 2)
    Write-Host "    已生成便携包: $ZipPath ($zipSizeMb MB)" -ForegroundColor Green
} else {
    Write-Host "[3/4] 跳过便携版 ZIP（-SkipZip）" -ForegroundColor Yellow
}

# 4. 调用 Inno Setup 6 编译单文件安装程序 (.exe)
if (-not $SkipInstaller) {
    $iscc = Find-Iscc -Explicit $IsccPath
    if ([string]::IsNullOrWhiteSpace($iscc)) {
        Write-Host "[4/4] 未检测到 Inno Setup 6 (ISCC.exe)，已跳过 .exe 安装程序生成。" -ForegroundColor Yellow
        Write-Host "    如需生成 Windows .exe 安装包，请先安装 Inno Setup 6：" -ForegroundColor Yellow
        Write-Host "        winget install JRSoftware.InnoSetup" -ForegroundColor White
        Write-Host "    安装完成后重新运行（无需重新编译 C++）：" -ForegroundColor Yellow
        Write-Host "        powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1 -SkipBuild -SkipZip" -ForegroundColor White
    } else {
        Write-Host "[4/4] 使用 Inno Setup 编译单文件安装包: $iscc" -ForegroundColor Cyan
        $vcRedist = Find-VcRedist -Explicit $VcRedistPath
        $isccArgs = @(
            "/DAppVersion=$AppVersion",
            "/DStageDir=$StageDir",
            "/DOutputDir=$OutputDir"
        )
        if (-not [string]::IsNullOrWhiteSpace($vcRedist)) {
            Write-Host "    内置 VC++ 运行库: $vcRedist" -ForegroundColor DarkGray
            $isccArgs += "/DVcRedistPath=$vcRedist"
        } else {
            Write-Host "    提示：未自动定位到 vc_redist.x64.exe，安装包将仅依赖目录内 CRT DLL。" -ForegroundColor Yellow
        }
        if (Test-Path $IconFile) {
            $isccArgs += "/DAppIconPath=$IconFile"
        }

        $isccDir = Split-Path -Path $iscc -Parent
        $zhCandidates = @(
            (Join-Path $isccDir "Languages\ChineseSimplified.isl"),
            (Join-Path $isccDir "Languages\Unofficial\ChineseSimplified.isl")
        )
        $zhIsl = $zhCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($zhIsl) {
            $isccArgs += "/DChineseIslPath=$zhIsl"
        }

        $isccArgs += $IssFile
        & $iscc @isccArgs
        if ($LASTEXITCODE -ne 0) {
            throw "ISCC.exe 编译安装包失败（退出码 $LASTEXITCODE）。"
        }
        $setupExe = Join-Path $OutputDir ("Yunhua-Setup-" + $AppVersion + "-x64.exe")
        if (Test-Path $setupExe) {
            $exeSizeMb = [math]::Round(((Get-Item $setupExe).Length / 1MB), 2)
            Write-Host "    已生成安装程序: $setupExe ($exeSizeMb MB)" -ForegroundColor Green
        }
    }
} else {
    Write-Host "[4/4] 跳过安装包编译（-SkipInstaller）" -ForegroundColor Yellow
}

Write-Host "打包完成！输出目录: $OutputDir" -ForegroundColor Green
