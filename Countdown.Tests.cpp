#include "Countdown.h"

#include <cassert>
#include <iostream>

int main()
{
    constexpr std::uint64_t minute = 60 * 1000;
    Countdown countdown(45, 0);

    //1. 检查启动计时、分钟变化和最后一秒。
    assert(countdown.State() == ReminderState::Running);
    assert(countdown.RemainingSeconds(0) == 2700);
    assert(countdown.RemainingSeconds(minute) == 2640);
    assert(countdown.RemainingSeconds(45 * minute - 1) == 1);
    assert((countdown.RemainingSeconds(45 * minute - 1) + 59) / 60 == 1);
    assert(countdown.RestSeconds(0) == 0);
    assert(countdown.RestSeconds(45 * minute - 1) == 0);
    assert(countdown.RestSeconds(45 * minute) == 0);
    assert(countdown.RestSeconds(45 * minute + 999) == 0);
    assert(countdown.RestSeconds(45 * minute + 1000) == 0);

    countdown.Click(10 * minute);
    assert(countdown.RemainingSeconds(10 * minute) == 2100);

    Countdown longFocus(90, 0);
    assert(longFocus.TimerText(0) == L"90:00");

    //2. 修改间隔不能打断本轮，下一轮才使用新值。
    countdown.SetIntervalMinutes(10);
    assert(countdown.RemainingSeconds(20 * minute) == 1500);
    countdown.Advance(45 * minute);
    assert(countdown.State() == ReminderState::Alerting);
    assert(countdown.RemainingSeconds(45 * minute) == 0);
    countdown.Advance(120 * minute);
    assert(countdown.State() == ReminderState::Alerting);
    assert(countdown.RestSeconds(120 * minute) == 0);

    //3. 从点击时开始休息，重复点击和修改下轮间隔都保留休息起点。
    countdown.Click(120 * minute);
    assert(countdown.State() == ReminderState::Resting);
    assert(countdown.RestSeconds(120 * minute) == 0);
    countdown.SetIntervalMinutes(10);
    countdown.Click(121 * minute);
    assert(countdown.RestSeconds(121 * minute) == 60);

    assert(countdown.TimerText(180 * minute - 1) == L"59:59");
    assert(countdown.TimerText(180 * minute) == L"01:00:00");
    assert(countdown.TimerText(181 * minute + 2000) == L"01:01:02");

    countdown.Advance(480 * minute);
    assert(countdown.RestSeconds(480 * minute) == 360 * 60);

    countdown.ApplyIntervalMinutes(10, 480 * minute);
    assert(countdown.State() == ReminderState::Running);
    assert(countdown.RemainingSeconds(480 * minute) == 600);
    assert(countdown.RestSeconds(480 * minute) == 0);
    assert(countdown.RestSeconds(481 * minute) == 0);

    //4. 图标开始提醒前点击只打开面板，提醒后直接开始下一轮也没有休息记录。
    countdown.Click(490 * minute);
    assert(countdown.State() == ReminderState::Running);
    countdown.Advance(490 * minute);
    assert(countdown.State() == ReminderState::Alerting);
    assert(countdown.RestSeconds(491 * minute) == 0);
    countdown.ApplyIntervalMinutes(10, 491 * minute);
    assert(countdown.RemainingSeconds(491 * minute) == 600);

    //5. 长时间未刷新后仍能提醒，非法间隔不能覆盖原值。
    Countdown resumed(1, 1000);
    resumed.Advance(1000 + 300 * minute);
    assert(resumed.State() == ReminderState::Alerting);
    assert(resumed.RestSeconds(1000 + 300 * minute) == 0);

    for (unsigned int invalid : { 0U, 1000U })
    {
        bool rejected = false;
        try
        {
            countdown.SetIntervalMinutes(invalid);
        }
        catch (const std::out_of_range&)
        {
            rejected = true;
        }

        assert(rejected);
        assert(countdown.IntervalMinutes() == 10);
    }

    //6. 立即生效从当前时刻重新计时，并清零休息计时。
    for (ReminderState state : { ReminderState::Running, ReminderState::Alerting })
    {
        Countdown applied(5, 0);
        if (state == ReminderState::Alerting)
        {
            applied.Advance(5 * minute);
        }

        assert(applied.State() == state);
        applied.ApplyIntervalMinutes(2, 6 * minute);
        assert(applied.IntervalMinutes() == 2);
        assert(applied.State() == ReminderState::Running);
        assert(applied.RemainingSeconds(6 * minute) == 120);
        assert(applied.RestSeconds(6 * minute) == 0);
        assert(applied.RestSeconds(7 * minute) == 0);
        assert(applied.RemainingSeconds(8 * minute - 1) == 1);
        applied.Advance(8 * minute);
        assert(applied.State() == ReminderState::Alerting);
    }

    //7. 立即生效的非法输入不能改变间隔、状态和原截止时间。
    Countdown unchanged(5, 0);
    for (unsigned int invalid : { 0U, 1000U })
    {
        bool rejected = false;
        try
        {
            unchanged.ApplyIntervalMinutes(invalid, minute);
        }
        catch (const std::out_of_range&)
        {
            rejected = true;
        }

        assert(rejected);
        assert(unchanged.IntervalMinutes() == 5);
        assert(unchanged.State() == ReminderState::Running);
        assert(unchanged.RemainingSeconds(minute) == 240);
    }

    //8. 多次暂停保留毫秒精度，离开期间既不到期，也不累计休息。
    Countdown paused(1, 0);
    paused.TogglePause(minute - 250);
    paused.SetIntervalMinutes(5);
    paused.Advance(3 * minute);
    assert(paused.State() == ReminderState::Paused);
    assert(paused.RemainingSeconds(3 * minute) == 1);
    assert(paused.RestSeconds(3 * minute) == 0);

    paused.TogglePause(3 * minute);
    paused.TogglePause(3 * minute + 100);
    paused.TogglePause(4 * minute);
    assert(paused.Deadline() == 4 * minute + 150);
    assert(paused.RemainingSeconds(paused.Deadline() - 1) == 1);
    paused.TogglePause(paused.Deadline());
    assert(paused.State() == ReminderState::Alerting);
    assert(paused.RestSeconds(paused.Deadline() + 1000) == 0);

    std::cout << "PASS: countdown, rest duration, click to start rest, deferred/immediate intervals, deadline clicks, invalid input.\n";
    return 0;
}
