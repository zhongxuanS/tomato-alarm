#include "Calendar.h"

#include <cassert>
#include <iostream>

int main()
{
    CalendarMonth calendar;

    //1. 周一开头且固定六行，跨年补齐相邻月份的日期。
    assert(calendar.Select(20261211));
    const auto december = calendar.Dates();
    assert(december.size() == 42);
    assert(december.front() == 20261130);
    assert(december[11] == 20261211);
    assert(december.back() == 20270110);

    //2. 闰年选日和跨月移动不能生成不存在的日期。
    assert(calendar.Select(20240131));
    assert(calendar.Move(1));
    assert(calendar.Selected() == 20240229);
    assert(calendar.Dates()[31] == 20240229);
    assert(calendar.Move(12));
    assert(calendar.Selected() == 20250228);
    assert(!calendar.Select(20250229));
    assert(calendar.Selected() == 20250228);
    assert(calendar.Move(-13));
    assert(calendar.Selected() == 20240128);

    //3. 键盘按天或按周移动，正确经过月末、闰日和年末。
    assert(calendar.Select(20240228));
    assert(calendar.MoveDays(1));
    assert(calendar.Selected() == 20240229);
    assert(calendar.MoveDays(1));
    assert(calendar.Selected() == 20240301);
    assert(calendar.MoveDays(-7));
    assert(calendar.Selected() == 20240223);
    assert(calendar.Select(20261231));
    assert(calendar.MoveDays(1));
    assert(calendar.Selected() == 20270101);

    //4. 历史范围外的导航和非法日期不改变当前选日。
    assert(calendar.Select(19700101));
    assert(!calendar.Move(-1));
    assert(!calendar.MoveDays(-1));
    assert(calendar.Selected() == 19700101);
    assert(calendar.Dates().front() == 19691229);
    assert(calendar.Select(30001231));
    assert(!calendar.Move(1));
    assert(!calendar.MoveDays(1));
    for (int date : { 20260001, 20261301, 20260431, 19691231, 30010101 })
    {
        assert(!calendar.Select(date));
        assert(calendar.Selected() == 30001231);
    }

    std::cout << "PASS: calendar grid, leap year, month/year navigation, keyboard dates, boundaries.\n";
    return 0;
}
