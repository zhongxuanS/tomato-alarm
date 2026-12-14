#include "Countdown.h"
#include "Statistics.h"

#include <cassert>
#include <iostream>

std::int64_t LocalMilliseconds(int year, int month, int day, int hour, int minute, int second = 0)
{
    std::tm time{};
    time.tm_year = year - 1900;
    time.tm_mon = month - 1;
    time.tm_mday = day;
    time.tm_hour = hour;
    time.tm_min = minute;
    time.tm_sec = second;
    time.tm_isdst = -1;
    const std::time_t value = std::mktime(&time);
    assert(value != -1);
    return static_cast<std::int64_t>(value) * 1000;
}

int main()
{
    constexpr std::uint64_t minute = 60000;
    const auto noon = LocalMilliseconds(2026, 12, 11, 12, 0);

    //1. 完整到期只记一次，重复刷新不重复累计，半秒休息也不丢失。
    Statistics stats(minute);
    assert(!stats.Advance(minute - 1, noon - 1, 0));
    assert(stats.Total().pomodoros == 0);
    assert(stats.Advance(minute, noon, 0));
    assert(!stats.Advance(minute, noon, 0));
    assert(stats.Total().pomodoros == 1);
    assert(!stats.Advance(minute + 500, noon + 500, 500));
    assert(!stats.Advance(minute + 1000, noon + 1000, 1000));
    assert(stats.Day(20261211).restMilliseconds == 1000);
    assert(stats.Dirty());
    stats.MarkSaved();
    stats.Advance(minute + 1000, noon + 1000, 1000);
    assert(!stats.Dirty());

    //2. 中途重新计时不算完成，结算休息后开始下一轮保留累计数据。
    Statistics restarted(5 * minute);
    restarted.Advance(minute, noon, 0);
    restarted.BeginRound(6 * minute);
    restarted.Advance(5 * minute, noon + 4 * minute, 0);
    assert(restarted.Total().pomodoros == 0);
    restarted.Advance(6 * minute, noon + 5 * minute, 0);
    restarted.Advance(7 * minute, noon + 6 * minute, minute);
    restarted.BeginRound(8 * minute);
    restarted.Advance(8 * minute, noon + 7 * minute, 0);
    assert(restarted.Total().pomodoros == 2);
    assert(restarted.Total().restMilliseconds == minute);

    //3. 跨午夜休息各计五分钟，延迟刷新仍记在实际完成日期。
    const auto midnight = LocalMilliseconds(2026, 12, 12, 0, 0);
    Statistics overnight(minute);
    overnight.Advance(11 * minute, midnight + 5 * minute, 10 * minute);
    assert(overnight.Day(20261211).pomodoros == 1);
    assert(overnight.Day(20261211).restMilliseconds == 5 * minute);
    assert(overnight.Day(20261212).pomodoros == 0);
    assert(overnight.Day(20261212).restMilliseconds == 5 * minute);
    overnight.Advance(12 * minute, midnight + 6 * minute, 11 * minute);
    assert(overnight.Day(20261212).restMilliseconds == 6 * minute);

    Statistics finishedTomorrow(25 * minute);
    finishedTomorrow.Advance(25 * minute, midnight + 15 * minute, 0);
    assert(finishedTomorrow.Day(20261211).pomodoros == 0);
    assert(finishedTomorrow.Day(20261212).pomodoros == 1);

    //4. 一次刷新跨过年末和多天时，休息仍按各天实际长度拆分。
    const auto yearStart = LocalMilliseconds(2027, 1, 1, 0, 0);
    Statistics yearBoundary(minute);
    yearBoundary.Advance(minute + 2000, yearStart + 1000, 2000);
    assert(yearBoundary.Day(20261231).pomodoros == 1);
    assert(yearBoundary.Day(20261231).restMilliseconds == 1000);
    assert(yearBoundary.Day(20270101).restMilliseconds == 1000);

    const auto multiStart = LocalMilliseconds(2026, 12, 10, 23, 55);
    const auto multiEnd = LocalMilliseconds(2026, 12, 12, 0, 5);
    Statistics multipleDays(minute);
    multipleDays.Advance(minute + static_cast<std::uint64_t>(multiEnd - multiStart), multiEnd, static_cast<std::uint64_t>(multiEnd - multiStart));
    assert(multipleDays.Day(20261210).restMilliseconds == 5 * minute);
    assert(multipleDays.Day(20261211).restMilliseconds == 24 * 60 * minute);
    assert(multipleDays.Day(20261212).restMilliseconds == 5 * minute);

    //5. 保存后重开保留历史，退出到再次启动之间的时间不算休息。
    const std::string saved = overnight.Serialize();
    Statistics reopened(100 * minute);
    assert(reopened.Load(saved));
    assert(reopened.Serialize() == saved);
    assert(!reopened.Dirty());
    reopened.Advance(99 * minute, midnight + 2 * 24 * 60 * minute, 0);
    assert(reopened.Serialize() == saved);
    assert(reopened.Day(20261213).restMilliseconds == 0);

    //6. 无效日期、重复日期、负数、溢出和未知版本全部拒绝，保留已有历史。
    const std::string invalid[] =
    {
        "", "TomatoAlertHistory 2\n", "TomatoAlertHistory 1\ninvalid\n",
        "TomatoAlertHistory 1\n20260229 1 0\n", "TomatoAlertHistory 1\n20261301 1 0\n",
        "TomatoAlertHistory 1\n20261211 -1 0\n", "TomatoAlertHistory 1\n20261211 1 -1\n",
        "TomatoAlertHistory 1\n20261211 1 0 extra\n",
        "TomatoAlertHistory 1\n20261211 1 0\n20261211 2 0\n",
        "TomatoAlertHistory 1\n20261211 18446744073709551616 0\n",
        "TomatoAlertHistory 1\n20261211 18446744073709551615 0\n20261212 1 0\n"
    };
    for (const auto& text : invalid)
    {
        assert(!reopened.Load(text));
        assert(reopened.Serialize() == saved);
    }

    Statistics leapYear(minute);
    assert(leapYear.Load("TomatoAlertHistory 1\n20240229 3 1001\n"));
    assert(leapYear.Day(20240229).pomodoros == 3);
    assert(leapYear.Total().restMilliseconds == 1001);

    //7. 直接修改下轮时长保留本轮截止时间，立即重开先结算再重置统计轮次。
    Countdown countdown(5, 0);
    Statistics integrated(countdown.Deadline());
    countdown.SetIntervalMinutes(1);
    integrated.Advance(minute, noon, countdown.RestMilliseconds(minute));
    assert(integrated.Total().pomodoros == 0);
    countdown.Advance(5 * minute);
    countdown.Click(5 * minute + 15000);
    integrated.Advance(6 * minute, noon + 5 * minute, countdown.RestMilliseconds(6 * minute));
    countdown.ApplyIntervalMinutes(1, 6 * minute);
    integrated.BeginRound(countdown.Deadline());
    assert(integrated.Total().pomodoros == 1);
    assert(integrated.Total().restMilliseconds == 45000);
    integrated.Advance(7 * minute, noon + 6 * minute, countdown.RestMilliseconds(7 * minute));
    assert(integrated.Total().pomodoros == 2);

    //8. 恢复只替换历史，不重开当前番茄，不重复计算已经结算的休息。
    Statistics restored(minute);
    restored.Advance(minute, noon, 0);
    restored.Advance(2 * minute, noon + minute, minute);
    restored.RestoreHistory(leapYear);
    assert(restored.Dirty());
    assert(restored.Total().pomodoros == 3);
    assert(restored.Day(20261211).pomodoros == 0);
    assert(!restored.Advance(2 * minute, noon + minute, minute));
    assert(restored.Total().restMilliseconds == 1001);
    restored.Advance(2 * minute + 1000, noon + minute + 1000, minute + 1000);
    assert(restored.Total().pomodoros == 3);
    assert(restored.Total().restMilliseconds == 2001);
    restored.RestoreHistory(leapYear);
    assert(restored.Total().pomodoros == 3);
    assert(restored.Total().restMilliseconds == 1001);

    Statistics runningRestore(5 * minute);
    runningRestore.Advance(minute, noon, 0);
    runningRestore.RestoreHistory(leapYear);
    assert(!runningRestore.Advance(5 * minute - 1, noon + 4 * minute - 1, 0));
    assert(runningRestore.Advance(5 * minute, noon + 4 * minute, 0));
    assert(runningRestore.Total().pomodoros == 4);

    //9. 计时和暂停时都能提前完成。重复点击不多记番茄，也不重置休息时间。
    for (bool pause : { false, true })
    {
        Countdown early(5, 0);
        Statistics history(early.Deadline());
        if (pause)
        {
            early.TogglePause(minute);
        }

        const auto now = pause ? 6 * minute : 2 * minute;
        const bool finished = early.FinishEarly(now);
        assert(finished);
        assert(early.State() == ReminderState::Resting);
        assert(early.Deadline() == now);

        history.BeginRound(early.Deadline());
        assert(history.Advance(now, noon, early.RestMilliseconds(now)));
        assert(!early.FinishEarly(now + 500));
        assert(!history.Advance(now + 1000, noon + 1000, early.RestMilliseconds(now + 1000)));
        assert(history.Day(20261211).pomodoros == 1);
        assert(history.Total().restMilliseconds == 1000);
    }

    //10. 打开菜单后刚好到期，仍按正常到期处理。
    Countdown due(1, 0);
    assert(!due.FinishEarly(minute));
    due.Advance(minute);
    assert(!due.FinishEarly(minute + 1));
    assert(due.State() == ReminderState::Alerting);

    std::cout << "PASS: completion, early finish, restart, rest, midnight, year boundary, persistence, invalid history, restore without timer reset.\n";
    return 0;
}
