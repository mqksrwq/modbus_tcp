#include "Master.h"

#include <windows.h>
#include <array>
#include <future>
#include <stdexcept>

namespace
{
    constexpr int PollButton = 100;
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

    struct App
    {
        HWND ip{};
        HWND port{};
        HWND button{};
        HWND status{};
        std::array<HWND, std::size(Readings)> outputs{};
        std::future<PollResult> poll;
    };

    PollResult ReadSensors(const std::wstring& ip, uint16_t port)
    {
        PollResult result;
        try
        {
            Master master(ip, port);
            for (size_t i = 0; i < std::size(Readings); ++i)
            {
                const auto& reading = Readings[i];
                const auto words = master.ReadHoldingRegisters(reading.unitId, reading.address, 2);
                result.values[i] = (static_cast<uint32_t>(words[1]) << 16) | words[0];
            }
        }
        catch (const std::exception& error)
        {
            const std::string detail = error.what();
            result.error = L"Ошибка опроса: " + std::wstring(detail.begin(), detail.end());
        }
        return result;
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
        AddControl(window, L"STATIC", nullptr, SS_ETCHEDHORZ, 20, 84, 402, 2);

        for (size_t i = 0; i < std::size(Readings); ++i)
        {
            const int y = 103 + static_cast<int>(i) * 29;
            AddControl(window, L"STATIC", Readings[i].label, 0, 20, y, 248, 24);
            app.outputs[i] = AddControl(window, L"STATIC", L"—", SS_RIGHT, 275, y, 147, 24);
        }

        AddControl(window, L"STATIC", nullptr, SS_ETCHEDHORZ, 20, 254, 402, 2);
        app.status = AddControl(window, L"STATIC", L"Готов к опросу", 0, 20, 267, 402, 42);
        SetFocus(app.ip);
    }

    void StartPoll(HWND window, App& app)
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
            app.poll = std::async(std::launch::async, ReadSensors, std::wstring(ip), static_cast<uint16_t>(port));
        }
        catch (const std::exception&)
        {
            KillTimer(window, PollTimer);
            SetWindowTextW(app.status, L"Не удалось запустить опрос.");
            return;
        }
        EnableWindow(app.button, FALSE);
        EnableWindow(app.ip, FALSE);
        EnableWindow(app.port, FALSE);
        SetWindowTextW(app.status, L"Чтение регистров…");
        for (const auto output : app.outputs)
            SetWindowTextW(output, L"—");
    }

    void FinishPoll(HWND window, App& app)
    {
        if (!app.poll.valid() || app.poll.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        KillTimer(window, PollTimer);
        const auto result = app.poll.get();
        EnableWindow(app.button, TRUE);
        EnableWindow(app.ip, TRUE);
        EnableWindow(app.port, TRUE);
        if (!result.error.empty())
        {
            SetWindowTextW(app.status, result.error.c_str());
            return;
        }

        SetWindowTextW(app.outputs[0], std::to_wstring(result.values[0]).c_str());
        for (size_t i = 1; i < result.values.size(); ++i)
        {
            const auto value = static_cast<int32_t>(result.values[i]);
            SetWindowTextW(app.outputs[i], std::to_wstring(value).c_str());
        }
        SetWindowTextW(app.status, L"Получены все 5 ответов.");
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
                StartPoll(window, *app);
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
    RECT bounds{0, 0, 442, 313};
    AdjustWindowRect(&bounds, style, FALSE);

    App app;
    const HWND window = CreateWindowExW(0, WindowClass, L"Опрос датчиков — Modbus TCP", style,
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
