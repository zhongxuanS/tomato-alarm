#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objidl.h>
#include <oleacc.h>
#include <gdiplus.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string>

#include "Countdown.h"
#include "resource.h"

namespace
{
    constexpr UINT TrayMessage = WM_APP + 1;
    constexpr UINT_PTR TimerId = 1;
    const Gdiplus::Color PanelBackground(255, 241, 245, 239);
    std::wstring logPath;

    void WriteLog(const wchar_t* level, const std::wstring& message, DWORD code = ERROR_SUCCESS)
    {
        SYSTEMTIME time{};
        GetLocalTime(&time);
        wchar_t timestamp[32]{};
        swprintf_s(timestamp, L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth,
            time.wDay, time.wHour, time.wMinute, time.wSecond);
        std::wstring line = std::wstring(timestamp) + L" [" + level + L"] " + message;

        if (code != ERROR_SUCCESS)
        {
            line += L" code=" + std::to_wstring(code);
        }

        line += L"\r\n";
        int length = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (length <= 0)
        {
            OutputDebugStringW(line.c_str());
            return;
        }

        std::string utf8(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, &utf8[0], length, nullptr, nullptr);
        HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

        if (file == INVALID_HANDLE_VALUE)
        {
            OutputDebugStringW(line.c_str());
            return;
        }

        DWORD written = 0;
        if (!WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size() - 1), &written, nullptr))
        {
            OutputDebugStringW(line.c_str());
        }

        CloseHandle(file);
    }

    bool ParseInterval(const wchar_t* text, unsigned int& minutes)
    {
        bool valid = false;
        wchar_t* end = nullptr;
        unsigned long value = std::wcstoul(text, &end, 10);

        if (end != text && *end == L'\0' && value >= 1 && value <= 999)
        {
            minutes = static_cast<unsigned int>(value);
            valid = true;
        }

        return valid;
    }

    unsigned int LoadInterval(const std::wstring& path)
    {
        unsigned int minutes = 45;
        wchar_t value[64]{};
        GetPrivateProfileStringW(L"Reminder", L"IntervalMinutes", L"45", value,
            static_cast<DWORD>(std::size(value)), path.c_str());

        if (!ParseInterval(value, minutes))
        {
            WriteLog(L"Warning", L"间隔配置无效，使用默认 45 分钟。");
        }

        return minutes;
    }

    bool SaveSetting(const std::wstring& path, const wchar_t* key, const std::wstring& value)
    {
        //1. 修改已有设置前保留备份，临时副本保留其他配置项。
        const std::wstring temporaryPath = path + L".tmp";
        DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES)
        {
            if (!CopyFileW(path.c_str(), (path + L".bak").c_str(), FALSE))
            {
                DWORD error = GetLastError();
                WriteLog(L"Error", L"备份提醒设置失败，取消保存。", error);
                return false;
            }

            if (!CopyFileW(path.c_str(), temporaryPath.c_str(), FALSE))
            {
                DWORD error = GetLastError();
                WriteLog(L"Error", L"创建配置临时副本失败，取消保存。", error);
                return false;
            }
        }
        else
        {
            DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND)
            {
                WriteLog(L"Error", L"检查原配置失败，取消保存。", error);
                return false;
            }

            if (!DeleteFileW(temporaryPath.c_str()))
            {
                error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND)
                {
                    WriteLog(L"Error", L"清理旧临时配置失败，取消保存。", error);
                    return false;
                }
            }
        }

        //2. 新设置完整写入临时副本后，再替换正式配置。
        if (!WritePrivateProfileStringW(L"Reminder", key, value.c_str(), temporaryPath.c_str()))
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"写入提醒设置失败，保留原配置。", error);
            return false;
        }

        // 此接口刷新缓存时也返回 0，不按写入失败处理。
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, temporaryPath.c_str());

        if (!MoveFileExW(temporaryPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"替换提醒设置失败，保留原配置。", error);
            return false;
        }

        return true;
    }

    void DrawPixelTime(Gdiplus::Graphics& graphics, const std::wstring& text,
        const Gdiplus::Rect& bounds, Gdiplus::Color color)
    {
        //1. 数字和冒号共用 3 × 5 点阵，按整数倍居中，避免方块边缘模糊。
        constexpr unsigned char glyphs[][5] =
        {
            {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7},
            {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7},
            {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7},
            {7, 5, 7, 1, 7}, {0, 1, 0, 1, 0}
        };
        if (text.empty() || text.find_first_not_of(L"0123456789:") != std::wstring::npos)
        {
            return;
        }

        const int columns = static_cast<int>(text.size()) * 4 - 1
            - static_cast<int>(std::count(text.begin(), text.end(), L':')) * 2;
        const int pixel = (std::min)(bounds.Width / columns, bounds.Height / 5);
        if (pixel <= 0)
        {
            return;
        }

        int left = bounds.X + (bounds.Width - columns * pixel) / 2;
        const int top = bounds.Y + (bounds.Height - 5 * pixel) / 2;
        Gdiplus::SolidBrush brush(color);
        const Gdiplus::SmoothingMode previous = graphics.GetSmoothingMode();
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);

        //2. 每个亮点直接画成实心方块，托盘和面板使用同一套数字。
        for (wchar_t character : text)
        {
            const int index = character == L':' ? 10 : character - L'0';
            const int width = character == L':' ? 1 : 3;
            for (int row = 0; row < 5; ++row)
            {
                for (int column = 0; column < width; ++column)
                {
                    if ((glyphs[index][row] & (1 << (width - column - 1))) != 0)
                    {
                        graphics.FillRectangle(&brush, left + column * pixel, top + row * pixel,
                            pixel, pixel);
                    }
                }
            }

            left += (width + 1) * pixel;
        }

        graphics.SetSmoothingMode(previous);
    }

    HICON CreateTrayIcon(const std::wstring& label, Gdiplus::Color color, int size)
    {
        HICON icon = nullptr;
        Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);

        //1. 按托盘实际尺寸绘制底色，保持数字与背景的对比。
        {
            Gdiplus::Graphics graphics(&bitmap);
            graphics.ScaleTransform(size / 32.0f, size / 32.0f);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

            //2. 番茄闹钟按 16 × 16 像素绘制，到时交替显示透明帧。
            if (label == L"tomato-clock")
            {
                constexpr char sprite[][17] =
                {
                    "0000001100000000", "0000014410000000",
                    "0111014541011100", "1222101410122210",
                    "0111011111101110", "0000122222210000",
                    "0001277722221000", "0012266666622100",
                    "0127666616662210", "0122666616662310",
                    "0122666611162310", "0122666666662310",
                    "0012266666623100", "0001223333331000",
                    "0000111111110000", "0001100000011000"
                };
                // 调色板依次为透明、轮廓、番茄红、阴影、绿叶、嫩叶、表盘和高光。
                const Gdiplus::Color palette[] =
                {
                    Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(255, 65, 39, 38),
                    color, Gdiplus::Color(255, 177, 45, 47), Gdiplus::Color(255, 47, 139, 69),
                    Gdiplus::Color(255, 129, 205, 82), Gdiplus::Color(255, 255, 242, 200),
                    Gdiplus::Color(255, 255, 150, 118)
                };
                graphics.ResetTransform();
                graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
                for (int row = 0; row < 16; ++row)
                {
                    for (int column = 0; column < 16; ++column)
                    {
                        const int tone = sprite[row][column] - '0';
                        if (tone != 0)
                        {
                            Gdiplus::SolidBrush brush(palette[tone]);
                            const int left = column * size / 16;
                            const int top = row * size / 16;
                            graphics.FillRectangle(&brush, left, top,
                                (column + 1) * size / 16 - left, (row + 1) * size / 16 - top);
                        }
                    }
                }
            }
            else if (label != L"blank")
            {
                Gdiplus::SolidBrush background(color);
                Gdiplus::SolidBrush foreground(Gdiplus::Color(255, 255, 255, 255));
                if (label == L"pause")
                {
                    graphics.FillEllipse(&background, 0.5f, 0.5f, 31.0f, 31.0f);
                    graphics.FillRectangle(&foreground, 10, 9, 4, 14);
                    graphics.FillRectangle(&foreground, 18, 9, 4, 14);
                }
                else
                {
                    graphics.ResetTransform();
                    graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
                    graphics.FillRectangle(&background, 2, 0, size - 4, size);
                    graphics.FillRectangle(&background, 0, 2, size, size - 4);
                    DrawPixelTime(graphics, label, Gdiplus::Rect(1, 1, size - 2, size - 2),
                        Gdiplus::Color(255, 255, 255, 255));
                }
            }
        }

        Gdiplus::Status status = bitmap.GetHICON(&icon);
        if (status != Gdiplus::Ok)
        {
            WriteLog(L"Error", L"生成托盘图标失败，GDI+ 状态码。", status);
            return nullptr;
        }

        return icon;
    }

    void DrawRoundedRectangle(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds,
        float radius, Gdiplus::Color fill, Gdiplus::Color border)
    {
        const float diameter = radius * 2;
        Gdiplus::GraphicsPath path;
        if (radius <= 0)
        {
            Gdiplus::SolidBrush brush(fill);
            graphics.FillRectangle(&brush, bounds);
            if (border.GetAlpha() != 0)
            {
                Gdiplus::Pen pen(border, 2.0f);
                graphics.DrawRectangle(&pen, bounds);
            }

            return;
        }

        path.AddArc(bounds.X, bounds.Y, diameter, diameter, 180, 90);
        path.AddArc(bounds.GetRight() - diameter, bounds.Y, diameter, diameter, 270, 90);
        path.AddArc(bounds.GetRight() - diameter, bounds.GetBottom() - diameter, diameter, diameter, 0, 90);
        path.AddArc(bounds.X, bounds.GetBottom() - diameter, diameter, diameter, 90, 90);
        path.CloseFigure();

        Gdiplus::SolidBrush brush(fill);
        graphics.FillPath(&brush, &path);
        if (border.GetAlpha() != 0)
        {
            Gdiplus::Pen pen(border, 1.0f);
            graphics.DrawPath(&pen, &path);
        }
    }

    class TrayApplication
    {
    public:
        HINSTANCE instance = nullptr;
        HWND window = nullptr;
        UINT taskbarCreated = 0;

        explicit TrayApplication(const std::wstring& directory)
            : configPath_(directory + L"settings.ini"), countdown_(LoadInterval(configPath_), GetTickCount64())
        {
        }

        ~TrayApplication()
        {
            RemoveTray();

            if (dialog_ != nullptr)
            {
                DestroyWindow(dialog_);
            }

            if (icon_ != nullptr)
            {
                DestroyIcon(icon_);
            }

            if (pixelInputFont_ != nullptr)
            {
                DeleteObject(pixelInputFont_);
            }

            if (pixelFontResource_ != nullptr)
            {
                RemoveFontMemResourceEx(pixelFontResource_);
            }
        }

        bool Initialize()
        {
            //1. 字体只在本进程加载，失败时保留系统字体和正常计时。
            HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(IDR_PIXEL_FONT), RT_RCDATA);
            HGLOBAL loaded = resource != nullptr ? LoadResource(instance, resource) : nullptr;
            void* fontData = loaded != nullptr ? LockResource(loaded) : nullptr;
            const DWORD fontSize = resource != nullptr ? SizeofResource(instance, resource) : 0;
            Gdiplus::Status fontStatus = Gdiplus::InvalidParameter;
            if (fontData != nullptr && fontSize != 0)
            {
                fontStatus = pixelFonts_.AddMemoryFont(fontData, fontSize);
                DWORD count = 0;
                pixelFontResource_ = AddFontMemResourceEx(fontData, fontSize, nullptr, &count);
            }

            if (fontStatus == Gdiplus::Ok)
            {
                pixelFontReady_ = true;
                WriteLog(L"Info", L"已加载内置中文像素字体。");
            }
            else
            {
                WriteLog(L"Warning", L"加载中文像素字体失败，保留系统字体，GDI+ 状态码。", fontStatus);
            }

            //2. 图标注册失败时保留定时重试，兼容桌面尚未准备好的情况。
            RefreshTray(GetTickCount64());

            if (SetTimer(window, TimerId, 500, nullptr) == 0)
            {
                DWORD error = GetLastError();
                WriteLog(L"Error", L"启动提醒定时器失败。", error);
                return false;
            }

            WriteLog(L"Info", L"启动计时，间隔分钟=" + std::to_wstring(countdown_.IntervalMinutes()));
            Click();
            return true;
        }

        void Tick()
        {
            const ULONGLONG now = GetTickCount64();
            const ReminderState previous = countdown_.State();
            countdown_.Advance(now);

            if (previous != countdown_.State())
            {
                WriteLog(L"Info", L"本轮到时，开始累计休息时间，托盘像素番茄闹钟每半秒亮灭一次。");
            }

            RefreshTray(now);
            RefreshPanel(now);
        }

        void Click()
        {
            //1. 面板只创建一次，后续单击托盘都显示同一个窗口。
            if (dialog_ == nullptr)
            {
                HWND dialog = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS), window,
                    SettingsProcedure, reinterpret_cast<LPARAM>(this));
                if (dialog == nullptr)
                {
                    DWORD error = GetLastError();
                    WriteLog(L"Error", L"打开提醒面板失败。", error);
                    MessageBoxW(window, L"无法打开提醒面板。", L"休息提醒", MB_OK | MB_ICONERROR);
                    return;
                }
            }

            //2. 打开面板只展示状态，不改变当前计时或休息状态。
            RefreshPanel(GetTickCount64());
            ShowWindow(dialog_, IsIconic(dialog_) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(dialog_);
        }

        bool ProcessDialogMessage(MSG& message)
        {
            return dialog_ != nullptr && IsDialogMessageW(dialog_, &message);
        }

        void MeasureTrayMenu(MEASUREITEMSTRUCT& item)
        {
            const UINT size = static_cast<UINT>(PanelTextSize());
            const auto* entry = reinterpret_cast<const MSAAMENUINFO*>(item.itemData);
            item.itemWidth = size * (entry->cchWText + 2);
            item.itemHeight = size * 2;
        }

        void DrawTrayMenu(const DRAWITEMSTRUCT& item)
        {
            //1. 菜单沿用面板的像素字体和配色，选中项用番茄红突出显示。
            const bool selected = (item.itemState & ODS_SELECTED) != 0;
            const Gdiplus::Color fill = selected ? Gdiplus::Color(255, 207, 69, 49) : PanelBackground;
            const Gdiplus::Color text = selected
                ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 36, 48, 44);
            Gdiplus::Graphics graphics(item.hDC);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            const Gdiplus::RectF bounds(static_cast<float>(item.rcItem.left),
                static_cast<float>(item.rcItem.top), static_cast<float>(item.rcItem.right - item.rcItem.left),
                static_cast<float>(item.rcItem.bottom - item.rcItem.top));
            DrawRoundedRectangle(graphics, bounds, 0, fill, Gdiplus::Color(255, 65, 73, 57));

            //2. 保留系统菜单的键盘导航，文字和高亮区域由程序绘制。
            const float size = PanelTextSize();
            Gdiplus::Font font(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI",
                size, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel, pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::SolidBrush brush(text);
            Gdiplus::StringFormat format;
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintSingleBitPerPixelGridFit);
            const auto* entry = reinterpret_cast<const MSAAMENUINFO*>(item.itemData);
            graphics.DrawString(entry->pszWText, -1, &font, Gdiplus::RectF(bounds.X + size / 2,
                bounds.Y, bounds.Width - size, bounds.Height), &format, &brush);
        }

        void ShowTrayMenu(POINT point)
        {
            //1. 菜单保留文字名称和系统交互，只接管外观绘制。
            wchar_t nextLabel[128] = L"开始下一个番茄钟";
            const ULONGLONG menuNow = GetTickCount64();
            if (countdown_.RemainingSeconds(menuNow) == 0)
            {
                const std::uint64_t seconds = countdown_.RestSeconds(menuNow);
                swprintf_s(nextLabel, L"开始下一轮（已休息 %llu 分 %llu 秒）", seconds / 60, seconds % 60);
            }

            wchar_t exitLabel[] = L"退出";
            MSAAMENUINFO nextInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::wcslen(nextLabel)), nextLabel };
            MSAAMENUINFO exitInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::size(exitLabel) - 1), exitLabel };
            HMENU menu = CreatePopupMenu();
            if (menu == nullptr || !AppendMenuW(menu, MF_STRING, IDM_NEXT, nextLabel)
                || !AppendMenuW(menu, MF_STRING, IDM_EXIT, exitLabel))
            {
                DWORD error = GetLastError();
                if (menu != nullptr)
                {
                    DestroyMenu(menu);
                }

                WriteLog(L"Error", L"创建托盘菜单失败。", error);
                return;
            }

            HBRUSH background = CreateSolidBrush(RGB(241, 245, 239));
            MENUINFO style{};
            style.cbSize = sizeof(style);
            style.fMask = MIM_BACKGROUND | MIM_STYLE;
            style.hbrBack = background;
            style.dwStyle = MNS_NOCHECK;
            MENUITEMINFOW itemStyle{};
            itemStyle.cbSize = sizeof(itemStyle);
            itemStyle.fMask = MIIM_FTYPE | MIIM_DATA;
            itemStyle.fType = MFT_OWNERDRAW;
            itemStyle.dwItemData = reinterpret_cast<ULONG_PTR>(&nextInfo);
            MENUITEMINFOW exitStyle = itemStyle;
            exitStyle.dwItemData = reinterpret_cast<ULONG_PTR>(&exitInfo);
            if (background == nullptr || !SetMenuInfo(menu, &style)
                || !SetMenuItemInfoW(menu, IDM_NEXT, FALSE, &itemStyle)
                || !SetMenuItemInfoW(menu, IDM_EXIT, FALSE, &exitStyle))
            {
                DWORD error = GetLastError();
                DestroyMenu(menu);
                if (background != nullptr)
                {
                    DeleteObject(background);
                }

                WriteLog(L"Error", L"设置像素托盘菜单失败。", error);
                return;
            }

            //2. 菜单锚定托盘图标上沿，向屏幕内侧展开并避开图标。
            NOTIFYICONIDENTIFIER identifier{};
            identifier.cbSize = sizeof(identifier);
            identifier.hWnd = window;
            identifier.uID = 1;
            TPMPARAMS placement{};
            placement.cbSize = sizeof(placement);
            TPMPARAMS* exclusion = nullptr;
            HRESULT result = Shell_NotifyIconGetRect(&identifier, &placement.rcExclude);
            if (SUCCEEDED(result))
            {
                point.x = placement.rcExclude.right;
                point.y = placement.rcExclude.top;
                exclusion = &placement;
            }
            else
            {
                WriteLog(L"Debug", L"获取托盘图标位置失败，改用鼠标位置。", static_cast<DWORD>(result));
                if (!GetCursorPos(&point))
                {
                    DWORD error = GetLastError();
                    DestroyMenu(menu);
                    DeleteObject(background);
                    WriteLog(L"Error", L"获取鼠标位置失败，取消显示托盘菜单。", error);
                    return;
                }
            }

            SetForegroundWindow(window);
            UINT command = TrackPopupMenuEx(menu,
                TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL,
                point.x, point.y, window, exclusion);
            DestroyMenu(menu);
            DeleteObject(background);
            PostMessageW(window, WM_NULL, 0, 0);

            //3. 直接开始完整的下一轮，不必先进入休息。
            if (command == IDM_NEXT)
            {
                const ULONGLONG now = GetTickCount64();
                countdown_.ApplyIntervalMinutes(countdown_.IntervalMinutes(), now);
                WriteLog(L"Info", L"通过托盘开始下一个番茄钟，间隔分钟="
                    + std::to_wstring(countdown_.IntervalMinutes()));
                SetPanelStatus(L"新一轮已开始，到时提醒你休息。");
                RefreshTray(now);
                RefreshPanel(now);
            }
            else if (command == IDM_EXIT)
            {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
        }

        void RestoreTray()
        {
            registered_ = false;
            RefreshTray(GetTickCount64());
        }

        void RemoveTray()
        {
            if (registered_)
            {
                NOTIFYICONDATAW data{};
                data.cbSize = sizeof(data);
                data.hWnd = window;
                data.uID = 1;
                Shell_NotifyIconW(NIM_DELETE, &data);
                registered_ = false;
            }
        }

    private:
        void SetHoveredButton(HWND button)
        {
            if (hoveredButton_ == button)
            {
                return;
            }

            HWND previous = hoveredButton_;
            hoveredButton_ = button;
            if (previous != nullptr)
            {
                InvalidateRect(previous, nullptr, FALSE);
            }

            if (button != nullptr)
            {
                InvalidateRect(button, nullptr, FALSE);
            }
        }

        static LRESULT CALLBACK ButtonProcedure(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
            UINT_PTR subclass, DWORD_PTR data)
        {
            auto* app = reinterpret_cast<TrayApplication*>(data);

            //1. 切换默认按钮时保留自绘样式，避免系统再画一层原生外框。
            if (message == BM_SETSTYLE)
            {
                wParam = (wParam & ~static_cast<WPARAM>(BS_TYPEMASK)) | BS_OWNERDRAW;
            }
            else if (message == WM_NCDESTROY)
            {
                if (app->hoveredButton_ == button)
                {
                    app->hoveredButton_ = nullptr;
                }

                RemoveWindowSubclass(button, ButtonProcedure, subclass);
            }
            else if (message == WM_MOUSEMOVE && IsWindowEnabled(button) && app->hoveredButton_ != button)
            {
                //2. 首次移入时跟踪移出消息，只在悬停状态变化时重绘。
                TRACKMOUSEEVENT tracking{ sizeof(tracking), TME_LEAVE, button, 0 };
                if (TrackMouseEvent(&tracking))
                {
                    app->SetHoveredButton(button);
                }
                else
                {
                    DWORD error = GetLastError();
                    WriteLog(L"Warning", L"跟踪按钮悬停失败，保留常规显示。", error);
                }
            }
            else if ((message == WM_MOUSELEAVE || (message == WM_ENABLE && !wParam))
                && app->hoveredButton_ == button)
            {
                app->SetHoveredButton(nullptr);
            }

            return DefSubclassProc(button, message, wParam, lParam);
        }

        static INT_PTR CALLBACK SettingsProcedure(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* app = reinterpret_cast<TrayApplication*>(GetWindowLongPtrW(dialog, DWLP_USER));

            if (message == WM_INITDIALOG)
            {
                app = reinterpret_cast<TrayApplication*>(lParam);
                app->dialog_ = dialog;
                SetWindowTextW(dialog, L"番茄休息提醒");
                SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(app));
                SetDlgItemInt(dialog, IDC_MINUTES, app->countdown_.IntervalMinutes(), FALSE);
                SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SETLIMITTEXT, 63, 0);
                for (int control : { IDC_MINIMIZE, IDCANCEL, IDC_ACTION, IDOK, IDC_APPLY_NOW })
                {
                    HWND button = GetDlgItem(dialog, control);
                    if (!SetWindowSubclass(button, ButtonProcedure, 1, reinterpret_cast<DWORD_PTR>(app)))
                    {
                        WriteLog(L"Warning", L"保留按钮自绘样式失败，控件=" + std::to_wstring(control));
                    }

                    SendMessageW(button, BM_SETSTYLE, BS_OWNERDRAW, TRUE);
                }

                //1. 数字按实际字体高度居中，输入区域与外框分别留出边距。
                HWND input = GetDlgItem(dialog, IDC_MINUTES);
                if (app->pixelFontResource_ != nullptr)
                {
                    app->pixelInputFont_ = CreateFontW(-static_cast<int>(app->PanelTextSize()),
                        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                        DEFAULT_PITCH, L"Fusion Pixel 12px Prop zh-Hans");
                    if (app->pixelInputFont_ != nullptr)
                    {
                        SendMessageW(input, WM_SETFONT, reinterpret_cast<WPARAM>(app->pixelInputFont_), TRUE);
                    }
                }

                HDC device = GetDC(input);
                HFONT inputFont = reinterpret_cast<HFONT>(SendMessageW(input, WM_GETFONT, 0, 0));
                HGDIOBJ previousFont = SelectObject(device, inputFont);
                TEXTMETRICW metrics{};
                if (GetTextMetricsW(device, &metrics))
                {
                    RECT text{};
                    GetClientRect(input, &text);
                    text.top = (std::max)(0L, (text.bottom - metrics.tmHeight) / 2);
                    SendMessageW(input, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&text));
                }

                if (previousFont != nullptr)
                {
                    SelectObject(device, previousFont);
                }

                ReleaseDC(input, device);

                HICON appIcon = LoadIconW(app->instance, MAKEINTRESOURCEW(IDI_APP));
                SendMessageW(dialog, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
                SendMessageW(dialog, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(appIcon));

                //2. 首次打开时居中，收起后重新打开保留原位置。
                RECT bounds{};
                RECT workArea{};
                GetWindowRect(dialog, &bounds);
                HRGN region = CreateRectRgn(0, 0, bounds.right - bounds.left + 1,
                    bounds.bottom - bounds.top + 1);
                if (region != nullptr && SetWindowRgn(dialog, region, FALSE) == 0)
                {
                    DeleteObject(region);
                }

                SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
                SetWindowPos(dialog, HWND_TOP, workArea.left + (workArea.right - workArea.left - bounds.right + bounds.left) / 2,
                    workArea.top + (workArea.bottom - workArea.top - bounds.bottom + bounds.top) / 2,
                    0, 0, SWP_NOSIZE);
                app->CreatePanelShadow();
                SetForegroundWindow(dialog);
                SetFocus(GetDlgItem(dialog, IDC_MINUTES));
                return FALSE;
            }

            if (app != nullptr && message == WM_WINDOWPOSCHANGED)
            {
                app->SyncPanelShadow();
                return FALSE;
            }

            if (app != nullptr && message == WM_SHOWWINDOW && !wParam)
            {
                app->SetHoveredButton(nullptr);
                if (app->shadow_ != nullptr)
                {
                    ShowWindow(app->shadow_, SW_HIDE);
                }

                return FALSE;
            }

            if (app != nullptr && message == WM_ERASEBKGND)
            {
                return TRUE;
            }

            if (app != nullptr && message == WM_PAINT)
            {
                app->PaintPanel();
                return TRUE;
            }

            if (app != nullptr && message == WM_DRAWITEM)
            {
                const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                const int savedDevice = SaveDC(item.hDC);
                if (item.CtlType == ODT_STATIC)
                {
                    app->DrawPanelText(item);
                }
                else
                {
                    app->DrawPanelButton(item);
                }

                if (savedDevice != 0)
                {
                    RestoreDC(item.hDC, savedDevice);
                }

                SetWindowLongPtrW(dialog, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            if (app != nullptr && message == WM_CTLCOLOREDIT)
            {
                HDC device = reinterpret_cast<HDC>(wParam);
                SetBkColor(device, RGB(255, 255, 255));
                SetTextColor(device, RGB(36, 48, 44));
                return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
            }

            if (app != nullptr && message == WM_NCHITTEST)
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ScreenToClient(dialog, &point);
                RECT header{ 0, 0, 130, 23 };
                MapDialogRect(dialog, &header);
                if (PtInRect(&header, point))
                {
                    SetWindowLongPtrW(dialog, DWLP_MSGRESULT, HTCAPTION);
                    return TRUE;
                }
            }

            if (message == WM_SYSCOMMAND && app != nullptr && (wParam & 0xFFF0) == SC_MINIMIZE)
            {
                app->HideToTray();
                return TRUE;
            }

            if (message == WM_CLOSE && app != nullptr)
            {
                SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                return TRUE;
            }

            if (message == WM_NCDESTROY && app != nullptr)
            {
                app->dialog_ = nullptr;
                app->shadow_ = nullptr;
                SetWindowLongPtrW(dialog, DWLP_USER, 0);
                return FALSE;
            }

            if (message == WM_COMMAND && app != nullptr)
            {
                const WORD command = LOWORD(wParam);
                if (command == IDCANCEL)
                {
                    WriteLog(L"Info", L"点击关闭，退出休息提醒。");
                    PostMessageW(app->window, WM_CLOSE, 0, 0);
                    return TRUE;
                }

                if (command == IDC_MINIMIZE)
                {
                    app->HideToTray();
                    return TRUE;
                }

                if (command == IDC_ACTION)
                {
                    const ULONGLONG now = GetTickCount64();
                    const ReminderState previous = app->countdown_.State();
                    app->countdown_.Click(now);
                    if (previous != app->countdown_.State())
                    {
                        WriteLog(L"Info", app->countdown_.State() == ReminderState::Resting
                            ? L"点击开始休息，停止提醒。"
                            : L"点击开始下一轮，间隔分钟=" + std::to_wstring(app->countdown_.IntervalMinutes()));
                    }

                    if (previous != app->countdown_.State())
                    {
                        app->SetPanelStatus(app->countdown_.State() == ReminderState::Resting
                            ? L"已停止提醒，休息好了再开始下一轮。"
                            : L"新一轮已开始，结束后会提醒你休息。");
                    }

                    app->RefreshTray(now);
                    app->RefreshPanel(now);
                    if (previous != app->countdown_.State() && app->countdown_.State() == ReminderState::Running)
                    {
                        app->HideToTray();
                    }

                    return TRUE;
                }

                if (command == IDOK || command == IDC_APPLY_NOW)
                {
                    wchar_t text[64]{};
                    GetDlgItemTextW(dialog, IDC_MINUTES, text, static_cast<int>(std::size(text)));
                    unsigned int minutes = 0;
                    if (!ParseInterval(text, minutes))
                    {
                        WriteLog(L"Warning", L"拒绝无效间隔，允许范围为 1 到 999 分钟。");
                        app->SetPanelStatus(L"请输入 1～999 之间的整数分钟数。", true);
                        SetFocus(GetDlgItem(dialog, IDC_MINUTES));
                        return TRUE;
                    }

                    if (!SaveSetting(app->configPath_, L"IntervalMinutes", std::to_wstring(minutes)))
                    {
                        app->SetPanelStatus(L"保存失败，计时未改变。请检查文件夹写入权限。", true);
                        return TRUE;
                    }

                    //3. 先保存成功，再按所选方式更新计时，失败时保留原状态。
                    const ULONGLONG now = GetTickCount64();
                    std::wstring status;
                    if (command == IDC_APPLY_NOW)
                    {
                        app->countdown_.ApplyIntervalMinutes(minutes, now);
                        status = L"已保存：重新计时 " + std::to_wstring(minutes) + L" 分钟。";
                        WriteLog(L"Info", L"已保存间隔，立即重新计时，分钟=" + std::to_wstring(minutes));
                    }
                    else
                    {
                        app->countdown_.SetIntervalMinutes(minutes);
                        status = L"已保存：下轮使用 " + std::to_wstring(minutes) + L" 分钟。";
                        WriteLog(L"Info", L"已保存间隔，下轮生效，分钟=" + std::to_wstring(minutes));
                    }

                    app->SetPanelStatus(status);
                    app->RefreshTray(now);
                    app->RefreshPanel(now);
                    if (command == IDC_APPLY_NOW)
                    {
                        app->HideToTray();
                    }

                    return TRUE;
                }
            }

            return FALSE;
        }

        void HideToTray()
        {
            //1. 托盘可用后再隐藏面板，避免计时仍在继续却找不到入口。
            if (!registered_)
            {
                SetPanelStatus(L"托盘暂不可用，窗口将保持打开。", true);
                WriteLog(L"Warning", L"托盘暂不可用，保留提醒面板及当前状态。");
                return;
            }

            ShowWindow(dialog_, SW_HIDE);

            WriteLog(L"Info", L"已收起到托盘，当前提醒状态不变。");
        }

        void SetPanelStatus(const std::wstring& text, bool error = false)
        {
            statusError_ = error;
            SetDlgItemTextW(dialog_, IDC_SAVE_STATUS, text.c_str());
            InvalidateRect(GetDlgItem(dialog_, IDC_SAVE_STATUS), nullptr, TRUE);
        }

        void CreatePanelShadow()
        {
            //1. 阴影单独绘制在四周，不改变面板尺寸，也不接收鼠标和焦点。
            RECT bounds{};
            if (!GetWindowRect(dialog_, &bounds))
            {
                DWORD error = GetLastError();
                WriteLog(L"Warning", L"读取面板位置失败，跳过阴影。", error);
                return;
            }

            RECT margin{ 0, 0, 8, 8 };
            RECT corner{ 0, 0, 12, 12 };
            MapDialogRect(dialog_, &margin);
            MapDialogRect(dialog_, &corner);
            shadowPadding_ = (std::max)(margin.right, margin.bottom);
            const int panelWidth = bounds.right - bounds.left;
            const int panelHeight = bounds.bottom - bounds.top;
            const int width = panelWidth + shadowPadding_ * 2;
            const int height = panelHeight + shadowPadding_ * 2;
            shadow_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                L"TomatoAlert.Shadow", nullptr, WS_POPUP, bounds.left - shadowPadding_, bounds.top - shadowPadding_,
                width, height, dialog_, nullptr, instance, nullptr);
            if (shadow_ == nullptr)
            {
                DWORD error = GetLastError();
                WriteLog(L"Warning", L"创建阴影窗口失败，保留正常面板。", error);
                return;
            }

            //2. 使用带透明度的位图叠加圆角层，形成均匀的四边柔和阴影。
            BITMAPINFO information{};
            information.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            information.bmiHeader.biWidth = width;
            information.bmiHeader.biHeight = -height;
            information.bmiHeader.biPlanes = 1;
            information.bmiHeader.biBitCount = 32;
            information.bmiHeader.biCompression = BI_RGB;
            HDC memory = CreateCompatibleDC(nullptr);
            void* pixels = nullptr;
            HBITMAP surface = memory != nullptr
                ? CreateDIBSection(memory, &information, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
            if (surface == nullptr)
            {
                if (memory != nullptr)
                {
                    DeleteDC(memory);
                }

                DestroyWindow(shadow_);
                shadow_ = nullptr;
                WriteLog(L"Warning", L"分配阴影位图失败，保留正常面板。");
                return;
            }

            HGDIOBJ previous = SelectObject(memory, surface);
            Gdiplus::Status status = Gdiplus::Ok;
            {
                Gdiplus::Bitmap bitmap(width, height, width * 4, PixelFormat32bppPARGB,
                    static_cast<BYTE*>(pixels));
                status = bitmap.GetLastStatus();
                if (status == Gdiplus::Ok)
                {
                    Gdiplus::Graphics graphics(&bitmap);
                    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
                    const float radius = (std::max)(corner.right, corner.bottom) / 2.0f;
                    for (int spread = shadowPadding_; spread >= 1; --spread)
                    {
                        const BYTE alpha = static_cast<BYTE>(1 + 4 * (shadowPadding_ - spread) / shadowPadding_);
                        DrawRoundedRectangle(graphics, Gdiplus::RectF(
                            static_cast<float>(shadowPadding_ - spread), static_cast<float>(shadowPadding_ - spread),
                            static_cast<float>(panelWidth + spread * 2), static_cast<float>(panelHeight + spread * 2)),
                            radius + static_cast<float>(spread), Gdiplus::Color(alpha, 20, 33, 25), Gdiplus::Color(0, 0, 0, 0));
                    }

                    // 面板覆盖范围完全透明，阴影窗口不会压暗内容和圆角内部。
                    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
                    DrawRoundedRectangle(graphics, Gdiplus::RectF(static_cast<float>(shadowPadding_),
                        static_cast<float>(shadowPadding_), static_cast<float>(panelWidth), static_cast<float>(panelHeight)),
                        radius, Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(0, 0, 0, 0));
                    graphics.Flush(Gdiplus::FlushIntentionSync);
                    status = graphics.GetLastStatus();
                }
            }

            //3. 阴影只生成一次，拖动和收起时复用位图并更新窗口位置。
            POINT destination{ bounds.left - shadowPadding_, bounds.top - shadowPadding_ };
            POINT origin{};
            SIZE size{ width, height };
            BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            BOOL updated = status == Gdiplus::Ok
                && UpdateLayeredWindow(shadow_, nullptr, &destination, &size, memory, &origin, 0, &blend, ULW_ALPHA);
            DWORD error = !updated && status == Gdiplus::Ok ? GetLastError() : ERROR_SUCCESS;
            SelectObject(memory, previous);
            DeleteObject(surface);
            DeleteDC(memory);
            if (!updated)
            {
                if (status != Gdiplus::Ok)
                {
                    WriteLog(L"Warning", L"绘制阴影失败，保留正常面板，GDI+ 状态码。", status);
                }
                else
                {
                    WriteLog(L"Warning", L"更新透明阴影失败，保留正常面板。", error);
                }

                DestroyWindow(shadow_);
                shadow_ = nullptr;
            }

            SyncPanelShadow();
        }

        void SyncPanelShadow()
        {
            if (shadow_ == nullptr || dialog_ == nullptr)
            {
                return;
            }

            if (!IsWindowVisible(dialog_) || IsIconic(dialog_))
            {
                ShowWindow(shadow_, SW_HIDE);
                return;
            }

            RECT bounds{};
            if (GetWindowRect(dialog_, &bounds))
            {
                SetWindowPos(shadow_, nullptr, bounds.left - shadowPadding_, bounds.top - shadowPadding_,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }

        void PaintPanel()
        {
            PAINTSTRUCT paint{};
            HDC device = BeginPaint(dialog_, &paint);
            RECT client{};
            GetClientRect(dialog_, &client);
            Gdiplus::Bitmap bitmap(client.right, client.bottom, PixelFormat32bppARGB);
            Gdiplus::Graphics graphics(&bitmap);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            graphics.Clear(PanelBackground);

            Gdiplus::Pen frame(Gdiplus::Color(255, 65, 73, 57), 2.0f);
            graphics.DrawRectangle(&frame, 1, 1, client.right - 3, client.bottom - 3);

            //1. 用分隔线区分计时和设置，只为输入框绘制边框。
            RECT divider{ 12, 78, 172, 78 };
            RECT input{ 80, 81, 110, 96 };
            MapDialogRect(dialog_, &divider);
            MapDialogRect(dialog_, &input);
            Gdiplus::Pen line(Gdiplus::Color(255, 233, 237, 231), 1.0f);
            graphics.DrawLine(&line, divider.left, divider.top, divider.right, divider.bottom);
            DrawRoundedRectangle(graphics, Gdiplus::RectF(static_cast<float>(input.left),
                static_cast<float>(input.top), static_cast<float>(input.right - input.left),
                static_cast<float>(input.bottom - input.top)), 0,
                Gdiplus::Color(255, 255, 255, 255), Gdiplus::Color(255, 207, 216, 208));

            Gdiplus::Graphics target(device);
            target.DrawImage(&bitmap, 0, 0);
            target.Flush(Gdiplus::FlushIntentionSync);
            EndPaint(dialog_, &paint);
        }

        float PanelTextSize() const
        {
            float size = 16.0f;
            LOGFONTW font{};
            HFONT handle = reinterpret_cast<HFONT>(SendMessageW(dialog_, WM_GETFONT, 0, 0));
            if (GetObjectW(handle, sizeof(font), &font) != 0 && font.lfHeight != 0)
            {
                size = static_cast<float>(font.lfHeight < 0 ? -font.lfHeight : font.lfHeight);
            }

            return pixelFontReady_ ? (std::max)(12.0f, static_cast<int>(size / 12.0f + 0.5f) * 12.0f) : size;
        }

        void DrawPanelText(const DRAWITEMSTRUCT& item)
        {
            //1. 正文统一绘制，避免系统主题改变字体和文字颜色。
            const bool timer = item.CtlID == IDC_REMAINING;
            const bool heading = item.CtlID == IDC_TITLE || item.CtlID == IDC_SECTION;
            float size = PanelTextSize();
            if (timer)
            {
                size *= 1.8f;
            }
            else if (heading)
            {
                size *= 1.15f;
            }

            if (item.CtlID == IDC_FOOTER)
            {
                size *= 0.85f;
            }

            if (pixelFontReady_)
            {
                size = (std::max)(12.0f, static_cast<int>(size / 12.0f) * 12.0f);
            }

            Gdiplus::Color color(255, 105, 115, 112);
            if (timer || heading)
            {
                color = Gdiplus::Color(255, 36, 48, 44);
            }
            else if (item.CtlID == IDC_STATE)
            {
                color = countdown_.State() == ReminderState::Resting
                    ? Gdiplus::Color(255, 38, 126, 91) : Gdiplus::Color(255, 207, 69, 49);
            }
            else if (item.CtlID == IDC_SAVE_STATUS && statusError_)
            {
                color = Gdiplus::Color(255, 190, 48, 40);
            }

            //2. 倒计时和操作提示居中，设置、状态和说明靠左。
            wchar_t label[256]{};
            GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
            Gdiplus::Graphics graphics(item.hDC);
            Gdiplus::SolidBrush background(PanelBackground);
            graphics.FillRectangle(&background, item.rcItem.left, item.rcItem.top,
                item.rcItem.right - item.rcItem.left, item.rcItem.bottom - item.rcItem.top);
            if (timer)
            {
                DrawPixelTime(graphics, label, Gdiplus::Rect(item.rcItem.left, item.rcItem.top,
                    item.rcItem.right - item.rcItem.left, item.rcItem.bottom - item.rcItem.top), color);
                return;
            }

            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintSingleBitPerPixelGridFit);
            Gdiplus::Font font(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI", size,
                Gdiplus::FontStyleRegular, Gdiplus::UnitPixel, pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::SolidBrush brush(color);
            Gdiplus::StringFormat format;
            format.SetLineAlignment(item.CtlID == IDC_SAVE_STATUS
                ? Gdiplus::StringAlignmentNear : Gdiplus::StringAlignmentCenter);
            if (timer || item.CtlID == IDC_GUIDANCE || item.CtlID == IDC_STATE)
            {
                format.SetAlignment(Gdiplus::StringAlignmentCenter);
            }

            graphics.DrawString(label, -1, &font, Gdiplus::RectF(static_cast<float>(item.rcItem.left),
                static_cast<float>(item.rcItem.top), static_cast<float>(item.rcItem.right - item.rcItem.left),
                static_cast<float>(item.rcItem.bottom - item.rcItem.top)), &format, &brush);
        }

        void DrawPanelButton(const DRAWITEMSTRUCT& item)
        {
            //1. 立即生效和状态操作用主色，保存到下一轮用次要按钮。
            const bool disabled = (item.itemState & ODS_DISABLED) != 0;
            const bool pressed = (item.itemState & ODS_SELECTED) != 0;
            const bool hovered = !disabled && hoveredButton_ == item.hwndItem;
            const bool primary = item.CtlID == IDC_APPLY_NOW || item.CtlID == IDC_ACTION;
            const bool secondary = item.CtlID == IDOK;
            const Gdiplus::Color backdrop = PanelBackground;
            Gdiplus::Color fill = backdrop;
            Gdiplus::Color border(0, 0, 0, 0);
            COLORREF textColor = RGB(105, 115, 112);
            if (disabled)
            {
                fill = Gdiplus::Color(255, 241, 243, 239);
                textColor = RGB(143, 153, 146);
            }
            else if (primary)
            {
                fill = pressed ? Gdiplus::Color(255, 159, 42, 30)
                    : hovered ? Gdiplus::Color(255, 178, 48, 36) : Gdiplus::Color(255, 207, 69, 49);
                border = hovered || pressed ? Gdiplus::Color(255, 123, 45, 31) : border;
                textColor = RGB(255, 255, 255);
            }
            else if (secondary)
            {
                fill = pressed ? Gdiplus::Color(255, 210, 222, 201)
                    : hovered ? Gdiplus::Color(255, 224, 234, 215) : Gdiplus::Color(255, 251, 252, 250);
                border = hovered || pressed ? Gdiplus::Color(255, 85, 111, 73) : border;
                textColor = RGB(53, 69, 59);
            }
            else if (pressed || hovered)
            {
                fill = pressed ? Gdiplus::Color(255, 210, 222, 201) : Gdiplus::Color(255, 224, 234, 215);
                border = Gdiplus::Color(255, 85, 111, 73);
                textColor = RGB(36, 48, 44);
                if (item.CtlID == IDCANCEL)
                {
                    fill = pressed ? Gdiplus::Color(255, 159, 42, 30) : Gdiplus::Color(255, 207, 69, 49);
                    border = Gdiplus::Color(255, 123, 45, 31);
                    textColor = RGB(255, 255, 255);
                }
            }

            Gdiplus::Graphics graphics(item.hDC);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            Gdiplus::SolidBrush background(backdrop);
            graphics.FillRectangle(&background, item.rcItem.left, item.rcItem.top,
                item.rcItem.right - item.rcItem.left, item.rcItem.bottom - item.rcItem.top);
            const float width = static_cast<float>(item.rcItem.right - item.rcItem.left);
            const float height = static_cast<float>(item.rcItem.bottom - item.rcItem.top);

            //2. 关闭和最小化按钮直接画线条，不额外绘制外框。
            if (item.CtlID == IDCANCEL || item.CtlID == IDC_MINIMIZE)
            {
                if (pressed || hovered)
                {
                    DrawRoundedRectangle(graphics, Gdiplus::RectF(item.rcItem.left + 1.0f,
                        item.rcItem.top + 1.0f, width - 2, height - 2), 0, fill, border);
                }

                const float centerX = item.rcItem.left + width / 2;
                const float centerY = item.rcItem.top + height / 2;
                const float radius = height * 0.18f;
                Gdiplus::Pen pen(Gdiplus::Color(255, GetRValue(textColor), GetGValue(textColor),
                    GetBValue(textColor)), height / 24);
                pen.SetStartCap(Gdiplus::LineCapSquare);
                pen.SetEndCap(Gdiplus::LineCapSquare);
                if (item.CtlID == IDC_MINIMIZE)
                {
                    graphics.DrawLine(&pen, centerX - radius, centerY + radius / 2,
                        centerX + radius, centerY + radius / 2);
                }
                else
                {
                    graphics.DrawLine(&pen, centerX - radius, centerY - radius, centerX + radius, centerY + radius);
                    graphics.DrawLine(&pen, centerX + radius, centerY - radius, centerX - radius, centerY + radius);
                }

                graphics.Flush(Gdiplus::FlushIntentionSync);
                if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0)
                {
                    RECT focus = item.rcItem;
                    InflateRect(&focus, -2, -2);
                    DrawFocusRect(item.hDC, &focus);
                }

                return;
            }

            DrawRoundedRectangle(graphics, Gdiplus::RectF(item.rcItem.left + 1.0f, item.rcItem.top + 1.0f,
                width - 2, height - 2), 0, fill, border);

            graphics.Flush(Gdiplus::FlushIntentionSync);

            //3. 按钮和正文使用同一种字体，同时保留键盘焦点和可访问名称。
            wchar_t label[128]{};
            GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
            Gdiplus::Font font(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI",
                PanelTextSize(), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel,
                pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::SolidBrush foreground(Gdiplus::Color(255, GetRValue(textColor),
                GetGValue(textColor), GetBValue(textColor)));
            Gdiplus::StringFormat format;
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintSingleBitPerPixelGridFit);
            graphics.DrawString(label, -1, &font, Gdiplus::RectF(static_cast<float>(item.rcItem.left),
                static_cast<float>(item.rcItem.top), width, height), &format, &foreground);
            graphics.Flush(Gdiplus::FlushIntentionSync);
            RECT bounds = item.rcItem;

            if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0)
            {
                InflateRect(&bounds, -4, -4);
                DrawFocusRect(item.hDC, &bounds);
            }
        }

        void RefreshPanel(ULONGLONG now)
        {
            if (dialog_ == nullptr)
            {
                return;
            }

            //1. 每种状态都说明当前情况，并给出下一步操作。
            const ReminderState state = countdown_.State();
            const wchar_t* title = L"正在计时";
            const wchar_t* guidance = L"本轮结束后会提醒你休息。";
            const wchar_t* action = L"等待本轮结束";
            const std::uint64_t seconds = state == ReminderState::Running
                ? countdown_.RemainingSeconds(now) : countdown_.RestSeconds(now);
            wchar_t remaining[32]{};
            swprintf_s(remaining, L"%02llu:%02llu", seconds / 60, seconds % 60);

            if (state == ReminderState::Alerting)
            {
                title = L"已休息（提醒中）";
                guidance = L"点击“开始休息”停止提醒。";
                action = L"开始休息";
            }
            else if (state == ReminderState::Resting)
            {
                title = L"已休息";
                guidance = L"休息好了，再开始下一轮。";
                action = L"开始下一轮";
            }

            //2. 文字变化时才重绘，避免半秒刷新造成面板闪烁。
            const auto updateText = [this](int control, const wchar_t* text)
            {
                wchar_t current[128]{};
                GetDlgItemTextW(dialog_, control, current, static_cast<int>(std::size(current)));
                if (std::wcscmp(current, text) != 0)
                {
                    SetDlgItemTextW(dialog_, control, text);
                    InvalidateRect(GetDlgItem(dialog_, control), nullptr, TRUE);
                }
            };

            updateText(IDC_STATE, title);
            updateText(IDC_REMAINING, remaining);
            updateText(IDC_GUIDANCE, guidance);
            updateText(IDC_ACTION, action);
            EnableWindow(GetDlgItem(dialog_, IDC_ACTION), state != ReminderState::Running);
            ShowWindow(GetDlgItem(dialog_, IDC_ACTION), state == ReminderState::Running ? SW_HIDE : SW_SHOW);
            ShowWindow(GetDlgItem(dialog_, IDC_GUIDANCE), state == ReminderState::Running ? SW_SHOW : SW_HIDE);
        }

        void RefreshTray(ULONGLONG now)
        {
            unsigned int seconds = countdown_.RemainingSeconds(now);
            std::wstring label = std::to_wstring((seconds + 59) / 60);
            std::wstring tooltip = L"休息提醒：剩余 " + std::to_wstring(seconds / 60)
                + L" 分 " + std::to_wstring(seconds % 60) + L" 秒；单击打开面板";
            Gdiplus::Color color(255, 31, 111, 190);

            if (countdown_.State() == ReminderState::Alerting)
            {
                label = (now / 500) % 2 == 0 ? L"tomato-clock" : L"blank";
                tooltip = L"番茄闹钟提醒你：该休息啦！单击打开面板";
                color = Gdiplus::Color(255, 236, 67, 64);
            }
            else if (countdown_.State() == ReminderState::Resting)
            {
                label = L"pause";
                tooltip = L"正在休息，单击打开面板，开始下一轮（" + std::to_wstring(countdown_.IntervalMinutes()) + L" 分钟）";
                color = Gdiplus::Color(255, 78, 88, 105);
            }

            const int size = (std::max)(16, GetSystemMetrics(SM_CXSMICON));
            const std::wstring key = label + L":" + std::to_wstring(color.GetValue()) + L":" + std::to_wstring(size);
            const bool changed = key != iconKey_ || icon_ == nullptr;
            if (registered_ && !changed && tooltip == tooltip_)
            {
                return;
            }

            //1. 只有数字、动画帧、颜色或尺寸变化时才绘图，悬停文字单独刷新。
            HICON next = changed ? CreateTrayIcon(label, color, size) : icon_;
            if (next == nullptr)
            {
                return;
            }

            NOTIFYICONDATAW data{};
            data.cbSize = sizeof(data);
            data.hWnd = window;
            data.uID = 1;
            data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
            data.uCallbackMessage = TrayMessage;
            data.hIcon = next;
            wcscpy_s(data.szTip, tooltip.c_str());

            if (!Shell_NotifyIconW(registered_ ? NIM_MODIFY : NIM_ADD, &data))
            {
                if (!trayFailureLogged_)
                {
                    WriteLog(L"Warning", L"注册或更新托盘图标失败，将重试。");
                    trayFailureLogged_ = true;
                }

                if (changed)
                {
                    DestroyIcon(next);
                }

                return;
            }

            //2. 使用新回调格式，兼容鼠标和键盘选择。
            if (!registered_)
            {
                data.uVersion = NOTIFYICON_VERSION_4;
                if (!Shell_NotifyIconW(NIM_SETVERSION, &data))
                {
                    WriteLog(L"Warning", L"设置托盘回调版本失败，将重新注册。");
                    Shell_NotifyIconW(NIM_DELETE, &data);

                    if (changed)
                    {
                        DestroyIcon(next);
                    }

                    return;
                }
            }

            //3. 系统接收新图标后，释放上一张图标，避免闪烁时泄漏句柄。
            if (changed && icon_ != nullptr)
            {
                DestroyIcon(icon_);
            }

            icon_ = next;
            iconKey_ = key;
            tooltip_ = tooltip;
            registered_ = true;
            trayFailureLogged_ = false;
        }

        std::wstring configPath_;
        Countdown countdown_;
        Gdiplus::PrivateFontCollection pixelFonts_;
        HANDLE pixelFontResource_ = nullptr;
        HFONT pixelInputFont_ = nullptr;
        bool pixelFontReady_ = false;
        HWND dialog_ = nullptr;
        HWND hoveredButton_ = nullptr;
        HWND shadow_ = nullptr;
        int shadowPadding_ = 0;
        bool statusError_ = false;
        HICON icon_ = nullptr;
        std::wstring iconKey_;
        std::wstring tooltip_;
        bool registered_ = false;
        bool trayFailureLogged_ = false;
    };

    LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* app = reinterpret_cast<TrayApplication*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE)
        {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            app = static_cast<TrayApplication*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->window = window;
        }

        if (app == nullptr)
        {
            return DefWindowProcW(window, message, wParam, lParam);
        }

        if (message == app->taskbarCreated && app->taskbarCreated != 0)
        {
            app->RestoreTray();
            return 0;
        }

        switch (message)
        {
        case WM_MEASUREITEM:
            if (reinterpret_cast<MEASUREITEMSTRUCT*>(lParam)->CtlType == ODT_MENU)
            {
                app->MeasureTrayMenu(*reinterpret_cast<MEASUREITEMSTRUCT*>(lParam));
                return TRUE;
            }
            break;

        case WM_DRAWITEM:
            if (reinterpret_cast<DRAWITEMSTRUCT*>(lParam)->CtlType == ODT_MENU)
            {
                app->DrawTrayMenu(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
                return TRUE;
            }
            break;

        case WM_TIMER:
            if (wParam == TimerId)
            {
                app->Tick();
            }
            return 0;

        case TrayMessage:
            if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT)
            {
                app->Click();
            }
            else if (LOWORD(lParam) == WM_CONTEXTMENU)
            {
                POINT point{ GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam) };
                app->ShowTrayMenu(point);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(window, TimerId);
            app->RemoveTray();
            WriteLog(L"Info", L"退出休息提醒。");
            PostQuitMessage(0);
            return 0;
        }

        return DefWindowProcW(window, message, wParam, lParam);
    }

    int RunApplication(HINSTANCE instance, const std::wstring& directory)
    {
        TrayApplication app(directory);
        app.instance = instance;
        app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

        //1. 为面板和四周阴影分别注册窗口类。
        WNDCLASSW panelClass{};
        panelClass.lpfnWndProc = DefDlgProcW;
        panelClass.cbWndExtra = DLGWINDOWEXTRA;
        panelClass.hInstance = instance;
        panelClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        panelClass.lpszClassName = L"TomatoAlert.Panel";
        if (RegisterClassW(&panelClass) == 0)
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"注册提醒面板窗口类失败。", error);
            return 1;
        }

        WNDCLASSW shadowClass{};
        shadowClass.lpfnWndProc = DefWindowProcW;
        shadowClass.hInstance = instance;
        shadowClass.lpszClassName = L"TomatoAlert.Shadow";
        if (RegisterClassW(&shadowClass) == 0)
        {
            DWORD error = GetLastError();
            WriteLog(L"Warning", L"注册透明阴影窗口类失败，面板仍可正常使用。", error);
        }

        //2. 托盘消息仍由隐藏窗口接收，面板开关不打断计时。
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = WindowProcedure;
        windowClass.hInstance = instance;
        windowClass.lpszClassName = L"TomatoAlert.TrayWindow";
        if (RegisterClassW(&windowClass) == 0)
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"注册托盘窗口类失败。", error);
            return 1;
        }

        HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass.lpszClassName, L"休息提醒",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, &app);
        if (window == nullptr)
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"创建托盘窗口失败。", error);
            return 1;
        }

        if (!app.Initialize())
        {
            DestroyWindow(window);
            return 1;
        }

        MSG message{};
        BOOL result = 0;
        while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
        {
            if (!app.ProcessDialogMessage(message))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }

        if (result == -1)
        {
            DWORD error = GetLastError();
            WriteLog(L"Error", L"读取窗口消息失败。", error);
            DestroyWindow(window);
            return 1;
        }

        return static_cast<int>(message.wParam);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    //1. 配置和日志保存在软件目录，保持免安装使用方式。
    std::wstring executable(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, &executable[0], static_cast<DWORD>(executable.size()));
    if (length == 0 || length >= executable.size())
    {
        MessageBoxW(nullptr, L"无法确定软件所在目录。", L"休息提醒", MB_OK | MB_ICONERROR);
        return 1;
    }

    executable.resize(length);
    const std::wstring directory = executable.substr(0, executable.find_last_of(L"\\/") + 1);
    logPath = directory + L"tomato-alert.log";

    //2. 同一登录会话只运行一份，避免重复提醒。
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\TomatoAlert");
    DWORD mutexError = GetLastError();
    if (mutex == nullptr)
    {
        WriteLog(L"Error", L"创建单实例锁失败。", mutexError);
        MessageBoxW(nullptr, L"无法启动休息提醒。", L"休息提醒", MB_OK | MB_ICONERROR);
        return 1;
    }

    if (mutexError == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(mutex);
        HWND existing = FindWindowW(L"TomatoAlert.TrayWindow", nullptr);
        if (existing != nullptr)
        {
            DWORD process = 0;
            GetWindowThreadProcessId(existing, &process);
            AllowSetForegroundWindow(process);
            PostMessageW(existing, TrayMessage, 0, MAKELPARAM(NIN_SELECT, 1));
        }

        return 0;
    }

    //3. 使用 Windows 自带绘图库，运行时不依赖 .NET 或 VC 运行库安装包。
    Gdiplus::GdiplusStartupInput graphicsInput;
    ULONG_PTR graphicsToken = 0;
    Gdiplus::Status status = Gdiplus::GdiplusStartup(&graphicsToken, &graphicsInput, nullptr);
    if (status != Gdiplus::Ok)
    {
        WriteLog(L"Error", L"初始化绘图库失败，GDI+ 状态码。", status);
        CloseHandle(mutex);
        MessageBoxW(nullptr, L"无法初始化托盘图标。", L"休息提醒", MB_OK | MB_ICONERROR);
        return 1;
    }

    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_UPDOWN_CLASS };
    int result = 1;
    if (!InitCommonControlsEx(&controls))
    {
        WriteLog(L"Error", L"初始化设置控件失败。");
    }
    else
    {
        try
        {
            result = RunApplication(instance, directory);
        }
        catch (const std::exception& error)
        {
            int size = MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, nullptr, 0);
            std::wstring detail(static_cast<size_t>((std::max)(1, size)), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, &detail[0], static_cast<int>(detail.size()));
            detail.resize(detail.size() - 1);
            WriteLog(L"Error", L"休息提醒发生异常，停止运行：" + detail);
        }
    }

    Gdiplus::GdiplusShutdown(graphicsToken);
    CloseHandle(mutex);

    if (result != 0)
    {
        MessageBoxW(nullptr, L"休息提醒未能正常运行。\n详细信息见软件目录中的 tomato-alert.log。",
            L"休息提醒", MB_OK | MB_ICONERROR);
    }

    return result;
}
