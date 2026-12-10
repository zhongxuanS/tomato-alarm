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
    assert(countdown.RestSeconds(45 * minute + 1000) == 1);

    countdown.Click(10 * minute);
    assert(countdown.RemainingSeconds(10 * minute) == 2100);

    //2. 修改间隔不能打断本轮，下一轮才使用新值。
    countdown.SetIntervalMinutes(10);
    assert(countdown.RemainingSeconds(20 * minute) == 1500);
    countdown.Advance(45 * minute);
    assert(countdown.State() == ReminderState::Alerting);
    assert(countdown.RemainingSeconds(45 * minute) == 0);
    countdown.Advance(120 * minute);
    assert(countdown.State() == ReminderState::Alerting);
    assert(countdown.RestSeconds(120 * minute) == 75 * 60);

    //3. 停止提醒和修改下轮间隔都继续累计休息，开始下一轮才归零。
    countdown.Click(120 * minute);
    assert(countdown.State() == ReminderState::Resting);
    assert(countdown.RestSeconds(120 * minute) == 75 * 60);
    countdown.SetIntervalMinutes(10);
    assert(countdown.RestSeconds(121 * minute) == 76 * 60);
    countdown.Advance(480 * minute);
    assert(countdown.State() == ReminderState::Resting);
    assert(countdown.RestSeconds(480 * minute) == 435 * 60);
    countdown.Click(480 * minute);
    assert(countdown.State() == ReminderState::Running);
    assert(countdown.RemainingSeconds(480 * minute) == 600);
    assert(countdown.RestSeconds(480 * minute) == 0);

    countdown.Click(490 * minute);
    assert(countdown.State() == ReminderState::Resting);
    assert(countdown.RestSeconds(491 * minute) == 60);

    //4. 长时间未刷新后仍能提醒，非法间隔不能覆盖原值。
    Countdown resumed(1, 1000);
    resumed.Advance(1000 + 300 * minute);
    assert(resumed.State() == ReminderState::Alerting);
    assert(resumed.RestSeconds(1000 + 300 * minute) == 299 * 60);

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

    //5. 立即生效在计时、提醒和休息中都从当前时刻重新计时。
    for (ReminderState state : { ReminderState::Running, ReminderState::Alerting, ReminderState::Resting })
    {
        Countdown applied(5, 0);
        if (state == ReminderState::Alerting || state == ReminderState::Resting)
        {
            applied.Advance(5 * minute);
        }

        if (state == ReminderState::Resting)
        {
            applied.Click(5 * minute);
        }

        assert(applied.State() == state);
        applied.ApplyIntervalMinutes(2, 6 * minute);
        assert(applied.IntervalMinutes() == 2);
        assert(applied.State() == ReminderState::Running);
        assert(applied.RemainingSeconds(6 * minute) == 120);
        assert(applied.RestSeconds(6 * minute) == 0);
        assert(applied.RemainingSeconds(8 * minute - 1) == 1);
        applied.Advance(8 * minute);
        assert(applied.State() == ReminderState::Alerting);
    }

    //6. 立即生效的非法输入不能改变间隔、状态和原截止时间。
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

    std::cout << "PASS: countdown, rest duration, manual rest, deferred/immediate intervals, deadline clicks, invalid input.\n";
    return 0;
}
