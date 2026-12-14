# Tomato Alert

[简体中文](README.md) · English

Tomato Alert is a Windows system tray timer. Each completed focus session counts as one pomodoro. If you finish your work early, click **提前完成** to count the session and start your break immediately.

## User guide

The interface is in Chinese. The guide uses the labels you see in the app.

### Complete a focus session and take a break

1. Double-click `TomatoAlert.exe`. The countdown starts automatically. The first session lasts 45 minutes by default. Future sessions use the duration you last saved.
2. Click **－** to hide the panel while the timer runs. The tray icon shows the minutes remaining. Click it to reopen the panel.
3. When time is up, the tray icon flashes and the app adds one pomodoro to today's journal (今日手账). **Break time starts when you click the flashing icon.**
4. Take as long as you need. Click **开始计时** to record the break and start the next session. If you start the next session while the icon is still flashing, the app records no break time.

For example, if the timer ends at 10:00, you click the flashing icon at 10:03 and start again at 10:08, the journal records one pomodoro and a five-minute break.

### Pause, finish early or restart

Right-click the tray icon to open the menu. During a break, the menu shows the elapsed break time next to **开始计时**.

| Goal | Main panel | Tray menu | What happens |
| --- | --- | --- | --- |
| Step away | 暂停 | 暂停计时 | The countdown stops. Paused time does not count as break time. |
| Resume | 继续 | 继续计时 | The countdown resumes with the time you had left. |
| Finish early | 提前完成 | 提前完成 | While running or paused, the session counts as one pomodoro and your break starts immediately. |
| Start over | 重新计时 | 开始计时 | The unfinished session does not count. The panel saves and uses the duration in the input field. The tray menu uses the last saved duration. |

To resume a paused session from the tray, choose **继续计时**. Choosing **开始计时** starts a fresh session.

### Change the session length

Enter a whole number from 1 to 999 in the interval field (提醒间隔). For example, enter `25` to change from 45 minutes to 25 minutes.

| When to apply the change | What to do |
| --- | --- |
| Next session | Click **保存，下轮生效**. The remaining time stays the same. |
| Start a new 25-minute session now | Click **重新计时** while running or paused. After the timer ends or during a break, click **开始计时**. |

### Hide the panel or quit

To save your place while you step away, click **暂停** and then **－**. When you return, click the tray icon and choose **继续**.

Clicking **×** while the countdown is running opens a confirmation dialog. Click **取消** or press Esc to keep the timer running. Choosing **暂停并退出** closes the app. **The next launch starts a fresh session.**

When paused, waiting for a break or on a break, clicking **×** closes the app immediately. Choosing **退出** from the tray menu always quits without confirmation. Unfinished sessions do not count.

### Review your journal and calendar

The panel shows today's pomodoros and break time alongside your all-time totals. Open **历史日历** and select a date to see its records. Single arrows change the month and double arrows change the year. Click **回到今天** to return to today.

A green outline marks today, a red background marks the selected date and a tomato marks a day with records. If a break crosses midnight, each day gets its share of the break.

### Back up and restore your history

In **历史日历**, click **导出备份** and save the `.tsv` file in another folder. The export includes all dates, regardless of which day you selected.

**Restoring a backup replaces your entire history.** Click **导入备份**, select an exported file and review the pomodoro count. Click **确认恢复** to proceed or **取消恢复** to cancel. The app backs up existing records before replacing them. Your current session or break continues uninterrupted.

If you see **历史未保存**, keep the app open. Check that you can write to the app folder and review `tomato-alert.log` there. If you see **历史读取失败**, keep the original file and use a previously exported backup to restore your history.

## Build from source

On Windows, install Visual Studio or Visual Studio Build Tools with the **Desktop development with C++** workload. Open PowerShell in the repository root and run the following command.

```powershell
.\build.ps1 -BuildDirectory (Join-Path $env:TEMP 'tomato-alert-build')
```

Double-click `TomatoAlert.exe` in the repository root to launch it. Run it from a writable folder so it can save settings (`settings.ini`) and history (`history.tsv`) alongside the executable.
