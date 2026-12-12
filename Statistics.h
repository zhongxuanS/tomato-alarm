#pragma once

#include <charconv>
#include <cstdint>
#include <ctime>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

struct DayStatistics
{
    std::uint64_t pomodoros = 0;
    std::uint64_t restMilliseconds = 0;
};

class Statistics
{
public:
    explicit Statistics(std::uint64_t deadline)
    {
        BeginRound(deadline);
    }

    void BeginRound(std::uint64_t deadline)
    {
        deadline_ = deadline;
        recordedRest_ = 0;
        completed_ = false;
    }

    bool Advance(std::uint64_t now, std::int64_t wallMilliseconds, std::uint64_t roundRestMilliseconds)
    {
        bool completedNow = false;
        if (now < deadline_)
        {
            return completedNow;
        }

        //1. 按实际到期日期记一次，延迟刷新和重复刷新都不增加番茄数。
        if (!completed_)
        {
            const auto completedAt = wallMilliseconds - static_cast<std::int64_t>(now - deadline_);
            ++days_[DateKey(completedAt)].pomodoros;
            completed_ = true;
            completedNow = true;
            dirty_ = true;
        }

        //2. 只累计上次结算后的休息，跨午夜的部分分别记入对应日期。
        if (roundRestMilliseconds > recordedRest_)
        {
            const auto elapsed = static_cast<std::int64_t>(roundRestMilliseconds - recordedRest_);
            AddRest(wallMilliseconds - elapsed, wallMilliseconds);
            recordedRest_ = roundRestMilliseconds;
            dirty_ = true;
        }

        return completedNow;
    }

    DayStatistics Day(int date) const
    {
        DayStatistics result;
        const auto found = days_.find(date);
        if (found != days_.end())
        {
            result = found->second;
        }

        return result;
    }

    DayStatistics Total() const
    {
        DayStatistics result;
        for (const auto& day : days_)
        {
            result.pomodoros += day.second.pomodoros;
            result.restMilliseconds += day.second.restMilliseconds;
        }

        return result;
    }

    bool Dirty() const
    {
        return dirty_;
    }

    void MarkSaved()
    {
        dirty_ = false;
    }

    void RestoreHistory(const Statistics& backup)
    {
        days_ = backup.days_;
        dirty_ = true;
    }

    std::string Serialize() const
    {
        std::ostringstream output;
        output << "TomatoAlertHistory 1\n";
        for (const auto& day : days_)
        {
            output << day.first << '\t' << day.second.pomodoros << '\t'
                << day.second.restMilliseconds << '\n';
        }

        return output.str();
    }

    bool Load(const std::string& text)
    {
        //1. 先完整校验文件，任意一行错误都保留原来的全部记录。
        std::istringstream input(text);
        std::string line;
        if (!std::getline(input, line) || line != "TomatoAlertHistory 1")
        {
            return false;
        }

        std::map<int, DayStatistics> loaded;
        DayStatistics total;
        while (std::getline(input, line))
        {
            std::istringstream row(line);
            std::string dateText;
            std::string countText;
            std::string restText;
            std::string extra;
            if (!(row >> dateText >> countText >> restText) || (row >> extra))
            {
                return false;
            }

            std::uint64_t date = 0;
            DayStatistics day;
            if (!ParseNumber(dateText, date) || date > 30001231 || !ValidDate(static_cast<int>(date))
                || !ParseNumber(countText, day.pomodoros) || !ParseNumber(restText, day.restMilliseconds)
                || loaded.count(static_cast<int>(date)) != 0
                || day.pomodoros > (std::numeric_limits<std::uint64_t>::max)() - total.pomodoros
                || day.restMilliseconds > (std::numeric_limits<std::uint64_t>::max)() - total.restMilliseconds)
            {
                return false;
            }

            total.pomodoros += day.pomodoros;
            total.restMilliseconds += day.restMilliseconds;
            loaded.emplace(static_cast<int>(date), day);
        }

        //2. 全部记录有效后再替换，读入历史不恢复上次退出前的休息计时。
        days_ = std::move(loaded);
        dirty_ = false;
        return true;
    }

    static int DateKey(std::int64_t wallMilliseconds)
    {
        const std::tm local = LocalTime(wallMilliseconds);
        return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
    }

private:
    static bool ParseNumber(const std::string& text, std::uint64_t& value)
    {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size();
    }

    static bool ValidDate(int date)
    {
        const int year = date / 10000;
        const int month = date / 100 % 100;
        const int day = date % 100;
        if (year < 1970 || year > 3000 || month < 1 || month > 12)
        {
            return false;
        }

        const int lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
        const int length = lengths[month - 1] + (month == 2 && leap ? 1 : 0);
        return day >= 1 && day <= length;
    }

    static std::tm LocalTime(std::int64_t wallMilliseconds)
    {
        const std::time_t seconds = static_cast<std::time_t>(wallMilliseconds / 1000);
        std::tm local{};
        if (localtime_s(&local, &seconds) != 0)
        {
            throw std::runtime_error("cannot convert statistics timestamp to local time");
        }

        return local;
    }

    void AddRest(std::int64_t start, std::int64_t end)
    {
        while (start < end)
        {
            std::tm midnight = LocalTime(start);
            midnight.tm_hour = 0;
            midnight.tm_min = 0;
            midnight.tm_sec = 0;
            midnight.tm_mday += 1;
            midnight.tm_isdst = -1;
            const std::int64_t nextDay = static_cast<std::int64_t>(std::mktime(&midnight)) * 1000;
            if (nextDay <= start)
            {
                throw std::runtime_error("cannot find next local midnight for statistics");
            }

            const std::int64_t stop = end < nextDay ? end : nextDay;
            days_[DateKey(start)].restMilliseconds += static_cast<std::uint64_t>(stop - start);
            start = stop;
        }
    }

    std::map<int, DayStatistics> days_;
    std::uint64_t deadline_ = 0;
    std::uint64_t recordedRest_ = 0;
    bool completed_ = false;
    bool dirty_ = false;
};
