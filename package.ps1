param(
    [Parameter(Mandatory = $true)]
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'

#1. 只收集分享必需的文件，不读取个人设置、历史或日志。
$files = @('TomatoAlert.exe', 'PixelFont-LICENSE.txt')
foreach ($name in $files)
{
    $source = Join-Path $PSScriptRoot $name
    if (-not (Test-Path -LiteralPath $source -PathType Leaf))
    {
        throw "缺少 $name。请先编译程序，并保留字体许可文件，再运行打包脚本。"
    }
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$outputRoot = (Resolve-Path -LiteralPath $OutputDirectory).Path
$temporaryRoot = Join-Path $outputRoot ('.package-' + [Guid]::NewGuid().ToString('N'))
$packageRoot = Join-Path $temporaryRoot 'TomatoAlert'
$temporaryArchive = Join-Path $temporaryRoot 'package.zip'
$archiveName = 'TomatoAlert-Windows-x64-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.zip'
$archivePath = Join-Path $outputRoot $archiveName

try
{
    #2. 在独立目录准备程序和说明，字体已内置于 EXE，无须单独安装。
    New-Item -ItemType Directory -Path $packageRoot -Force | Out-Null
    foreach ($name in $files)
    {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination $packageRoot
    }

    $instructions = @'
番茄休息提醒使用说明

这是 Windows 64 位便携程序。请先解压完整文件夹到可写目录，再双击 TomatoAlert.exe。
不要直接从压缩包里启动。程序无须安装，像素字体已内置。

计时和休息
1. 启动后自动开始计时，可以在面板修改提醒间隔。
2. “保存，下轮生效”保留当前进度。计时或暂停时点“重新计时”，立即开始新一轮。
3. 到时托盘番茄图标闪烁。单击闪烁图标开始休息，等待点击的时间不计入休息。休息好了，再点击“开始计时”。
4. 点“—”收起到托盘，计时继续。倒计时期间点“×”会询问是否退出。取消后继续计时。确认退出后，下次打开会开始新一轮。
5. 单击托盘图标打开面板，右键菜单可以退出。

历史和备份
1. 完整计时结束才记一个番茄，中途重新计时不计入数量。
2. “历史日历”可以按日期查看记录，并导出全部历史作为备份。
3. 导入备份需要确认，会替换当前全部历史；恢复前会另存一份原记录。
4. 退出程序会保存统计，关闭期间不累计休息。异常退出可能丢失最近约一分钟的休息记录。

个人数据和升级
设置在 settings.ini 中，历史在 history.tsv 中，均保存在程序所在文件夹。
升级时先退出程序，只替换 EXE，保留设置、历史和备份文件。
分享给其他人时，发送本次生成的 ZIP 即可，不要附带自己的设置、历史或日志。

字体许可见 PixelFont-LICENSE.txt。
'@
    [IO.File]::WriteAllText((Join-Path $packageRoot '使用说明.txt'), $instructions, [Text.UTF8Encoding]::new($true))

    #3. 压缩完成后再移出临时目录，已有分享包保持不变。
    Compress-Archive -LiteralPath $packageRoot -DestinationPath $temporaryArchive -CompressionLevel Optimal
    [IO.File]::Move($temporaryArchive, $archivePath)
    Write-Host "已生成分享包：$archivePath"
}
finally
{
    #4. 只清理本次创建且位于输出目录内的临时目录。
    if (Test-Path -LiteralPath $temporaryRoot -PathType Container)
    {
        $resolvedTemporary = (Resolve-Path -LiteralPath $temporaryRoot).Path
        $outputPrefix = $outputRoot.TrimEnd([IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
        if ($resolvedTemporary -ne $temporaryRoot -or -not $resolvedTemporary.StartsWith($outputPrefix, [StringComparison]::OrdinalIgnoreCase))
        {
            throw '临时目录不在预期位置，已取消清理。'
        }

        Remove-Item -LiteralPath $resolvedTemporary -Recurse -Force
    }
}
