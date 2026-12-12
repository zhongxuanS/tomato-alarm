# Tomato Alert

[简体中文](README.md) · English

Tomato Alert is a Windows system tray timer. It starts a focus session as soon as you launch it, with a default duration of 45 minutes. When time is up, the tomato icon flashes and the panel shows how long you have been on break. Start the next session when you are ready.

## Using the timer

The interface is in Chinese. The labels below match the buttons in the app.

| To | What to do |
| --- | --- |
| Step away mid-session | Click **暂停** beside the countdown or choose **暂停计时** from the tray menu. Click **继续** in the panel or **继续计时** in the menu to resume with the time you had left. Paused time does not count as break time. |
| Change the next session length | Enter a whole number from 1 to 999 in the interval field (提醒间隔), then click **保存，下轮生效**. The current timer keeps running. |
| Start a fresh session now | Click **开始计时** in the panel to save the entered duration and restart the countdown. You can also right-click the tray icon and select **开始计时** to start with the saved duration. |
| Hide or quit | Click **－** on the main panel to hide it and keep the timer running. Click the tray icon to reopen the panel. Click **×** on the main panel to quit. |
| View or back up your history | Open **历史日历** and select a date to see completed sessions and time spent on breaks. Click **导出备份** to export your history or **导入备份** to restore it. |

## Build from source

On Windows, install Visual Studio or Visual Studio Build Tools with the **Desktop development with C++** workload. Open PowerShell in the repository root and run the following command.

```powershell
.\build.ps1 -BuildDirectory (Join-Path $env:TEMP 'tomato-alert-build')
```

Double-click `TomatoAlert.exe` in the repository root to launch it. Run it from a writable folder so it can save settings (`settings.ini`) and history (`history.tsv`) alongside the executable.
