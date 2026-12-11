#pragma once

#include <array>

class CalendarMonth
{
public:
    static int DaysInMonth(int year, int month)
    {
        const int lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
        return lengths[month - 1] + (month == 2 && leap ? 1 : 0);
    }

    bool Select(int date)
    {
        const int year = date / 10000;
        const int month = date / 100 % 100;
        const int day = date % 100;
        if (year < 1970 || year > 3000 || month < 1 || month > 12
            || day < 1 || day > DaysInMonth(year, month))
        {
            return false;
        }

        selected_ = date;
        return true;
    }

    bool Move(int months)
    {
        const int target = Year() * 12 + Month() - 1 + months;
        if (target < 1970 * 12 || target > 3000 * 12 + 11)
        {
            return false;
        }

        const int year = target / 12;
        const int month = target % 12 + 1;
        const int limit = DaysInMonth(year, month);
        const int day = selected_ % 100 < limit ? selected_ % 100 : limit;
        return Select(year * 10000 + month * 100 + day);
    }

    int Selected() const
    {
        return selected_;
    }

    bool MoveDays(int days)
    {
        int year = Year();
        int month = Month();
        int day = selected_ % 100;
        while (days != 0)
        {
            if (days > 0)
            {
                ++day;
                --days;
                if (day > DaysInMonth(year, month))
                {
                    day = 1;
                    if (++month > 12)
                    {
                        month = 1;
                        ++year;
                    }
                }
            }
            else
            {
                --day;
                ++days;
                if (day == 0)
                {
                    if (--month == 0)
                    {
                        month = 12;
                        --year;
                    }

                    day = DaysInMonth(year, month);
                }
            }
        }

        return Select(year * 10000 + month * 100 + day);
    }

    int Year() const
    {
        return selected_ / 10000;
    }

    int Month() const
    {
        return selected_ / 100 % 100;
    }

    std::array<int, 42> Dates() const
    {
        //1. 周一作为第一列，使用公历规则确定当月第一天的位置。
        const int offsets[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
        int year = Year() - (Month() < 3 ? 1 : 0);
        const int sunday = (year + year / 4 - year / 100 + year / 400 + offsets[Month() - 1] + 1) % 7;
        int day = 1 - (sunday + 6) % 7;
        int month = Month();
        year = Year();
        if (day <= 0)
        {
            if (--month == 0)
            {
                month = 12;
                --year;
            }

            day += DaysInMonth(year, month);
        }

        //2. 固定六行七列，首尾补足相邻月份，跨月选日仍保留真实日期。
        std::array<int, 42> dates{};
        for (auto& date : dates)
        {
            date = year * 10000 + month * 100 + day;
            if (++day > DaysInMonth(year, month))
            {
                day = 1;
                if (++month > 12)
                {
                    month = 1;
                    ++year;
                }
            }
        }

        return dates;
    }

private:
    int selected_ = 19700101;
};
