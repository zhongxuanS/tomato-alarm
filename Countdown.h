#pragma once

#include <cstdint>
#include <stdexcept>

enum class ReminderState
{
    Running,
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

        if (state_ == ReminderState::Running && now < deadline_)
        {
            seconds = static_cast<unsigned int>((deadline_ - now + 999) / 1000);
        }

        return seconds;
    }

    std::uint64_t RestSeconds(std::uint64_t now) const
    {
        std::uint64_t seconds = 0;

        //1. 从本轮到时开始计算，停止提醒或延迟刷新都不改变休息起点。
        if (now >= deadline_)
        {
            seconds = (now - deadline_) / 1000;
        }

        return seconds;
    }

    void Advance(std::uint64_t now)
    {
        if (state_ == ReminderState::Running && now >= deadline_)
        {
            state_ = ReminderState::Alerting;
        }
    }

    void Click(std::uint64_t now)
    {
        //1. 先判断是否到时，避免点击恰好发生在刷新之前。
        Advance(now);

        //2. 到时点击进入休息，休息中点击才开始下一轮。
        if (state_ == ReminderState::Alerting)
        {
            state_ = ReminderState::Resting;
        }
        else if (state_ == ReminderState::Resting)
        {
            Start(now);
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
};
