#include "Master.h"

#include <windows.h>
#include <array>
#include <future>
#include <functional>
#include <memory>
#include <stdexcept>

namespace
{
    constexpr int PollButton = 100;
    constexpr int DemoButton = 101;
    constexpr size_t MasterCount = 3;
    constexpr int ValueColumnWidth = 136;
    constexpr int FirstValueColumn = 275;
    constexpr UINT_PTR PollTimer = 1;
    constexpr wchar_t WindowClass[] = L"ModbusTcpClient";

    constexpr struct Reading
    {
        const wchar_t* label;
        uint8_t unitId;
        uint16_t address;
    } Readings[]{
        {L"Время (сырое значение)", 1, 2},
        {L"Температура", 1, 0},
        {L"Давление масла", 2, 0},
        {L"Активная мощность", 3, 0},
        {L"Обороты двигателя", 4, 0},
    };

    using Values = std::array<uint32_t, std::size(Readings)>;

    struct PollResult
    {
        Values values{};
        std::wstring error;
    };

    using PollResults = std::array<PollResult, MasterCount>;

    struct App
    {
        HWND ip{};
        HWND port{};
        HWND button{};
        HWND demoButton{};
        HWND status{};
        std::array<std::array<HWND, std::size(Readings)>, MasterCount> outputs{};
        std::future<PollResults> poll;
        size_t activeMasters = 0;
    };

    std::wstring ErrorText(const std::exception& error)
    {
        const std::string detail = error.what();
        return std::wstring(detail.begin(), detail.end());
    }

    PollResult ReadSensors(Master& master)
    {
        PollResult result;
        for (size_t i = 0; i < std::size(Readings); ++i)
        {
            const auto& reading = Readings[i];
            try
            {
                const auto words = master.ReadHoldingRegisters(reading.unitId, reading.address, 2);
                result.values[i] = (static_cast<uint32_t>(words[1]) << 16) | words[0];
            }
            catch (const std::exception& error)
            {
                result.error = L"Unit ID " + std::to_wstring(reading.unitId) + L": " + ErrorText(error);
                break;
            }
        }
        return result;
    }

    PollResults PollMasters(const std::wstring& ip, uint16_t port, size_t count)
    {
        PollResults results;
        std::array<std::unique_ptr<Master>, MasterCount> connections;
        // Establish all TCP sessions before polling and keep them open until every master finishes.
        for (size_t i = 0; i < count; ++i)
        {
            try
            {
                connections[i] = std::make_unique<Master>(ip, port);
            }
            catch (const std::exception& error)
            {
                results[i].error = ErrorText(error);
            }
        }

        std::array<std::future<PollResult>, MasterCount> workers;
        for (size_t i = 0; i < count; ++i)
        {
            if (!connections[i])
                continue;
            try
            {
                workers[i] = std::async(std::launch::async, ReadSensors, std::ref(*connections[i]));
            }
            catch (const std::exception& error)
            {
                results[i].error = ErrorText(error);
            }
        }
        for (size_t i = 0; i < count; ++i)
        {
            if (workers[i].valid())
                results[i] = workers[i].get();
        }
        return results;
    }

    HWND AddControl(HWND window, const wchar_t* type, const wchar_t* label, DWORD style,
                    int x, int y, int width, int height, int id = 0, DWORD extendedStyle = 0)
    {
        HWND control = CreateWindowExW(extendedStyle, type, label, WS_CHILD | WS_VISIBLE | style,
            x, y, width, height, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return control;
    }

    void CreateControls(HWND window, App& app)
    {
        AddControl(window, L"STATIC", L"IPv4", 0, 20, 20, 140, 18);
        AddControl(window, L"STATIC", L"Порт", 0, 217, 20, 69, 18);
        app.ip = AddControl(window, L"EDIT", L"127.0.0.1", WS_TABSTOP | ES_AUTOHSCROLL,
            20, 42, 180, 25, 0, WS_EX_CLIENTEDGE);
        app.port = AddControl(window, L"EDIT", L"502", WS_TABSTOP | ES_NUMBER,
            217, 42, 72, 25, 0, WS_EX_CLIENTEDGE);
        SendMessageW(app.ip, EM_SETLIMITTEXT, 15, 0);
        SendMessageW(app.port, EM_SETLIMITTEXT, 5, 0);
        app.button = AddControl(window, L"BUTTON", L"Считать", WS_TABSTOP | BS_DEFPUSHBUTTON,
            306, 42, 116, 25, PollButton);
        app.demoButton = AddControl(window, L"BUTTON", L"Демо: 3 мастера", WS_TABSTOP,
            438, 42, 165, 25, DemoButton);
        AddControl(window, L"STATIC", nullptr, SS_ETCHEDHORZ, 20, 84, 663, 2);

        for (size_t i = 0; i < MasterCount; ++i)
        {
            const int x = FirstValueColumn + static_cast<int>(i) * ValueColumnWidth;
            const auto title = L"Мастер " + std::to_wstring(i + 1);
            AddControl(window, L"STATIC", title.c_str(), SS_CENTER, x, 103, ValueColumnWidth, 22);
            for (size_t row = 0; row < std::size(Readings); ++row)
            {
                const int y = 132 + static_cast<int>(row) * 29;
                app.outputs[i][row] = AddControl(window, L"STATIC", L"—", SS_CENTER, x, y, ValueColumnWidth, 24);
            }
        }
        for (size_t row = 0; row < std::size(Readings); ++row)
        {
            const auto& reading = Readings[row];
            const auto label = reading.label + (L"  ·  ID " + std::to_wstring(reading.unitId));
            const int y = 132 + static_cast<int>(row) * 29;
            AddControl(window, L"STATIC", label.c_str(), 0, 20, y, 248, 24);
        }

        AddControl(window, L"STATIC", nullptr, SS_ETCHEDHORZ, 20, 283, 663, 2);
        app.status = AddControl(window, L"STATIC", L"Готов к опросу", SS_NOPREFIX, 20, 296, 663, 73);
        SetFocus(app.ip);
    }

    void StartPoll(HWND window, App& app, size_t masterCount)
    {
        if (app.poll.valid())
            return;
        wchar_t ip[16]{};
        wchar_t portText[6]{};
        GetWindowTextW(app.ip, ip, static_cast<int>(std::size(ip)));
        GetWindowTextW(app.port, portText, static_cast<int>(std::size(portText)));
        const std::wstring portString = portText;
        const unsigned long port = portString.empty() || portString.find_first_not_of(L"0123456789") != std::wstring::npos
            ? 0 : std::stoul(portString);
        if (port == 0 || port > 65535)
        {
            SetWindowTextW(app.status, L"Укажите порт от 1 до 65535.");
            return;
        }
        if (SetTimer(window, PollTimer, 50, nullptr) == 0)
        {
            SetWindowTextW(app.status, L"Не удалось запустить таймер опроса.");
            return;
        }
        try
        {
            app.poll = std::async(std::launch::async, PollMasters, std::wstring(ip),
                static_cast<uint16_t>(port), masterCount);
        }
        catch (const std::exception&)
        {
            KillTimer(window, PollTimer);
            SetWindowTextW(app.status, L"Не удалось запустить опрос.");
            return;
        }
        app.activeMasters = masterCount;
        EnableWindow(app.button, FALSE);
        EnableWindow(app.demoButton, FALSE);
        EnableWindow(app.ip, FALSE);
        EnableWindow(app.port, FALSE);
        SetWindowTextW(app.status, L"Чтение регистров…");
        for (const auto& column : app.outputs)
            for (const auto output : column)
                SetWindowTextW(output, L"—");
    }

    void FinishPoll(HWND window, App& app)
    {
        if (!app.poll.valid() || app.poll.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        KillTimer(window, PollTimer);
        EnableWindow(app.button, TRUE);
        EnableWindow(app.demoButton, TRUE);
        EnableWindow(app.ip, TRUE);
        EnableWindow(app.port, TRUE);

        PollResults results;
        try
        {
            results = app.poll.get();
        }
        catch (const std::exception& error)
        {
            const auto message = L"Ошибка опроса: " + ErrorText(error);
            SetWindowTextW(app.status, message.c_str());
            return;
        }

        std::wstring status;
        for (size_t i = 0; i < app.activeMasters; ++i)
        {
            const auto& result = results[i];
            if (i != 0)
                status += L"\r\n";
            status += L"Мастер " + std::to_wstring(i + 1) + L": ";
            if (!result.error.empty())
            {
                status += result.error;
                continue;
            }

            SetWindowTextW(app.outputs[i][0], std::to_wstring(result.values[0]).c_str());
            for (size_t row = 1; row < result.values.size(); ++row)
            {
                const auto value = static_cast<int32_t>(result.values[row]);
                SetWindowTextW(app.outputs[i][row], std::to_wstring(value).c_str());
            }
            status += L"5 ответов от 4 устройств";
        }
        SetWindowTextW(app.status, status.c_str());
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        switch (message)
        {
        case WM_CREATE:
            app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            CreateControls(window, *app);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == PollButton && HIWORD(wParam) == BN_CLICKED)
                StartPoll(window, *app, 1);
            if (LOWORD(wParam) == DemoButton && HIWORD(wParam) == BN_CLICKED)
                StartPoll(window, *app, MasterCount);
            return 0;
        case WM_TIMER:
            if (wParam == PollTimer)
                FinishPoll(window, *app);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    WNDCLASSW definition{};
    definition.lpfnWndProc = WindowProc;
    definition.hInstance = instance;
    definition.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    definition.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    definition.lpszClassName = WindowClass;
    if (!RegisterClassW(&definition))
        return 1;

    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds{0, 0, 703, 379};
    AdjustWindowRect(&bounds, style, FALSE);

    App app;
    const HWND window = CreateWindowExW(0, WindowClass, L"Панель телеметрии — Modbus TCP", style,
        CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, instance, &app);
    if (!window)
        return 1;
    ShowWindow(window, show);
    UpdateWindow(window);

    MSG message{};
    int result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
    {
        if (!IsDialogMessageW(window, &message))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
