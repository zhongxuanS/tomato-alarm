#pragma once

#include <cstdint>
#include <cwchar>
#include <iterator>
#include <stdexcept>
#include <string>

enum class ReminderState
{
    Running,
    Paused,
    Alerting,
    Resting
};

class Countdown
{
public:
    Countdown(unsigned int minutes, std::uint64_t now)
    {
        SetIntervalMinutes(minutes);
        Start(now);
    }

    ReminderState State() const
    {
        return state_;
    }

    unsigned int IntervalMinutes() const
    {
        return intervalMinutes_;
    }

    std::uint64_t Deadline() const
    {
        return deadline_;
    }

    void SetIntervalMinutes(unsigned int minutes)
    {
        if (minutes < 1 || minutes > 999)
        {
            throw std::out_of_range("interval minutes must be between 1 and 999");
        }

        intervalMinutes_ = minutes;
    }

    void ApplyIntervalMinutes(unsigned int minutes, std::uint64_t now)
    {
        SetIntervalMinutes(minutes);
        Start(now);
    }

    unsigned int RemainingSeconds(std::uint64_t now) const
    {
        unsigned int seconds = 0;

        if (state_ == ReminderState::Paused)
        {
            now = pausedAt_;
        }

        if (now < deadline_ && (state_ == ReminderState::Running || state_ == ReminderState::Paused))
        {
            seconds = static_cast<unsigned int>((deadline_ - now + 999) / 1000);
        }

        return seconds;
    }

    std::uint64_t RestMilliseconds(std::uint64_t now) const
    {
        std::uint64_t elapsed = 0;
        if (state_ == ReminderState::Resting && now >= restStartedAt_)
        {
            elapsed = now - restStartedAt_;
        }

        return elapsed;
    }

    std::uint64_t RestSeconds(std::uint64_t now) const
    {
        return RestMilliseconds(now) / 1000;
    }

    std::wstring TimerText(std::uint64_t now) const
    {
        //1. 休息时取已休息的秒数，其他状态取剩余秒数。
        const bool resting = state_ == ReminderState::Resting;
        const std::uint64_t seconds = resting ? RestSeconds(now) : RemainingSeconds(now);

        //2. 休息满一小时后显示时分秒，专注倒计时保留总分钟数。
        wchar_t text[32]{};
        if (resting && seconds >= 3600)
        {
            std::swprintf(text, std::size(text), L"%02llu:%02llu:%02llu",
                seconds / 3600, seconds / 60 % 60, seconds % 60);
        }
        else
        {
            std::swprintf(text, std::size(text), L"%02llu:%02llu", seconds / 60, seconds % 60);
        }

        return text;
    }

    void Advance(std::uint64_t now)
    {
        if (state_ == ReminderState::Running && now >= deadline_)
        {
            state_ = ReminderState::Alerting;
        }
    }

    void TogglePause(std::uint64_t now)
    {
        //1. 到期的番茄进入提醒状态，等待点击托盘图标。
        Advance(now);

        //2. 暂停时记住时刻，继续时将截止时间推迟相同的时长。
        if (state_ == ReminderState::Running)
        {
            pausedAt_ = now;
            state_ = ReminderState::Paused;
        }
        else if (state_ == ReminderState::Paused)
        {
            deadline_ += now - pausedAt_;
            state_ = ReminderState::Running;
        }
    }

    bool FinishEarly(std::uint64_t now)
    {
        //1. 已到期或正在休息时，保留原来的完成时间和休息起点。
        if (RemainingSeconds(now) == 0)
        {
            return false;
        }

        //2. 把点击时刻作为本轮截止时间，直接开始休息。
        deadline_ = now;
        state_ = ReminderState::Alerting;
        Click(now);
        return true;
    }

    void Click(std::uint64_t now)
    {
        if (state_ == ReminderState::Alerting)
        {
            restStartedAt_ = now;
            state_ = ReminderState::Resting;
        }
    }

private:
    void Start(std::uint64_t now)
    {
        deadline_ = now + static_cast<std::uint64_t>(intervalMinutes_) * 60 * 1000;
        state_ = ReminderState::Running;
    }

    ReminderState state_ = ReminderState::Running;
    unsigned int intervalMinutes_ = 45;
    std::uint64_t deadline_ = 0;
    std::uint64_t pausedAt_ = 0;
    std::uint64_t restStartedAt_ = 0;
};
