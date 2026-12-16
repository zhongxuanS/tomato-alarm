#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <objidl.h>
#include <oleacc.h>
#include <gdiplus.h>

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <iterator>
#include <string>

#include "Countdown.h"
#include "Calendar.h"
#include "Statistics.h"
#include "resource.h"

namespace
{
    constexpr UINT TrayMessage = WM_APP + 1;
    constexpr UINT_PTR TimerId = 1;
    const Gdiplus::Color PanelBackground(255, 250, 231, 184);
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

    std::int64_t WallMilliseconds()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    bool ReadHistoryFile(const std::wstring& path, std::string& text)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const DWORD error = GetLastError();
            WriteLog(L"Error", L"打开历史文件失败，文件=" + path, error);
            return false;
        }

        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size))
        {
            const DWORD error = GetLastError();
            CloseHandle(file);
            WriteLog(L"Error", L"读取历史文件大小失败，文件=" + path, error);
            return false;
        }

        if (size.QuadPart < 0 || size.QuadPart > 64 * 1024 * 1024)
        {
            CloseHandle(file);
            WriteLog(L"Warning", L"历史文件过大，取消读取，文件=" + path);
            return false;
        }

        text.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        const BOOL success = ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr);
        const DWORD error = success ? ERROR_SUCCESS : GetLastError();
        CloseHandle(file);
        if (!success || read != text.size())
        {
            WriteLog(L"Error", L"历史文件读取不完整，文件=" + path, error);
            return false;
        }

        return true;
    }

    bool WriteHistoryFile(const std::wstring& path, const std::string& text)
    {
        //1. 先将完整记录写入临时文件并落盘，失败时保留原文件。
        const std::wstring temporary = path + L".tmp";
        HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const DWORD error = GetLastError();
            WriteLog(L"Error", L"创建历史临时文件失败，文件=" + temporary, error);
            return false;
        }

        DWORD written = 0;
        const BOOL success = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        DWORD error = success ? ERROR_SUCCESS : GetLastError();
        if (!success || written != text.size())
        {
            CloseHandle(file);
            WriteLog(L"Error", L"历史写入不完整，原文件已保留，文件=" + path, error);
            return false;
        }

        const BOOL flushed = FlushFileBuffers(file);
        error = flushed ? ERROR_SUCCESS : GetLastError();
        CloseHandle(file);
        if (!flushed)
        {
            WriteLog(L"Error", L"历史落盘失败，原文件已保留，文件=" + path, error);
            return false;
        }

        //2. 备份已有文件后再替换，所有失败路径都保留原文件。
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            if (!CopyFileW(path.c_str(), (path + L".bak").c_str(), FALSE))
            {
                error = GetLastError();
                WriteLog(L"Error", L"备份历史失败，原文件已保留，文件=" + path, error);
                return false;
            }
        }
        else
        {
            error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND)
            {
                WriteLog(L"Error", L"检查原历史失败，取消保存，文件=" + path, error);
                return false;
            }
        }

        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            error = GetLastError();
            WriteLog(L"Error", L"替换历史失败，原文件已保留，文件=" + path, error);
            return false;
        }

        return true;
    }

    void DrawWoodFrame(Gdiplus::Graphics& graphics, const RECT& client, float pixel)
    {
        const Gdiplus::Color colors[] =
        {
            Gdiplus::Color(255, 82, 43, 29), Gdiplus::Color(255, 165, 99, 49),
            Gdiplus::Color(255, 226, 172, 94), Gdiplus::Color(255, 124, 70, 35), PanelBackground
        };
        for (int layer = 0; layer < 5; ++layer)
        {
            const float inset = layer * pixel;
            Gdiplus::SolidBrush brush(colors[layer]);
            graphics.FillRectangle(&brush, inset, inset, client.right - 2 * inset, client.bottom - 2 * inset);
        }
    }

    std::wstring FormatRestDuration(const DayStatistics& day)
    {
        const std::uint64_t seconds = day.restMilliseconds / 1000;
        wchar_t duration[64]{};
        swprintf_s(duration, L"%02llu:%02llu:%02llu", seconds / 3600, seconds / 60 % 60, seconds % 60);
        return duration;
    }

    std::wstring FormatStatistics(const DayStatistics& day)
    {
        return std::to_wstring(day.pomodoros) + L" 个番茄 · 休息 " + FormatRestDuration(day);
    }

    void DrawTomato(Gdiplus::Graphics& graphics, float left, float top, float size)
    {
        //1. 标题、手账和日历使用同一个像素番茄。
        constexpr char rows[][9] =
        {
            "00004000", "00444040", "01344410", "12222221",
            "12522231", "12222331", "01333310", "00111100"
        };
        const Gdiplus::Color colors[] =
        {
            Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(255, 115, 51, 24),
            Gdiplus::Color(255, 219, 83, 44), Gdiplus::Color(255, 180, 60, 28),
            Gdiplus::Color(255, 84, 117, 53), Gdiplus::Color(255, 255, 219, 151)
        };

        Gdiplus::SolidBrush brush(colors[0]);
        for (int y = 0; y < 8; ++y)
        {
            for (int x = 0; x < 8; ++x)
            {
                const int index = rows[y][x] - '0';
                if (index == 0)
                {
                    continue;
                }

                brush.SetColor(colors[index]);
                const int x1 = static_cast<int>(left + x * size / 8);
                const int y1 = static_cast<int>(top + y * size / 8);
                graphics.FillRectangle(&brush, x1, y1, static_cast<int>(left + (x + 1) * size / 8) - x1,
                    static_cast<int>(top + (y + 1) * size / 8) - y1);
            }
        }
    }

    void DrawPixelTime(Gdiplus::Graphics& graphics, const std::wstring& text,
        const Gdiplus::Rect& bounds, Gdiplus::Color color)
    {
        //1. 数字使用 3 × 5 点阵，给冒号留出两列，按整数倍居中。
        constexpr unsigned char glyphs[][5] =
        {
            {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7},
            {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7},
            {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7},
            {7, 5, 7, 1, 7}
        };
        if (text.empty() || text.find_first_not_of(L"0123456789:") != std::wstring::npos)
        {
            return;
        }

        const int columns = static_cast<int>(text.size()) * 4 - 1
            - static_cast<int>(std::count(text.begin(), text.end(), L':'));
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
            if (character == L':')
            {
                const int dot = pixel + pixel / 3;
                const int x = left + (2 * pixel - dot) / 2;
                graphics.FillRectangle(&brush, x, top + 2 * pixel - dot, dot, dot);
                graphics.FillRectangle(&brush, x, top + 3 * pixel, dot, dot);
                left += 3 * pixel;
                continue;
            }

            const int index = character - L'0';
            constexpr int width = 3;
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

            //2. 到点时番茄闹钟交替显示和隐藏，休息时一直显示印有番茄的绿茶杯。
            if (label == L"tomato-clock" || label == L"tea-cup")
            {
                static constexpr char tomatoClock[][17] =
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
                static constexpr char teaCup[][17] =
                {
                    "0000160016000000", "0001600160000000",
                    "0000160016000000", "0000000000000000",
                    "0011111111100000", "0166666666610000",
                    "1222221222221110", "1222115112241221",
                    "1221555551241001", "1221885881241001",
                    "1218688888141441", "1218888883141110",
                    "0121883331410000", "0122111112410000",
                    "0014444444100000", "0001111111000000"
                };
                const auto& sprite = label == L"tea-cup" ? teaCup : tomatoClock;

                // 色号依次为透明、轮廓、主色、深红、深绿、嫩绿、米白、浅红和番茄红。
                const Gdiplus::Color palette[] =
                {
                    Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(255, 65, 39, 38),
                    color, Gdiplus::Color(255, 177, 45, 47), Gdiplus::Color(255, 47, 139, 69),
                    Gdiplus::Color(255, 129, 205, 82), Gdiplus::Color(255, 255, 242, 200),
                    Gdiplus::Color(255, 255, 150, 118), Gdiplus::Color(255, 236, 67, 64)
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
            : configPath_(directory + L"settings.ini"), countdown_(LoadInterval(configPath_), GetTickCount64()),
              historyPath_(directory + L"history.tsv"), statistics_(countdown_.Deadline())
        {
        }

        ~TrayApplication()
        {
            RemoveTray();

            if (historyDialog_ != nullptr)
            {
                DestroyWindow(historyDialog_);
            }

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
            LoadHistory();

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
            ShowPanel();
            return true;
        }

        void Tick()
        {
            const ULONGLONG now = GetTickCount64();
            UpdateStatistics(now);
            const ReminderState previous = countdown_.State();
            countdown_.Advance(now);

            if (previous != countdown_.State())
            {
                WriteLog(L"Info", L"本轮到时，托盘图标开始闪烁，等待点击。");
            }

            RefreshTray(now);
            RefreshPanel(now);
            RefreshHistory();
        }

        void SaveBeforeExit()
        {
            UpdateStatistics(GetTickCount64(), true);
        }

        void Click()
        {
            const ULONGLONG now = GetTickCount64();
            if (countdown_.State() == ReminderState::Alerting)
            {
                countdown_.Click(now);
                WriteLog(L"Info", L"已点击闪烁图标，开始休息。");
                RefreshTray(now);
            }

            ShowPanel();
        }

        void ShowPanel()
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
            return (historyDialog_ != nullptr && IsDialogMessageW(historyDialog_, &message))
                || (dialog_ != nullptr && IsDialogMessageW(dialog_, &message));
        }

        void MeasureTrayMenu(MEASUREITEMSTRUCT& item)
        {
            const UINT size = static_cast<UINT>(PanelTextSize());
            const auto* entry = reinterpret_cast<const MSAAMENUINFO*>(item.itemData);
            item.itemWidth = size * (entry->cchWText + 2);
            item.itemHeight = size * 2;

            //1. 按实际字体测量菜单文字，避免数字按汉字宽度计算。
            Gdiplus::Graphics graphics(window);
            Gdiplus::Font font(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI",
                static_cast<float>(size), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel,
                pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::RectF bounds;
            const Gdiplus::Status status = graphics.MeasureString(entry->pszWText,
                static_cast<INT>(entry->cchWText), &font, Gdiplus::PointF(0, 0), &bounds);
            if (status == Gdiplus::Ok)
            {
                item.itemWidth = static_cast<UINT>(bounds.Width + size + 1);
            }
            else
            {
                WriteLog(L"Warning", L"测量菜单文字失败，保留按字数计算的宽度，GDI+ 状态码。", status);
            }
        }

        void DrawItem(const DRAWITEMSTRUCT& item)
        {
            //1. 先在内存中画好背景和内容，再一次显示，避免刷新时短暂露出底色。
            DRAWITEMSTRUCT buffered = item;
            HPAINTBUFFER paint = BeginBufferedPaint(item.hDC, &item.rcItem, BPBF_COMPATIBLEBITMAP,
                nullptr, &buffered.hDC);
            if (paint != nullptr)
            {
                DrawItemContent(buffered);

                if (SUCCEEDED(EndBufferedPaint(paint, TRUE)))
                {
                    return;
                }
            }

            //2. 缓冲区不可用时，沿用原来的绘制方式。
            DrawItemContent(item);
        }

        void DrawItemContent(const DRAWITEMSTRUCT& item)
        {
            const int saved = SaveDC(item.hDC);
            if (item.CtlType == ODT_MENU)
            {
                DrawTrayMenu(item);
            }
            else if (item.CtlType == ODT_STATIC)
            {
                DrawPanelText(item);
            }
            else
            {
                DrawPanelButton(item);
            }

            if (saved != 0)
            {
                RestoreDC(item.hDC, saved);
            }
        }

        void DrawTrayMenu(const DRAWITEMSTRUCT& item)
        {
            //1. 菜单沿用面板的像素字体和配色，选中项用番茄红突出显示。
            const bool selected = (item.itemState & ODS_SELECTED) != 0;
            const Gdiplus::Color fill = selected ? Gdiplus::Color(255, 190, 89, 44) : PanelBackground;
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

        void TogglePause()
        {
            //1. 先结算到点击时刻，已到期的番茄照常记为完成。
            const ULONGLONG now = GetTickCount64();
            UpdateStatistics(now);
            countdown_.TogglePause(now);

            //2. 继续后按新的截止时间统计本轮，暂停期间不累计休息。
            if (countdown_.State() == ReminderState::Running)
            {
                statistics_.BeginRound(countdown_.Deadline());
                WriteLog(L"Info", L"继续本轮计时，剩余秒数=" + std::to_wstring(countdown_.RemainingSeconds(now)));
            }
            else if (countdown_.State() == ReminderState::Paused)
            {
                WriteLog(L"Info", L"暂停本轮计时，剩余秒数=" + std::to_wstring(countdown_.RemainingSeconds(now)));
            }

            RefreshTray(now);
            RefreshPanel(now);
        }

        void FinishEarly()
        {
            //1. 选择菜单项时可能已经到期，不能重复记一个番茄。
            const ULONGLONG now = GetTickCount64();
            if (!countdown_.FinishEarly(now))
            {
                return;
            }

            //2. 按新的截止时间结算本轮，沿用到期时的保存流程。
            statistics_.BeginRound(countdown_.Deadline());
            UpdateStatistics(now);

            WriteLog(L"Info", L"提前完成本轮，开始休息。");
            RefreshTray(now);
            RefreshPanel(now);
            RefreshHistory();
        }

        void ShowTrayMenu(POINT point)
        {
            //1. 菜单保留文字名称和系统交互，只接管外观绘制。
            wchar_t nextLabel[128] = L"开始计时";
            const ULONGLONG menuNow = GetTickCount64();
            const bool canPause = countdown_.RemainingSeconds(menuNow) != 0;
            if (countdown_.State() == ReminderState::Resting)
            {
                swprintf_s(nextLabel, L"开始计时（休息 %ls）", countdown_.TimerText(menuNow).c_str());
            }

            wchar_t pauseLabel[8]{};
            wcscpy_s(pauseLabel, countdown_.State() == ReminderState::Paused ? L"继续计时" : L"暂停计时");
            MSAAMENUINFO pauseInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::wcslen(pauseLabel)), pauseLabel };
            wchar_t finishLabel[] = L"提前完成";
            MSAAMENUINFO finishInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::size(finishLabel) - 1), finishLabel };
            wchar_t exitLabel[] = L"退出";
            MSAAMENUINFO nextInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::wcslen(nextLabel)), nextLabel };
            MSAAMENUINFO exitInfo{ MSAA_MENU_SIG, static_cast<DWORD>(std::size(exitLabel) - 1), exitLabel };
            HMENU menu = CreatePopupMenu();
            if (menu == nullptr || !AppendMenuW(menu, MF_STRING, IDM_NEXT, nextLabel)
                || (canPause && !AppendMenuW(menu, MF_STRING, IDM_PAUSE, pauseLabel))
                || (canPause && !AppendMenuW(menu, MF_STRING, IDM_FINISH_EARLY, finishLabel))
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
            MENUITEMINFOW pauseStyle = itemStyle;
            pauseStyle.dwItemData = reinterpret_cast<ULONG_PTR>(&pauseInfo);
            MENUITEMINFOW finishStyle = itemStyle;
            finishStyle.dwItemData = reinterpret_cast<ULONG_PTR>(&finishInfo);
            MENUITEMINFOW exitStyle = itemStyle;
            exitStyle.dwItemData = reinterpret_cast<ULONG_PTR>(&exitInfo);
            if (background == nullptr || !SetMenuInfo(menu, &style)
                || !SetMenuItemInfoW(menu, IDM_NEXT, FALSE, &itemStyle)
                || (canPause && !SetMenuItemInfoW(menu, IDM_PAUSE, FALSE, &pauseStyle))
                || (canPause && !SetMenuItemInfoW(menu, IDM_FINISH_EARLY, FALSE, &finishStyle))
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

            //3. 开始计时直接开始完整的新番茄，同时清零休息计时。
            if (command == IDM_NEXT)
            {
                const ULONGLONG now = GetTickCount64();
                UpdateStatistics(now, true);
                countdown_.ApplyIntervalMinutes(countdown_.IntervalMinutes(), now);
                statistics_.BeginRound(countdown_.Deadline());
                WriteLog(L"Info", L"通过托盘开始计时，休息计时已清零，间隔分钟="
                    + std::to_wstring(countdown_.IntervalMinutes()));
                SetPanelStatus(L"新一轮已开始，到时提醒你休息。");
                RefreshTray(now);
                RefreshPanel(now);
            }
            else if (command == IDM_PAUSE)
            {
                TogglePause();
            }
            else if (command == IDM_FINISH_EARLY)
            {
                FinishEarly();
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
        bool HistoryFailure(const std::wstring& message, DWORD error = ERROR_SUCCESS)
        {
            WriteLog(L"Error", message, error);
            historyError_ = message;
            return false;
        }

        void LoadHistory()
        {
            //1. 首次运行允许没有历史文件，其他读取错误禁止覆盖原文件。
            if (GetFileAttributesW(historyPath_.c_str()) == INVALID_FILE_ATTRIBUTES)
            {
                const DWORD error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND)
                {
                    historyLoaded_ = true;
                    return;
                }

                HistoryFailure(L"历史读取失败，原文件已保留。", error);
                return;
            }

            std::string text;
            if (!ReadHistoryFile(historyPath_, text) || !statistics_.Load(text))
            {
                HistoryFailure(L"历史文件无法读取或内容无效，原文件已保留。");
                return;
            }

            historyLoaded_ = true;
            WriteLog(L"Info", L"已加载全部历史，累计番茄数=" + std::to_wstring(statistics_.Total().pomodoros));
        }

        bool SaveHistory()
        {
            if (!historyLoaded_ || !statistics_.Dirty())
            {
                return historyLoaded_;
            }

            if (!WriteHistoryFile(historyPath_, statistics_.Serialize()))
            {
                return HistoryFailure(L"历史保存失败，记录暂留内存。");
            }

            statistics_.MarkSaved();
            historyError_.clear();
            return true;
        }

        void SetHistoryMessage(const std::wstring& text, bool error = false)
        {
            historyMessageError_ = error;
            SetDlgItemTextW(historyDialog_, IDC_HISTORY_MESSAGE, text.c_str());
            InvalidateRect(GetDlgItem(historyDialog_, IDC_HISTORY_MESSAGE), nullptr, FALSE);
        }

        std::wstring ChooseHistoryFile(bool exporting)
        {
            std::wstring result;
            wchar_t path[32768]{};
            if (exporting)
            {
                SYSTEMTIME today{};
                GetLocalTime(&today);
                swprintf_s(path, L"TomatoHistory-%04u-%02u-%02u.tsv", today.wYear, today.wMonth, today.wDay);
            }

            OPENFILENAMEW choice{};
            choice.lStructSize = sizeof(choice);
            choice.hwndOwner = historyDialog_;
            choice.lpstrFilter = L"番茄历史备份 (*.tsv)\0*.tsv\0所有文件\0*.*\0\0";
            choice.lpstrFile = path;
            choice.nMaxFile = static_cast<DWORD>(std::size(path));
            choice.lpstrDefExt = L"tsv";
            choice.lpstrTitle = exporting ? L"导出历史备份" : L"导入历史备份";
            choice.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST
                | (exporting ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
            const BOOL chosen = exporting ? GetSaveFileNameW(&choice) : GetOpenFileNameW(&choice);
            if (chosen)
            {
                result = path;
            }
            else
            {
                const DWORD error = CommDlgExtendedError();
                if (error != 0)
                {
                    WriteLog(L"Error", L"打开历史文件选择窗口失败。", error);
                    SetHistoryMessage(L"无法打开文件选择窗口，请重试。", true);
                }
            }

            return result;
        }

        void ExportHistory()
        {
            const std::wstring path = ChooseHistoryFile(true);
            if (path.empty())
            {
                return;
            }

            if (_wcsicmp(path.c_str(), historyPath_.c_str()) == 0)
            {
                SetHistoryMessage(L"请另选备份文件，保留正在使用的历史文件。", true);
                return;
            }

            UpdateStatistics(GetTickCount64());
            if (!historyLoaded_ || !WriteHistoryFile(path, statistics_.Serialize()))
            {
                SetHistoryMessage(L"导出失败，当前历史未改变。请检查文件和写入权限。", true);
                return;
            }

            WriteLog(L"Info", L"已导出全部历史，文件=" + path);
            SetHistoryMessage(L"全部历史已导出，可将备份文件复制到其他位置保存。");
        }

        void PrepareHistoryImport()
        {
            const std::wstring path = ChooseHistoryFile(false);
            if (path.empty())
            {
                return;
            }

            Statistics candidate = statistics_;
            std::string text;
            if (!ReadHistoryFile(path, text) || !candidate.Load(text))
            {
                WriteLog(L"Warning", L"导入备份无效，保留当前全部历史，文件=" + path);
                SetHistoryMessage(L"备份文件无效，当前历史未改变。请选择本程序导出的备份。", true);
                return;
            }

            pendingImport_ = std::move(text);
            SetDlgItemTextW(historyDialog_, IDC_IMPORT, L"确认恢复");
            SetDlgItemTextW(historyDialog_, IDC_EXPORT, L"取消恢复");
            SetHistoryMessage(L"备份共 " + std::to_wstring(candidate.Total().pomodoros)
                + L" 个番茄。恢复将替换全部历史，并自动备份当前记录。");
        }

        void CancelHistoryImport()
        {
            pendingImport_.clear();
            SetDlgItemTextW(historyDialog_, IDC_IMPORT, L"导入备份");
            SetDlgItemTextW(historyDialog_, IDC_EXPORT, L"导出备份");
        }

        void RestoreHistory()
        {
            //1. 先结算当前时间并保存，校验备份期间不修改任何现有记录。
            UpdateStatistics(GetTickCount64(), true);
            if (historyLoaded_ && statistics_.Dirty())
            {
                SetHistoryMessage(L"当前记录未能保存，已取消恢复，避免丢失记录。", true);
                return;
            }

            Statistics candidate = statistics_;
            if (!candidate.Load(pendingImport_))
            {
                SetHistoryMessage(L"备份内容无效，当前历史未改变。", true);
                return;
            }

            //2. 为恢复前的原文件单独保留备份，后续自动保存不会覆盖它。
            if (GetFileAttributesW(historyPath_.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                SYSTEMTIME now{};
                GetLocalTime(&now);
                wchar_t suffix[80]{};
                swprintf_s(suffix, L".before-import-%04u%02u%02u-%02u%02u%02u-%03u.bak",
                    now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
                if (!CopyFileW(historyPath_.c_str(), (historyPath_ + suffix).c_str(), TRUE))
                {
                    const DWORD error = GetLastError();
                    WriteLog(L"Error", L"备份恢复前的历史失败，取消恢复。", error);
                    SetHistoryMessage(L"无法备份当前记录，已取消恢复，当前历史未改变。", true);
                    return;
                }
            }
            else
            {
                const DWORD error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND)
                {
                    WriteLog(L"Error", L"检查恢复前的历史失败，取消恢复。", error);
                    SetHistoryMessage(L"无法检查当前历史，已取消恢复。", true);
                    return;
                }
            }

            //3. 新历史完整落盘后才更新内存，保留正在运行的番茄和休息计时。
            if (!WriteHistoryFile(historyPath_, candidate.Serialize()))
            {
                SetHistoryMessage(L"恢复失败，当前历史未改变，原文件已保留。", true);
                return;
            }

            statistics_.RestoreHistory(candidate);
            statistics_.MarkSaved();
            historyLoaded_ = true;
            historyError_.clear();
            CancelHistoryImport();
            RefreshPanel(GetTickCount64());
            RefreshHistory();
            WriteLog(L"Info", L"已恢复全部历史，累计番茄数=" + std::to_wstring(statistics_.Total().pomodoros));
            SetHistoryMessage(L"历史已恢复。恢复前的记录已另存备份，当前计时保持不变。");
        }

        void UpdateStatistics(ULONGLONG now, bool forceSave = false)
        {
            const bool completed = countdown_.State() != ReminderState::Paused
                && statistics_.Advance(now, WallMilliseconds(), countdown_.RestMilliseconds(now));
            if (completed)
            {
                WriteLog(L"Info", L"完成一个番茄，累计数量=" + std::to_wstring(statistics_.Total().pomodoros));
            }

            //1. 到期和重新计时立即保存，休息期间每分钟保存一次。
            if (forceSave || completed || now - lastHistorySave_ >= 60000)
            {
                SaveHistory();
                lastHistorySave_ = now;
            }
        }

        void ShowHistory()
        {
            if (historyDialog_ == nullptr)
            {
                if (CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_HISTORY), dialog_,
                    HistoryProcedure, reinterpret_cast<LPARAM>(this)) == nullptr)
                {
                    const DWORD error = GetLastError();
                    WriteLog(L"Error", L"打开历史日历失败。", error);
                    SetPanelStatus(L"无法打开历史日历，请稍后重试。", true);
                    return;
                }
            }

            if (historyDialog_ == nullptr)
            {
                return;
            }

            calendar_.Select(Statistics::DateKey(WallMilliseconds()));
            CancelHistoryImport();
            SetHistoryMessage(L"绿框：今天，红底：选中日期，小番茄：当天有记录。");
            RefreshHistory();
            ShowWindow(historyDialog_, SW_SHOW);
            SetForegroundWindow(historyDialog_);
        }

        void RefreshHistory()
        {
            if (historyDialog_ == nullptr)
            {
                return;
            }

            //1. 选日只更新查看日期，计时和统计始终独立运行。
            const int date = calendar_.Selected();
            wchar_t heading[32]{};
            swprintf_s(heading, L"%04d-%02d-%02d", date / 10000, date / 100 % 100, date % 100);
            const DayStatistics day = statistics_.Day(date);
            std::wstring text = std::wstring(heading) + L"\n";
            if (!historyLoaded_)
            {
                text += L"历史暂不可用，可从备份恢复。";
            }
            else if (day.pomodoros == 0 && day.restMilliseconds == 0)
            {
                text += L"当天无记录";
            }
            else
            {
                text += FormatStatistics(day);
            }

            const auto update = [this](int control, const std::wstring& value)
            {
                wchar_t current[256]{};
                GetDlgItemTextW(historyDialog_, control, current, static_cast<int>(std::size(current)));
                if (value != current)
                {
                    SetDlgItemTextW(historyDialog_, control, value.c_str());
                    InvalidateRect(GetDlgItem(historyDialog_, control), nullptr, FALSE);
                }
            };
            update(IDC_DAY_STATS, text);
            update(IDC_MONTH_TITLE, std::to_wstring(calendar_.Year()) + L" 年 "
                + std::to_wstring(calendar_.Month()) + L" 月");

            //2. 日期完整名称用于键盘和辅助工具，图形只绘制日号及记录标记。
            const auto dates = calendar_.Dates();
            const int today = Statistics::DateKey(WallMilliseconds());
            for (size_t index = 0; index < dates.size(); ++index)
            {
                const int value = dates[index];
                wchar_t name[32]{};
                swprintf_s(name, L"%04d-%02d-%02d", value / 10000, value / 100 % 100, value % 100);
                update(IDC_DAY_FIRST + static_cast<int>(index), name);
                EnableWindow(GetDlgItem(historyDialog_, IDC_DAY_FIRST + static_cast<int>(index)),
                    value >= 19700101 && value <= 30001231);
                const DayStatistics record = statistics_.Day(value);
                if (calendarDrawnDate_ != date || calendarDrawnToday_ != today || record.pomodoros != calendarDrawnCounts_[index]
                    || (record.restMilliseconds != 0) != calendarDrawnRest_[index])
                {
                    InvalidateRect(GetDlgItem(historyDialog_, IDC_DAY_FIRST + static_cast<int>(index)), nullptr, FALSE);
                }

                calendarDrawnCounts_[index] = record.pomodoros;
                calendarDrawnRest_[index] = record.restMilliseconds != 0;
            }

            calendarDrawnDate_ = date;
            calendarDrawnToday_ = today;
            EnableWindow(GetDlgItem(historyDialog_, IDC_PREV_MONTH), date / 100 > 197001);
            EnableWindow(GetDlgItem(historyDialog_, IDC_NEXT_MONTH), date / 100 < 300012);
            EnableWindow(GetDlgItem(historyDialog_, IDC_PREV_YEAR), calendar_.Year() > 1970);
            EnableWindow(GetDlgItem(historyDialog_, IDC_NEXT_YEAR), calendar_.Year() < 3000);
        }

        void FocusSelectedDate()
        {
            const auto dates = calendar_.Dates();
            for (size_t index = 0; index < dates.size(); ++index)
            {
                if (dates[index] == calendar_.Selected())
                {
                    SetFocus(GetDlgItem(historyDialog_, IDC_DAY_FIRST + static_cast<int>(index)));
                    return;
                }
            }
        }

        bool CreateCalendarControls()
        {
            RECT grid{};
            GetWindowRect(GetDlgItem(historyDialog_, IDC_CALENDAR), &grid);
            MapWindowPoints(nullptr, historyDialog_, reinterpret_cast<POINT*>(&grid), 2);
            ShowWindow(GetDlgItem(historyDialog_, IDC_CALENDAR), SW_HIDE);
            RECT weekdays{ 12, 60, 232, 70 };
            MapDialogRect(historyDialog_, &weekdays);
            const wchar_t* names[] = { L"一", L"二", L"三", L"四", L"五", L"六", L"日" };
            const int gap = (std::max)(2, static_cast<int>(PanelTextSize() / 12));
            for (int column = 0; column < 7; ++column)
            {
                const int left = weekdays.left + (weekdays.right - weekdays.left) * column / 7;
                const int right = weekdays.left + (weekdays.right - weekdays.left) * (column + 1) / 7;
                if (CreateWindowExW(0, L"STATIC", names[column], WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                    left, weekdays.top, right - left, weekdays.bottom - weekdays.top, historyDialog_,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_WEEK_FIRST + column)), instance, nullptr) == nullptr)
                {
                    const DWORD error = GetLastError();
                    WriteLog(L"Error", L"创建日历星期标题失败。", error);
                    return false;
                }
            }

            for (int index = 0; index < 42; ++index)
            {
                const int column = index % 7;
                const int row = index / 7;
                const int left = grid.left + (grid.right - grid.left) * column / 7;
                const int right = grid.left + (grid.right - grid.left) * (column + 1) / 7;
                const int top = grid.top + (grid.bottom - grid.top) * row / 6;
                const int bottom = grid.top + (grid.bottom - grid.top) * (row + 1) / 6;
                HWND button = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    left + gap, top + gap, right - left - 2 * gap, bottom - top - 2 * gap, historyDialog_,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DAY_FIRST + index)), instance, nullptr);
                if (button == nullptr)
                {
                    const DWORD error = GetLastError();
                    WriteLog(L"Error", L"创建日历日期按钮失败。", error);
                    return false;
                }

                if (!SetWindowSubclass(button, ButtonProcedure, 1, reinterpret_cast<DWORD_PTR>(this)))
                {
                    WriteLog(L"Warning", L"设置日历键盘操作失败，保留鼠标选择。");
                }
            }

            return true;
        }

        static INT_PTR CALLBACK HistoryProcedure(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* app = reinterpret_cast<TrayApplication*>(GetWindowLongPtrW(dialog, DWLP_USER));
            if (message == WM_INITDIALOG)
            {
                app = reinterpret_cast<TrayApplication*>(lParam);
                app->historyDialog_ = dialog;
                SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(app));
                SetWindowTextW(dialog, L"番茄手账");
                HICON icon = LoadIconW(app->instance, MAKEINTRESOURCEW(IDI_APP));
                SendMessageW(dialog, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
                SendMessageW(dialog, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
                for (int id : { IDCANCEL, IDC_PREV_YEAR, IDC_PREV_MONTH, IDC_NEXT_MONTH,
                    IDC_NEXT_YEAR, IDC_IMPORT, IDC_EXPORT, IDC_TODAY })
                {
                    if (!SetWindowSubclass(GetDlgItem(dialog, id), ButtonProcedure, 1, reinterpret_cast<DWORD_PTR>(app)))
                    {
                        WriteLog(L"Warning", L"历史窗口按钮自绘设置失败，控件=" + std::to_wstring(id));
                    }
                }

                if (!app->CreateCalendarControls())
                {
                    DestroyWindow(dialog);
                    return TRUE;
                }

                RECT bounds{};
                RECT work{};
                GetWindowRect(dialog, &bounds);
                SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
                SetWindowPos(dialog, nullptr, work.left + (work.right - work.left - bounds.right + bounds.left) / 2,
                    work.top + (work.bottom - work.top - bounds.bottom + bounds.top) / 2,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER);
                return TRUE;
            }

            if (app == nullptr)
            {
                return FALSE;
            }

            if (message == WM_ERASEBKGND)
            {
                return TRUE;
            }

            if (message == WM_PAINT)
            {
                app->PaintHistory();
                return TRUE;
            }

            if (message == WM_DRAWITEM)
            {
                app->DrawItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
                SetWindowLongPtrW(dialog, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            if (message == WM_NCHITTEST)
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ScreenToClient(dialog, &point);
                RECT header{ 6, 0, 210, 28 };
                MapDialogRect(dialog, &header);
                if (PtInRect(&header, point))
                {
                    SetWindowLongPtrW(dialog, DWLP_MSGRESULT, HTCAPTION);
                    return TRUE;
                }
            }

            if (message == WM_COMMAND)
            {
                const int id = LOWORD(wParam);
                if (id >= IDC_DAY_FIRST && id < IDC_DAY_FIRST + 42)
                {
                    app->calendar_.Select(app->calendar_.Dates()[id - IDC_DAY_FIRST]);
                    app->RefreshHistory();
                    app->FocusSelectedDate();
                    return TRUE;
                }

                if (id == IDC_PREV_MONTH || id == IDC_NEXT_MONTH || id == IDC_PREV_YEAR || id == IDC_NEXT_YEAR)
                {
                    const int months = id == IDC_PREV_MONTH ? -1 : id == IDC_NEXT_MONTH ? 1 : id == IDC_PREV_YEAR ? -12 : 12;
                    app->calendar_.Move(months);
                    app->RefreshHistory();
                    return TRUE;
                }

                if (id == IDC_TODAY)
                {
                    app->calendar_.Select(Statistics::DateKey(WallMilliseconds()));
                    app->RefreshHistory();
                    return TRUE;
                }

                if (id == IDC_IMPORT)
                {
                    if (app->pendingImport_.empty())
                    {
                        app->PrepareHistoryImport();
                    }
                    else
                    {
                        app->RestoreHistory();
                    }

                    return TRUE;
                }

                if (id == IDC_EXPORT)
                {
                    if (app->pendingImport_.empty())
                    {
                        app->ExportHistory();
                    }
                    else
                    {
                        app->CancelHistoryImport();
                        app->SetHistoryMessage(L"已取消恢复，当前历史保持不变。");
                    }

                    return TRUE;
                }
            }

            if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL))
            {
                app->CancelHistoryImport();
                DestroyWindow(dialog);
                return TRUE;
            }

            if (message == WM_NCDESTROY)
            {
                app->historyDialog_ = nullptr;
                app->calendarDrawnDate_ = 0;
                SetWindowLongPtrW(dialog, DWLP_USER, 0);
            }

            return FALSE;
        }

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

            const int id = GetDlgCtrlID(button);
            const bool calendarDay = GetParent(button) == app->historyDialog_
                && id >= IDC_DAY_FIRST && id < IDC_DAY_FIRST + 42;
            // 自绘按钮不会自动成为默认按钮。焦点移到退出时，让回车执行当前选择。
            if (message == WM_GETDLGCODE && id == IDC_EXIT_CONFIRM && GetFocus() == button)
            {
                return DefSubclassProc(button, message, wParam, lParam) | DLGC_DEFPUSHBUTTON;
            }

            if (calendarDay && message == WM_GETDLGCODE)
            {
                return DefSubclassProc(button, message, wParam, lParam) | DLGC_WANTARROWS;
            }

            if (calendarDay && message == WM_KEYDOWN)
            {
                const auto dates = app->calendar_.Dates();
                if (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)
                {
                    app->calendar_.Select(dates[id - IDC_DAY_FIRST]);
                    const int days = wParam == VK_LEFT ? -1 : wParam == VK_RIGHT ? 1 : wParam == VK_UP ? -7 : 7;
                    app->calendar_.MoveDays(days);
                    app->RefreshHistory();
                    app->FocusSelectedDate();
                    return 0;
                }
            }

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

        static INT_PTR CALLBACK ConfirmExitProcedure(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* app = reinterpret_cast<TrayApplication*>(GetWindowLongPtrW(dialog, DWLP_USER));
            if (message == WM_INITDIALOG)
            {
                //1. 提示框居中显示在主面板上，默认选中取消，避免误按回车退出。
                app = reinterpret_cast<TrayApplication*>(lParam);
                SetWindowLongPtrW(dialog, DWLP_USER, lParam);
                SetWindowTextW(dialog, L"退出确认");
                for (int id : { IDCANCEL, IDC_EXIT_CANCEL, IDC_EXIT_CONFIRM })
                {
                    if (!SetWindowSubclass(GetDlgItem(dialog, id), ButtonProcedure, 1, reinterpret_cast<DWORD_PTR>(app)))
                    {
                        WriteLog(L"Warning", L"退出提示按钮自绘设置失败，控件=" + std::to_wstring(id));
                    }
                }

                RECT owner{};
                RECT bounds{};
                GetWindowRect(app->dialog_, &owner);
                GetWindowRect(dialog, &bounds);
                SetWindowPos(dialog, nullptr, owner.left + (owner.right - owner.left - bounds.right + bounds.left) / 2,
                    owner.top + (owner.bottom - owner.top - bounds.bottom + bounds.top) / 2,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER);

                SendMessageW(dialog, DM_SETDEFID, IDC_EXIT_CANCEL, 0);
                SetFocus(GetDlgItem(dialog, IDC_EXIT_CANCEL));
                return FALSE;
            }

            if (app == nullptr)
            {
                return FALSE;
            }

            if (message == WM_ERASEBKGND)
            {
                return TRUE;
            }

            if (message == WM_PAINT)
            {
                app->PaintPanel(dialog);
                return TRUE;
            }

            if (message == WM_DRAWITEM)
            {
                app->DrawItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
                SetWindowLongPtrW(dialog, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            //2. 只有明确选择“暂停并退出”才结束计时，关闭提示和按 Esc 都取消退出。
            if (message == WM_CLOSE || (message == WM_COMMAND
                && (LOWORD(wParam) == IDCANCEL || LOWORD(wParam) == IDC_EXIT_CANCEL)))
            {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }

            if (message == WM_COMMAND && LOWORD(wParam) == IDC_EXIT_CONFIRM)
            {
                EndDialog(dialog, IDOK);
                return TRUE;
            }

            return FALSE;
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
                for (int control : { IDC_MINIMIZE, IDCANCEL, IDC_ACTION, IDC_PAUSE, IDC_FINISH_EARLY, IDOK, IDC_HISTORY })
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
                app->PaintPanel(dialog);
                return TRUE;
            }

            if (app != nullptr && message == WM_DRAWITEM)
            {
                app->DrawItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
                SetWindowLongPtrW(dialog, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }

            if (app != nullptr && message == WM_CTLCOLOREDIT)
            {
                HDC device = reinterpret_cast<HDC>(wParam);
                SetBkColor(device, RGB(255, 245, 212));
                SetTextColor(device, RGB(88, 51, 28));
                SetDCBrushColor(device, RGB(255, 245, 212));
                return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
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
                    if (app->countdown_.State() == ReminderState::Running
                        && app->countdown_.RemainingSeconds(GetTickCount64()) > 0)
                    {
                        const INT_PTR choice = DialogBoxParamW(app->instance, MAKEINTRESOURCEW(IDD_CONFIRM_EXIT),
                            dialog, ConfirmExitProcedure, reinterpret_cast<LPARAM>(app));
                        if (choice == -1)
                        {
                            WriteLog(L"Error", L"无法打开退出提示，保留当前计时。", GetLastError());
                        }

                        if (choice != IDOK)
                        {
                            return TRUE;
                        }

                        // 等待确认时，本轮可能已经结束或被用户暂停。
                        if (app->countdown_.State() == ReminderState::Running)
                        {
                            app->TogglePause();
                        }
                    }

                    WriteLog(L"Info", L"点击关闭，退出休息提醒。");
                    PostMessageW(app->window, WM_CLOSE, 0, 0);
                    return TRUE;
                }

                if (command == IDC_MINIMIZE)
                {
                    app->HideToTray();
                    return TRUE;
                }

                if (command == IDC_HISTORY)
                {
                    app->ShowHistory();
                    return TRUE;
                }

                if (command == IDC_PAUSE)
                {
                    app->TogglePause();
                    return TRUE;
                }

                if (command == IDC_FINISH_EARLY)
                {
                    app->FinishEarly();
                    return TRUE;
                }

                if (command == IDOK || command == IDC_ACTION)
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

                    //3. 先保存时长，再开始计时或留到下轮使用，保存失败不改变计时。
                    const ULONGLONG now = GetTickCount64();
                    std::wstring status;
                    if (command == IDC_ACTION)
                    {
                        app->UpdateStatistics(now, true);
                        app->countdown_.ApplyIntervalMinutes(minutes, now);
                        app->statistics_.BeginRound(app->countdown_.Deadline());
                        status = L"已保存：开始计时 " + std::to_wstring(minutes) + L" 分钟。";
                        WriteLog(L"Info", L"已保存时长并开始计时，休息计时已清零，分钟=" + std::to_wstring(minutes));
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
                    if (command == IDC_ACTION)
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
            statusUntil_ = error ? 0 : GetTickCount64() + 3500;
            SetDlgItemTextW(dialog_, IDC_SAVE_STATUS, text.c_str());
            InvalidateRect(GetDlgItem(dialog_, IDC_SAVE_STATUS), nullptr, FALSE);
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

        void PaintHistory()
        {
            PAINTSTRUCT paint{};
            HDC device = BeginPaint(historyDialog_, &paint);
            RECT client{};
            GetClientRect(historyDialog_, &client);
            Gdiplus::Bitmap bitmap(client.right, client.bottom, PixelFormat32bppARGB);
            Gdiplus::Graphics graphics(&bitmap);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            DrawWoodFrame(graphics, client, (std::max)(1.0f, PanelTextSize() / 12));
            Gdiplus::Graphics target(device);
            target.DrawImage(&bitmap, 0, 0);
            target.Flush(Gdiplus::FlushIntentionSync);
            EndPaint(historyDialog_, &paint);
        }

        void PaintPanel(HWND dialog)
        {
            PAINTSTRUCT paint{};
            HDC device = BeginPaint(dialog, &paint);
            RECT client{};
            GetClientRect(dialog, &client);
            Gdiplus::Bitmap bitmap(client.right, client.bottom, PixelFormat32bppARGB);
            Gdiplus::Graphics graphics(&bitmap);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            graphics.Clear(PanelBackground);

            DrawWoodFrame(graphics, client, (std::max)(1.0f, PanelTextSize() / 12));

            //1. 主面板和退出提示共用番茄图标和木框。
            RECT icon{ 12, 10, 21, 18 };
            MapDialogRect(dialog, &icon);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            DrawTomato(graphics, static_cast<float>(icon.left), static_cast<float>(icon.top),
                static_cast<float>(icon.right - icon.left));

            //2. 分隔线和输入框按各自窗口的控件位置绘制。
            Gdiplus::Pen line(Gdiplus::Color(255, 196, 151, 91), 1.0f);
            if (dialog == dialog_)
            {
                RECT dividers{ 12, 113, 172, 156 };
                RECT input{ 122, 161, 153, 176 };
                MapDialogRect(dialog, &dividers);
                MapDialogRect(dialog, &input);

                graphics.DrawLine(&line, dividers.left, dividers.top, dividers.right, dividers.top);
                graphics.DrawLine(&line, dividers.left, dividers.bottom, dividers.right, dividers.bottom);
                DrawRoundedRectangle(graphics, Gdiplus::RectF(static_cast<float>(input.left),
                    static_cast<float>(input.top), static_cast<float>(input.right - input.left),
                    static_cast<float>(input.bottom - input.top)), 0,
                    Gdiplus::Color(255, 255, 245, 212), Gdiplus::Color(255, 156, 103, 53));
            }
            else
            {
                RECT divider{ 12, 24, 152, 24 };
                MapDialogRect(dialog, &divider);
                graphics.DrawLine(&line, divider.left, divider.top, divider.right, divider.top);
            }

            Gdiplus::Graphics target(device);
            target.DrawImage(&bitmap, 0, 0);
            target.Flush(Gdiplus::FlushIntentionSync);
            EndPaint(dialog, &paint);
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

        void DrawToday(const DRAWITEMSTRUCT& item)
        {
            //1. 标签和数值共用左右两列，按手账区域的实际大小缩放。
            Gdiplus::Graphics graphics(item.hDC);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintSingleBitPerPixelGridFit);
            const float width = static_cast<float>(item.rcItem.right - item.rcItem.left);
            const float height = static_cast<float>(item.rcItem.bottom - item.rcItem.top);
            const float scale = (std::min)(width / 280, height / 102);
            DrawRoundedRectangle(graphics, Gdiplus::RectF(0, 0, width - 1, height - 1), 0,
                Gdiplus::Color(255, 246, 217, 158), Gdiplus::Color(255, 194, 139, 76));

            const DayStatistics day = statistics_.Day(Statistics::DateKey(WallMilliseconds()));
            Gdiplus::Font label(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI",
                PanelTextSize(), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel, pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::SolidBrush text(Gdiplus::Color(255, 128, 87, 48));
            const float left = 12 * scale;
            const float right = width - 119 * scale;
            graphics.DrawString(L"完成番茄", -1, &label, Gdiplus::PointF(left, 12 * scale), &text);
            graphics.DrawString(L"休息时长", -1, &label, Gdiplus::PointF(right, 12 * scale), &text);

            //2. 用等宽数字显示数量和休息时长，秒数变化时保持各位对齐。
            const std::wstring count = std::to_wstring(day.pomodoros);
            const std::wstring duration = FormatRestDuration(day);
            Gdiplus::Font number(L"Consolas", 23 * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush ink(Gdiplus::Color(255, 88, 51, 28));
            const Gdiplus::PointF position(left, 31 * scale);
            Gdiplus::RectF bounds;
            graphics.MeasureString(count.c_str(), -1, &number, position, &bounds);
            graphics.DrawString(count.c_str(), -1, &number, position, &ink);
            graphics.DrawString(L"个", -1, &label, Gdiplus::PointF(bounds.GetRight(), 40 * scale), &text);
            graphics.DrawString(duration.c_str(), -1, &number, Gdiplus::PointF(right, position.Y), &ink);

            //3. 最多画 11 个番茄，多出的用省略号表示。
            constexpr int limit = 11;
            for (int i = 0; i < limit && static_cast<std::uint64_t>(i) < day.pomodoros; ++i)
            {
                DrawTomato(graphics, left + i * 22 * scale, 70 * scale, 18 * scale);
            }

            if (day.pomodoros > limit)
            {
                graphics.DrawString(L"...", -1, &label, Gdiplus::PointF(left + limit * 22 * scale, 70 * scale), &text);
            }
        }

        void DrawPanelText(const DRAWITEMSTRUCT& item)
        {
            if (item.CtlID == IDC_TODAY_STATS && historyLoaded_)
            {
                DrawToday(item);
                return;
            }

            //1. 正文统一绘制，避免系统主题改变字体和文字颜色。
            const bool timer = item.CtlID == IDC_REMAINING;
            const bool heading = item.CtlID == IDC_TITLE || item.CtlID == IDC_SECTION
                || item.CtlID == IDC_STATS_TITLE || item.CtlID == IDC_MONTH_TITLE || item.CtlID == IDC_EXIT_QUESTION;
            float size = PanelTextSize();
            // 分钟数达到三位时用正文字号，给右侧两个按钮留出空间。
            if (timer && GetWindowTextLengthW(item.hwndItem) <= 5)
            {
                size *= 1.8f;
            }
            else if (heading)
            {
                size *= 1.15f;
            }

            if (pixelFontReady_)
            {
                size = (std::max)(12.0f, static_cast<int>(size / 12.0f) * 12.0f);
            }

            Gdiplus::Color color(255, 128, 87, 48);
            if (item.CtlID == IDC_STATS_TITLE && !historyError_.empty())
            {
                color = Gdiplus::Color(255, 190, 48, 40);
            }
            else if (timer || heading)
            {
                color = Gdiplus::Color(255, 88, 51, 28);
            }
            else if (item.CtlID == IDC_STATE)
            {
                color = countdown_.State() == ReminderState::Resting
                    ? Gdiplus::Color(255, 71, 112, 45) : Gdiplus::Color(255, 177, 73, 42);
            }
            else if ((item.CtlID == IDC_SAVE_STATUS && statusError_)
                || (item.CtlID == IDC_HISTORY_MESSAGE && historyMessageError_))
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

            // 间隔标签和单位沿用输入框字体，按相同字高居中。
            if (item.CtlID == IDC_SECTION || item.CtlID == IDC_UNIT)
            {
                graphics.Flush(Gdiplus::FlushIntentionSync);
                HFONT inputFont = reinterpret_cast<HFONT>(SendDlgItemMessageW(dialog_, IDC_MINUTES, WM_GETFONT, 0, 0));
                SelectObject(item.hDC, inputFont);
                SetBkMode(item.hDC, TRANSPARENT);
                SetTextColor(item.hDC, RGB(color.GetR(), color.GetG(), color.GetB()));
                RECT bounds = item.rcItem;
                DrawTextW(item.hDC, label, -1, &bounds, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                return;
            }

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
            format.SetLineAlignment(item.CtlID == IDC_SAVE_STATUS || item.CtlID == IDC_DAY_STATS
                || item.CtlID == IDC_HISTORY_MESSAGE
                ? Gdiplus::StringAlignmentNear : Gdiplus::StringAlignmentCenter);
            // 像素字体的小号半角冒号不清晰，只在绘制时改用全角冒号。
            if (pixelFontReady_ && (item.CtlID == IDC_TOTAL_REST || item.CtlID == IDC_DAY_STATS))
            {
                std::replace(label, label + std::wcslen(label), L':', L'：');
            }

            if (item.CtlID == IDC_TOTAL_REST)
            {
                format.SetAlignment(Gdiplus::StringAlignmentFar);
            }
            else if (item.CtlID == IDC_GUIDANCE || item.CtlID == IDC_MONTH_TITLE || item.CtlID == IDC_EXIT_QUESTION
                || (item.CtlID >= IDC_WEEK_FIRST && item.CtlID < IDC_WEEK_FIRST + 7))
            {
                format.SetAlignment(Gdiplus::StringAlignmentCenter);
            }

            graphics.DrawString(label, -1, &font, Gdiplus::RectF(static_cast<float>(item.rcItem.left),
                static_cast<float>(item.rcItem.top), static_cast<float>(item.rcItem.right - item.rcItem.left),
                static_cast<float>(item.rcItem.bottom - item.rcItem.top)), &format, &brush);
        }

        void DrawCalendarDay(const DRAWITEMSTRUCT& item)
        {
            const int date = calendar_.Dates()[item.CtlID - IDC_DAY_FIRST];
            const bool selected = date == calendar_.Selected();
            const bool currentMonth = date / 100 == calendar_.Selected() / 100;
            const bool hovered = IsWindowEnabled(item.hwndItem) && hoveredButton_ == item.hwndItem;
            const DayStatistics record = statistics_.Day(date);
            const bool recorded = record.pomodoros != 0 || record.restMilliseconds != 0;
            const float pixel = (std::max)(1.0f, PanelTextSize() / 12);
            const Gdiplus::Color fill = selected
                ? (hovered ? Gdiplus::Color(255, 130, 48, 24) : Gdiplus::Color(255, 184, 81, 39))
                : hovered ? Gdiplus::Color(255, 158, 94, 39) : PanelBackground;
            const Gdiplus::Color ink = selected || hovered ? Gdiplus::Color(255, 255, 246, 212)
                : currentMonth ? Gdiplus::Color(255, 94, 57, 30) : Gdiplus::Color(255, 168, 137, 94);
            Gdiplus::Graphics graphics(item.hDC);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            Gdiplus::SolidBrush background(fill);
            graphics.FillRectangle(&background, item.rcItem.left, item.rcItem.top,
                item.rcItem.right - item.rcItem.left, item.rcItem.bottom - item.rcItem.top);

            //1. 今天用绿框标记，选中日期用红底，两种标记可以同时显示。
            const bool today = date == Statistics::DateKey(WallMilliseconds());
            if (selected || hovered || today)
            {
                const float width = (today || hovered) ? 2 * pixel : pixel;
                Gdiplus::Pen border(today ? Gdiplus::Color(255, 71, 112, 45) : Gdiplus::Color(255, 82, 43, 29), width);
                graphics.DrawRectangle(&border, item.rcItem.left + width / 2, item.rcItem.top + width / 2,
                    item.rcItem.right - item.rcItem.left - width, item.rcItem.bottom - item.rcItem.top - width);
            }

            Gdiplus::Font font(pixelFontReady_ ? L"Fusion Pixel 12px Prop zh-Hans" : L"Microsoft YaHei UI",
                PanelTextSize(), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel, pixelFontReady_ ? &pixelFonts_ : nullptr);
            Gdiplus::SolidBrush foreground(ink);
            Gdiplus::StringFormat format;
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintSingleBitPerPixelGridFit);
            const std::wstring label = std::to_wstring(date % 100);
            graphics.DrawString(label.c_str(), -1, &font, Gdiplus::RectF(static_cast<float>(item.rcItem.left),
                static_cast<float>(item.rcItem.top), static_cast<float>(item.rcItem.right - item.rcItem.left),
                static_cast<float>(item.rcItem.bottom - item.rcItem.top) - 9 * pixel), &format, &foreground);

            //2. 有番茄或休息记录就画一个像素番茄，不把长时间休息误显示为空白。
            if (recorded)
            {
                const float size = 10 * pixel;
                DrawTomato(graphics, (item.rcItem.left + item.rcItem.right - size) / 2, item.rcItem.bottom - size - 3 * pixel, size);
            }

            graphics.Flush(Gdiplus::FlushIntentionSync);
            if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0)
            {
                RECT focus = item.rcItem;
                InflateRect(&focus, -3, -3);
                DrawFocusRect(item.hDC, &focus);
            }
        }

        void DrawPanelButton(const DRAWITEMSTRUCT& item)
        {
            if (item.CtlID >= IDC_DAY_FIRST && item.CtlID < IDC_DAY_FIRST + 42)
            {
                DrawCalendarDay(item);
                return;
            }

            //1. 主要操作用番茄红，次要操作用木色。
            const bool disabled = (item.itemState & ODS_DISABLED) != 0;
            const bool pressed = (item.itemState & ODS_SELECTED) != 0;
            const bool hovered = !disabled && hoveredButton_ == item.hwndItem;
            const bool primary = item.CtlID == IDC_ACTION || item.CtlID == IDC_EXIT_CONFIRM
                || (item.CtlID == IDC_IMPORT && !pendingImport_.empty());
            const bool historyLink = item.CtlID == IDC_HISTORY;
            const bool secondary = item.CtlID == IDOK || item.CtlID == IDC_EXIT_CANCEL || item.CtlID == IDC_IMPORT
                || item.CtlID == IDC_EXPORT || item.CtlID == IDC_TODAY
                || (item.CtlID >= IDC_PREV_YEAR && item.CtlID <= IDC_NEXT_YEAR);
            const Gdiplus::Color backdrop = PanelBackground;
            Gdiplus::Color fill = backdrop;
            Gdiplus::Color border(255, 145, 91, 45);
            COLORREF textColor = RGB(116, 76, 40);
            if (disabled)
            {
                fill = Gdiplus::Color(255, 225, 205, 164);
                textColor = RGB(161, 132, 92);
            }
            else if (primary)
            {
                fill = pressed ? Gdiplus::Color(255, 105, 38, 21)
                    : hovered ? Gdiplus::Color(255, 138, 53, 27) : Gdiplus::Color(255, 190, 89, 44);
                border = hovered || pressed ? Gdiplus::Color(255, 101, 48, 27) : border;
                textColor = RGB(255, 255, 255);
            }
            else if (secondary)
            {
                fill = pressed ? Gdiplus::Color(255, 116, 64, 29)
                    : hovered ? Gdiplus::Color(255, 158, 94, 39) : Gdiplus::Color(255, 239, 204, 143);
                border = hovered || pressed ? Gdiplus::Color(255, 82, 43, 29) : border;
                textColor = hovered || pressed ? RGB(255, 246, 212) : RGB(88, 51, 28);
            }
            else if (pressed || hovered)
            {
                fill = pressed ? Gdiplus::Color(255, 116, 64, 29) : Gdiplus::Color(255, 158, 94, 39);
                border = Gdiplus::Color(255, 82, 43, 29);
                textColor = RGB(255, 246, 212);
                if (item.CtlID == IDCANCEL)
                {
                    fill = pressed ? Gdiplus::Color(255, 105, 38, 21) : Gdiplus::Color(255, 138, 53, 27);
                    border = Gdiplus::Color(255, 101, 48, 27);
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
            const float outline = (std::max)(2.0f, PanelTextSize() / 6);

            //2. 关闭和最小化按钮直接画线条，不额外绘制外框。
            if (item.CtlID == IDCANCEL || item.CtlID == IDC_MINIMIZE)
            {
                if (pressed || hovered)
                {
                    DrawRoundedRectangle(graphics, Gdiplus::RectF(item.rcItem.left + 1.0f,
                        item.rcItem.top + 1.0f, width - 2, height - 2), 0, fill, border);
                    Gdiplus::Pen edge(border, outline);
                    graphics.DrawRectangle(&edge, item.rcItem.left + outline / 2, item.rcItem.top + outline / 2,
                        width - outline, height - outline);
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

            if (historyLink && !hovered && !pressed)
            {
                const float x = width * 0.87f;
                const float y = height / 2;
                Gdiplus::Pen pen(border);
                graphics.DrawLine(&pen, width * 0.2f, height * 0.79f, width * 0.8f, height * 0.79f);
                graphics.DrawLine(&pen, x, y - height / 8, x + height / 8, y);
                graphics.DrawLine(&pen, x + height / 8, y, x, y + height / 8);
            }
            else
            {
                DrawRoundedRectangle(graphics, Gdiplus::RectF(item.rcItem.left + 1.0f, item.rcItem.top + 1.0f,
                    width - 2, height - 2), 0, fill, border);
            }

            if (hovered || pressed)
            {
                Gdiplus::Pen edge(border, outline);
                graphics.DrawRectangle(&edge, item.rcItem.left + outline / 2, item.rcItem.top + outline / 2,
                    width - outline, height - outline);
            }

            graphics.Flush(Gdiplus::FlushIntentionSync);

            //3. 按钮和正文使用同一种字体，同时保留键盘焦点和可访问名称。
            wchar_t label[128]{};
            GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
            if (item.CtlID == IDC_PREV_YEAR || item.CtlID == IDC_PREV_MONTH
                || item.CtlID == IDC_NEXT_MONTH || item.CtlID == IDC_NEXT_YEAR)
            {
                const bool previous = item.CtlID == IDC_PREV_YEAR || item.CtlID == IDC_PREV_MONTH;
                const bool year = item.CtlID == IDC_PREV_YEAR || item.CtlID == IDC_NEXT_YEAR;
                wcscpy_s(label, previous ? (year ? L"<<" : L"<") : (year ? L">>" : L">"));
            }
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
            const wchar_t* guidance = L"提前完成记 1 个番茄，并开始休息。";

            if (state == ReminderState::Alerting)
            {
                title = L"本轮已结束";
                guidance = L"点击闪烁的托盘图标开始休息。";
            }
            else if (state == ReminderState::Resting)
            {
                title = L"休息计时";
                guidance = L"休息好了，点击“开始计时”。";
            }
            else if (state == ReminderState::Paused)
            {
                title = L"已暂停";
                guidance = L"回来后点“继续”，接着本轮计时。";
            }

            //2. 文字变化时才重绘，避免半秒刷新造成面板闪烁。
            const auto updateText = [this](int control, const wchar_t* text)
            {
                wchar_t current[128]{};
                GetDlgItemTextW(dialog_, control, current, static_cast<int>(std::size(current)));
                if (std::wcscmp(current, text) != 0)
                {
                    SetDlgItemTextW(dialog_, control, text);
                    InvalidateRect(GetDlgItem(dialog_, control), nullptr, FALSE);
                }
            };

            const bool canPause = state == ReminderState::Running || state == ReminderState::Paused;
            for (int control : { IDC_PAUSE, IDC_FINISH_EARLY })
            {
                HWND button = GetDlgItem(dialog_, control);
                const bool visible = (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE) != 0;
                if (visible == canPause)
                {
                    continue;
                }

                if (!canPause && GetFocus() == button)
                {
                    SetFocus(GetDlgItem(dialog_, IDC_ACTION));
                }

                EnableWindow(button, canPause);
                ShowWindow(button, canPause ? SW_SHOWNA : SW_HIDE);
            }

            updateText(IDC_PAUSE, state == ReminderState::Paused ? L"继续" : L"暂停");
            updateText(IDC_ACTION, canPause ? L"重新计时" : L"开始计时");
            updateText(IDC_STATE, title);
            updateText(IDC_REMAINING, countdown_.TimerText(now).c_str());
            updateText(IDC_GUIDANCE, guidance);

            if (statusUntil_ != 0 && now >= statusUntil_)
            {
                updateText(IDC_SAVE_STATUS, L"");
                statusUntil_ = 0;
            }

            //3. 区分历史读取失败和保存失败，防止把读取失败显示为零条记录。
            if (!historyLoaded_)
            {
                updateText(IDC_STATS_TITLE, L"历史读取失败");
                updateText(IDC_TODAY_STATS, L"今日：历史暂不可用，可从备份恢复。");
                updateText(IDC_TOTAL_STATS, L"累计：历史暂不可用");
                updateText(IDC_TOTAL_REST, L"");
                return;
            }

            const DayStatistics today = statistics_.Day(Statistics::DateKey(WallMilliseconds()));
            const DayStatistics total = statistics_.Total();
            updateText(IDC_STATS_TITLE, historyError_.empty() ? L"今日手账" : L"历史未保存，请检查日志");
            updateText(IDC_TODAY_STATS, (L"今日：" + FormatStatistics(today)).c_str());
            updateText(IDC_TOTAL_STATS, (L"累计   " + std::to_wstring(total.pomodoros) + L" 个番茄").c_str());
            updateText(IDC_TOTAL_REST, (L"休息   " + FormatRestDuration(total)).c_str());
        }

        void RefreshTray(ULONGLONG now)
        {
            unsigned int seconds = countdown_.RemainingSeconds(now);
            std::wstring label = std::to_wstring((seconds + 59) / 60);
            const bool paused = countdown_.State() == ReminderState::Paused;
            std::wstring tooltip = paused ? L"已暂停：剩余 " : L"休息提醒：剩余 ";
            tooltip += std::to_wstring(seconds / 60)
                + L" 分 " + std::to_wstring(seconds % 60) + L" 秒；单击打开面板";
            Gdiplus::Color color(255, 31, 111, 190);

            if (countdown_.State() == ReminderState::Alerting)
            {
                label = (now / 500) % 2 == 0 ? L"tomato-clock" : L"blank";
                tooltip = L"本轮已结束，单击开始休息";
                color = Gdiplus::Color(255, 236, 67, 64);
            }
            else if (countdown_.State() == ReminderState::Resting)
            {
                label = L"tea-cup";
                tooltip = L"正在休息，单击打开面板";
                color = Gdiplus::Color(255, 82, 194, 127);
            }
            else if (paused)
            {
                color = Gdiplus::Color(255, 100, 100, 100);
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
        std::wstring historyPath_;
        Statistics statistics_;
        bool historyLoaded_ = false;
        std::wstring historyError_;
        ULONGLONG lastHistorySave_ = 0;
        HWND historyDialog_ = nullptr;
        CalendarMonth calendar_;
        int calendarDrawnDate_ = 0;
        int calendarDrawnToday_ = 0;
        std::array<std::uint64_t, 42> calendarDrawnCounts_{};
        std::array<bool, 42> calendarDrawnRest_{};
        std::string pendingImport_;
        bool historyMessageError_ = false;
        Gdiplus::PrivateFontCollection pixelFonts_;
        HANDLE pixelFontResource_ = nullptr;
        HFONT pixelInputFont_ = nullptr;
        bool pixelFontReady_ = false;
        HWND dialog_ = nullptr;
        HWND hoveredButton_ = nullptr;
        HWND shadow_ = nullptr;
        int shadowPadding_ = 0;
        bool statusError_ = false;
        ULONGLONG statusUntil_ = 0;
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
                app->DrawItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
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
            app->SaveBeforeExit();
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

    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_UPDOWN_CLASS | ICC_DATE_CLASSES };
    int result = 1;
    if (!InitCommonControlsEx(&controls))
    {
        WriteLog(L"Error", L"初始化设置控件失败。");
    }
    else
    {
        const HRESULT paintStatus = BufferedPaintInit();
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

        if (SUCCEEDED(paintStatus))
        {
            BufferedPaintUnInit();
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
