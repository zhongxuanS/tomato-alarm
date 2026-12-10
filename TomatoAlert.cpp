#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objidl.h>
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

            //2. 到时用眨眼和轻跳提醒，数字和暂停图标保持原来的画法。
            if (label == L"tomato" || label == L"tomato-blink")
            {
                const bool blink = label == L"tomato-blink";
                const float offset = blink ? 0.0f : 2.0f;
                Gdiplus::SolidBrush body(color);
                Gdiplus::SolidBrush leaf(Gdiplus::Color(255, 44, 150, 82));
                Gdiplus::SolidBrush eye(Gdiplus::Color(255, 68, 36, 29));
                Gdiplus::SolidBrush shine(Gdiplus::Color(255, 255, 154, 119));
                graphics.FillEllipse(&body, 3.0f, 8.0f + offset, 26.0f, 21.0f);
                graphics.FillEllipse(&shine, 6.0f, 12.0f + offset, 5.0f, 2.0f);
                Gdiplus::PointF leaves[] =
                {
                    {16.0f, 2.0f + offset}, {18.0f, 8.0f + offset}, {25.0f, 6.0f + offset},
                    {21.0f, 11.0f + offset}, {16.0f, 9.0f + offset}, {11.0f, 12.0f + offset},
                    {7.0f, 7.0f + offset}, {14.0f, 8.0f + offset}
                };
                graphics.FillPolygon(&leaf, leaves, static_cast<int>(std::size(leaves)));

                if (blink)
                {
                    Gdiplus::Pen eyelid(Gdiplus::Color(255, 68, 36, 29), 2.0f);
                    eyelid.SetStartCap(Gdiplus::LineCapRound);
                    eyelid.SetEndCap(Gdiplus::LineCapRound);
                    graphics.DrawLine(&eyelid, 9.0f, 18.0f + offset, 12.0f, 18.0f + offset);
                    graphics.DrawLine(&eyelid, 20.0f, 18.0f + offset, 23.0f, 18.0f + offset);
                }
                else
                {
                    graphics.FillEllipse(&eye, 9.0f, 16.0f + offset, 3.0f, 4.0f);
                    graphics.FillEllipse(&eye, 20.0f, 16.0f + offset, 3.0f, 4.0f);
                }

                Gdiplus::Pen smile(Gdiplus::Color(255, 255, 246, 227), 2.0f);
                smile.SetStartCap(Gdiplus::LineCapRound);
                smile.SetEndCap(Gdiplus::LineCapRound);
                graphics.DrawArc(&smile, 12.0f, 20.0f + offset, 8.0f, 5.0f, 0.0f, 180.0f);
            }
            else
            {
                Gdiplus::SolidBrush background(color);
                Gdiplus::SolidBrush foreground(Gdiplus::Color(255, 255, 255, 255));
                graphics.FillEllipse(&background, 0.5f, 0.5f, 31.0f, 31.0f);

                if (label == L"pause")
                {
                    graphics.FillRectangle(&foreground, 10, 9, 4, 14);
                    graphics.FillRectangle(&foreground, 18, 9, 4, 14);
                }
                else
                {
                    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
                    Gdiplus::Font font(L"Segoe UI", label.size() > 2 ? 15.0f : 22.0f,
                        Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                    Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
                    format.SetAlignment(Gdiplus::StringAlignmentCenter);
                    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                    Gdiplus::RectF bounds(0, 0, 32, 32);
                    Gdiplus::Status status = graphics.DrawString(label.c_str(), -1,
                        &font, bounds, &format, &foreground);

                    if (status != Gdiplus::Ok)
                    {
                        WriteLog(L"Error", L"绘制托盘数字失败，GDI+ 状态码。", status);
                        return nullptr;
                    }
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
        }

        bool Initialize()
        {
            //1. 图标注册失败时保留定时重试，兼容桌面尚未准备好的情况。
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
                WriteLog(L"Info", L"本轮到时，使用托盘小番茄动画提醒。");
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

        void ShowExitMenu(POINT point)
        {
            //1. 右键只保留退出，打开面板仍使用单击。
            HMENU menu = CreatePopupMenu();
            if (menu == nullptr || !AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出"))
            {
                DWORD error = GetLastError();
                if (menu != nullptr)
                {
                    DestroyMenu(menu);
                }

                WriteLog(L"Error", L"创建托盘退出菜单失败。", error);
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
                    WriteLog(L"Error", L"获取鼠标位置失败，取消显示托盘菜单。", error);
                    return;
                }
            }

            SetForegroundWindow(window);
            UINT command = TrackPopupMenuEx(menu,
                TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL,
                point.x, point.y, window, exclusion);
            DestroyMenu(menu);
            PostMessageW(window, WM_NULL, 0, 0);
            if (command == IDM_EXIT)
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
        static LRESULT CALLBACK ButtonProcedure(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
            UINT_PTR subclass, DWORD_PTR)
        {
            //1. 切换默认按钮时保留自绘样式，避免系统再画一层原生外框。
            if (message == BM_SETSTYLE)
            {
                wParam = (wParam & ~static_cast<WPARAM>(BS_TYPEMASK)) | BS_OWNERDRAW;
            }
            else if (message == WM_NCDESTROY)
            {
                RemoveWindowSubclass(button, ButtonProcedure, subclass);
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
                    if (!SetWindowSubclass(button, ButtonProcedure, 1, 0))
                    {
                        WriteLog(L"Warning", L"保留按钮自绘样式失败，控件=" + std::to_wstring(control));
                    }

                    SendMessageW(button, BM_SETSTYLE, BS_OWNERDRAW, TRUE);
                }

                //1. 数字按实际字体高度居中，输入区域与外框分别留出边距。
                HWND input = GetDlgItem(dialog, IDC_MINUTES);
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
                RECT corner{ 0, 0, 12, 12 };
                MapDialogRect(dialog, &corner);
                HRGN region = CreateRoundRectRgn(0, 0, bounds.right - bounds.left + 1,
                    bounds.bottom - bounds.top + 1, corner.right, corner.bottom);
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

            if (app != nullptr && message == WM_SHOWWINDOW && !wParam && app->shadow_ != nullptr)
            {
                ShowWindow(app->shadow_, SW_HIDE);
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
                        status = L"已保存：从现在起重新计时 " + std::to_wstring(minutes) + L" 分钟。";
                        WriteLog(L"Info", L"已保存间隔，立即重新计时，分钟=" + std::to_wstring(minutes));
                    }
                    else
                    {
                        app->countdown_.SetIntervalMinutes(minutes);
                        status = L"已保存：下一轮使用 " + std::to_wstring(minutes) + L" 分钟，当前状态不变。";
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

            //1. 用分隔线区分计时和设置，只为输入框绘制边框。
            RECT divider{ 12, 74, 172, 74 };
            RECT input{ 80, 81, 110, 96 };
            MapDialogRect(dialog_, &divider);
            MapDialogRect(dialog_, &input);
            Gdiplus::Pen line(Gdiplus::Color(255, 233, 237, 231), 1.0f);
            graphics.DrawLine(&line, divider.left, divider.top, divider.right, divider.bottom);
            DrawRoundedRectangle(graphics, Gdiplus::RectF(static_cast<float>(input.left),
                static_cast<float>(input.top), static_cast<float>(input.right - input.left),
                static_cast<float>(input.bottom - input.top)), (input.bottom - input.top) / 6.0f,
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

            return size;
        }

        void DrawPanelText(const DRAWITEMSTRUCT& item)
        {
            //1. 正文统一绘制，避免系统主题改变字体和文字颜色。
            const bool timer = item.CtlID == IDC_REMAINING;
            const bool heading = item.CtlID == IDC_TITLE || item.CtlID == IDC_SECTION;
            float size = PanelTextSize();
            if (timer)
            {
                size *= countdown_.State() == ReminderState::Resting ? 1.8f : 3.4f;
            }
            else if (heading)
            {
                size *= 1.15f;
            }

            if (item.CtlID == IDC_FOOTER)
            {
                size *= 0.85f;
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
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
            Gdiplus::Font font(timer && countdown_.State() != ReminderState::Resting
                ? L"Segoe UI" : L"Microsoft YaHei UI", size,
                heading ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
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
                fill = pressed ? Gdiplus::Color(255, 196, 57, 40) : Gdiplus::Color(255, 207, 69, 49);
                textColor = RGB(255, 255, 255);
            }
            else if (secondary)
            {
                fill = pressed ? Gdiplus::Color(255, 235, 239, 232) : Gdiplus::Color(255, 251, 252, 250);
                textColor = RGB(53, 69, 59);
            }
            else if (pressed)
            {
                fill = Gdiplus::Color(255, 230, 234, 226);
            }

            Gdiplus::Graphics graphics(item.hDC);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::SolidBrush background(backdrop);
            graphics.FillRectangle(&background, item.rcItem.left, item.rcItem.top,
                item.rcItem.right - item.rcItem.left, item.rcItem.bottom - item.rcItem.top);
            const float width = static_cast<float>(item.rcItem.right - item.rcItem.left);
            const float height = static_cast<float>(item.rcItem.bottom - item.rcItem.top);

            //2. 关闭和最小化按钮直接画线条，不额外绘制外框。
            if (item.CtlID == IDCANCEL || item.CtlID == IDC_MINIMIZE)
            {
                if (pressed)
                {
                    DrawRoundedRectangle(graphics, Gdiplus::RectF(item.rcItem.left + 1.0f,
                        item.rcItem.top + 1.0f, width - 2, height - 2), height / 5, fill, border);
                }

                const float centerX = item.rcItem.left + width / 2;
                const float centerY = item.rcItem.top + height / 2;
                const float radius = height * 0.18f;
                Gdiplus::Pen pen(Gdiplus::Color(255, 105, 115, 112), height / 24);
                pen.SetStartCap(Gdiplus::LineCapRound);
                pen.SetEndCap(Gdiplus::LineCapRound);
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
                width - 2, height - 2), height / 5, fill, border);

            graphics.Flush(Gdiplus::FlushIntentionSync);

            //3. 按钮和正文使用同一种字体，同时保留键盘焦点和可访问名称。
            wchar_t label[128]{};
            GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
            Gdiplus::Font font(L"Microsoft YaHei UI", PanelTextSize(), Gdiplus::FontStyleRegular,
                Gdiplus::UnitPixel);
            Gdiplus::SolidBrush foreground(Gdiplus::Color(255, GetRValue(textColor),
                GetGValue(textColor), GetBValue(textColor)));
            Gdiplus::StringFormat format;
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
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
            const unsigned int seconds = countdown_.RemainingSeconds(now);
            wchar_t remaining[32]{};
            swprintf_s(remaining, L"%02u:%02u", seconds / 60, seconds % 60);

            if (state == ReminderState::Alerting)
            {
                title = L"该休息了";
                guidance = L"点击“开始休息”停止提醒。";
                action = L"开始休息";
            }
            else if (state == ReminderState::Resting)
            {
                title = L"正在休息";
                guidance = L"休息好了，再开始下一轮。";
                action = L"开始下一轮";
                wcscpy_s(remaining, L"休息中");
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
                label = (now / 500) % 4 == 0 ? L"tomato-blink" : L"tomato";
                tooltip = L"小番茄提醒你：该休息啦！单击打开面板";
                color = Gdiplus::Color(255, 232, 74, 55);
            }
            else if (countdown_.State() == ReminderState::Resting)
            {
                label = L"pause";
                tooltip = L"正在休息，单击打开面板，开始下一轮（" + std::to_wstring(countdown_.IntervalMinutes()) + L" 分钟）";
                color = Gdiplus::Color(255, 78, 88, 105);
            }

            const int size = (std::max)(32, GetSystemMetrics(SM_CXSMICON));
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
        HWND dialog_ = nullptr;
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
                app->ShowExitMenu(point);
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
