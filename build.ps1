param(
    [Parameter(Mandatory = $true)]
    [string]$BuildDirectory,
    [switch]$Test
)

$ErrorActionPreference = 'Stop'

#1. 优先使用当前 C++ 环境，否则从已安装的 Visual Studio 导入。
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue))
{
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere))
    {
        throw '需要安装 Visual Studio C++ 桌面开发工具。'
    }

    $installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $installation)
    {
        throw '未找到 Visual Studio C++ 工具链。'
    }

    $developerCommand = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
    $environmentProcess = New-Object System.Diagnostics.Process
    $environmentProcess.StartInfo.FileName = $env:ComSpec
    $environmentProcess.StartInfo.Arguments = '/d /s /c ""' + $developerCommand + '" -no_logo -arch=x64 >nul && set"'
    $environmentProcess.StartInfo.UseShellExecute = $false
    $environmentProcess.StartInfo.CreateNoWindow = $true
    $environmentProcess.StartInfo.RedirectStandardOutput = $true
    $environmentProcess.StartInfo.RedirectStandardError = $true
    [void]$environmentProcess.Start()
    $environmentOutput = $environmentProcess.StandardOutput.ReadToEndAsync()
    $environmentError = $environmentProcess.StandardError.ReadToEndAsync()
    $environmentProcess.WaitForExit()
    $environmentLines = $environmentOutput.Result -split '\r?\n'
    if ($environmentProcess.ExitCode -ne 0)
    {
        throw ('加载 C++ 构建环境失败：' + $environmentError.Result)
    }

    $environmentProcess.Dispose()

    foreach ($line in $environmentLines)
    {
        if ($line -match '^([^=]+)=(.*)$')
        {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}

#2. 中间文件写入指定目录，最终程序保存在工程目录。
New-Item -ItemType Directory -Path $BuildDirectory -Force | Out-Null
$buildPath = (Resolve-Path -LiteralPath $BuildDirectory).Path
$resource = Join-Path $buildPath 'TomatoAlert.res'
$object = Join-Path $buildPath 'TomatoAlert.obj'
$executable = Join-Path $PSScriptRoot 'TomatoAlert.exe'
$source = Join-Path $PSScriptRoot 'TomatoAlert.cpp'
$options = @('/nologo', '/std:c++17', '/EHsc', '/W4', '/utf-8', '/O2', '/MT', '/DUNICODE', '/D_UNICODE')

Push-Location $PSScriptRoot
try
{
    & rc.exe /nologo /c65001 "/fo$resource" 'TomatoAlert.rc'
    if ($LASTEXITCODE -ne 0)
    {
        throw '编译窗口资源失败。'
    }

    & cl.exe @options "/Fo$object" "/Fe$executable" $source $resource /link /SUBSYSTEM:WINDOWS /MANIFEST:NO user32.lib shell32.lib gdiplus.lib gdi32.lib uxtheme.lib comctl32.lib comdlg32.lib
    if ($LASTEXITCODE -ne 0)
    {
        throw 'C++ 程序编译失败。'
    }

    Write-Host "已生成：$executable"

    #3. 只有明确指定 -Test 时才编译并运行计时和统计自检。
    if ($Test)
    {
        foreach ($testName in @('Countdown', 'Statistics', 'Calendar'))
        {
            $testExecutable = Join-Path $buildPath "$testName.Tests.exe"
            $testSource = Join-Path $PSScriptRoot "$testName.Tests.cpp"
            $testObject = Join-Path $buildPath "$testName.Tests.obj"
            & cl.exe @options "/Fo$testObject" "/Fe$testExecutable" $testSource
            if ($LASTEXITCODE -ne 0)
            {
                throw "$testName 自检编译失败。"
            }

            & $testExecutable
            if ($LASTEXITCODE -ne 0)
            {
                throw "$testName 自检未通过。"
            }
        }
    }
}
finally
{
    Pop-Location
}
