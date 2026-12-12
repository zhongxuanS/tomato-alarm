param(
    [Parameter(Mandatory = $true)]
    [string]$TestDirectory
)

$ErrorActionPreference = 'Stop'

#1. 在指定测试目录内创建独立样本，不修改原程序旁的个人文件。
$caseRoot = Join-Path ([IO.Path]::GetFullPath($TestDirectory)) ('package-case-' + [Guid]::NewGuid().ToString('N'))
$sourceRoot = Join-Path $caseRoot 'source'
$outputRoot = Join-Path $caseRoot '中文 分享包'
New-Item -ItemType Directory -Path $sourceRoot -Force | Out-Null
foreach ($name in @('package.ps1', 'TomatoAlert.exe', 'PixelFont-LICENSE.txt'))
{
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination $sourceRoot
}

foreach ($name in @('settings.ini', 'settings.ini.bak', 'history.tsv', 'history.tsv.bak', 'private.log', 'source.cpp'))
{
    [IO.File]::WriteAllText((Join-Path $sourceRoot $name), 'private-test-data')
}

try
{
    #2. 检查分享包只包含约定的三个文件，且程序和许可内容完整。
    & (Join-Path $sourceRoot 'package.ps1') -OutputDirectory $outputRoot
    $archives = @(Get-ChildItem -LiteralPath $outputRoot -Filter '*.zip' -File)
    if ($archives.Count -ne 1)
    {
        throw '应当生成一个分享包。'
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($archives[0].FullName)
    try
    {
        $entries = @($archive.Entries | Where-Object { $_.Name } | ForEach-Object { $_.FullName.Replace('\', '/') } | Sort-Object)
        $expected = @('TomatoAlert/PixelFont-LICENSE.txt', 'TomatoAlert/TomatoAlert.exe', 'TomatoAlert/使用说明.txt') | Sort-Object
        if (Compare-Object $expected $entries)
        {
            throw '压缩包包含了多余文件，或缺少必需文件。'
        }
    }
    finally
    {
        $archive.Dispose()
    }

    $unpacked = Join-Path $caseRoot 'unpacked'
    Expand-Archive -LiteralPath $archives[0].FullName -DestinationPath $unpacked
    foreach ($name in @('TomatoAlert.exe', 'PixelFont-LICENSE.txt'))
    {
        $originalHash = (Get-FileHash -LiteralPath (Join-Path $sourceRoot $name) -Algorithm SHA256).Hash
        $packedHash = (Get-FileHash -LiteralPath (Join-Path $unpacked ('TomatoAlert/' + $name)) -Algorithm SHA256).Hash
        if ($originalHash -ne $packedHash)
        {
            throw "打包后 $name 的内容发生变化。"
        }
    }

    #3. 重复打包不覆盖旧包，缺少程序时明确失败且不留下残包。
    & (Join-Path $sourceRoot 'package.ps1') -OutputDirectory $outputRoot
    if (@(Get-ChildItem -LiteralPath $outputRoot -Filter '*.zip' -File).Count -ne 2)
    {
        throw '重复打包应当保留两个分享包。'
    }

    $lockedFile = [IO.File]::Open((Join-Path $sourceRoot 'PixelFont-LICENSE.txt'),
        [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::None)
    $copyRejected = $false
    try
    {
        & (Join-Path $sourceRoot 'package.ps1') -OutputDirectory $outputRoot
    }
    catch
    {
        $copyRejected = $true
    }
    finally
    {
        $lockedFile.Dispose()
    }

    if (-not $copyRejected -or @(Get-ChildItem -LiteralPath $outputRoot -Filter '*.zip' -File).Count -ne 2)
    {
        throw '复制文件失败时应当取消打包，并保留原有分享包。'
    }

    Remove-Item -LiteralPath (Join-Path $sourceRoot 'TomatoAlert.exe')
    $rejected = $false
    try
    {
        & (Join-Path $sourceRoot 'package.ps1') -OutputDirectory $outputRoot
    }
    catch
    {
        $rejected = $true
    }

    if (-not $rejected -or @(Get-ChildItem -LiteralPath $outputRoot -Filter '*.zip' -File).Count -ne 2)
    {
        throw '缺少程序时应当失败，并保留原有分享包。'
    }

    if (Get-ChildItem -LiteralPath $outputRoot -Directory -Filter '.package-*' -Force)
    {
        throw '打包后遗留了临时目录。'
    }

    Write-Host 'PASS: package contents, privacy, integrity, repeated packaging, copy failure, missing executable, cleanup.'
    Write-Output (Join-Path $unpacked 'TomatoAlert')
}
catch
{
    Write-Error "分享包自检失败，样本保留在 $caseRoot。原因：$($_.Exception.Message)"
    throw
}
