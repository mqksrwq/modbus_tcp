#include "Master.h"

#include <ws2tcpip.h>
#include <chrono>
#include <stdexcept>

namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr auto Timeout = std::chrono::seconds(3);
    constexpr uint8_t ReadHolding = 0x03;

    class WinsockError : public std::runtime_error
    {
    public:
        WinsockError(const char* operation, int code)
            : std::runtime_error(std::string(operation) + " (Winsock " + std::to_string(code) + ")") {}
    };

    void WaitForSocket(SOCKET socket, bool reading, Clock::time_point deadline)
    {
        const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now());
        if (remaining.count() <= 0)
            throw WinsockError("Timeout", WSAETIMEDOUT);

        timeval timeout{
            static_cast<long>(remaining.count() / 1000000),
            static_cast<long>(remaining.count() % 1000000)
        };
        fd_set ready;
        fd_set errors;
        FD_ZERO(&ready);
        FD_ZERO(&errors);
        FD_SET(socket, &ready);
        FD_SET(socket, &errors);
        const int result = select(0, reading ? &ready : nullptr, reading ? nullptr : &ready, &errors, &timeout);
        if (result == SOCKET_ERROR)
            throw WinsockError("select", WSAGetLastError());
        if (result == 0)
            throw WinsockError("Timeout", WSAETIMEDOUT);
    }

    void SendAll(SOCKET socket, const uint8_t* bytes, int count, Clock::time_point deadline)
    {
        while (count > 0)
        {
            WaitForSocket(socket, false, deadline);
            const int sent = send(socket, reinterpret_cast<const char*>(bytes), count, 0);
            if (sent == SOCKET_ERROR)
            {
                const int error = WSAGetLastError();
                if (error == WSAEWOULDBLOCK)
                    continue;
                throw WinsockError("send", error);
            }
            if (sent == 0)
                throw std::runtime_error("Connection closed during send");
            bytes += sent;
            count -= sent;
        }
    }

    void ReceiveAll(SOCKET socket, uint8_t* bytes, int count, Clock::time_point deadline)
    {
        while (count > 0)
        {
            WaitForSocket(socket, true, deadline);
            const int received = recv(socket, reinterpret_cast<char*>(bytes), count, 0);
            if (received == SOCKET_ERROR)
            {
                const int error = WSAGetLastError();
                if (error == WSAEWOULDBLOCK)
                    continue;
                throw WinsockError("recv", error);
            }
            if (received == 0)
                throw std::runtime_error("Server closed the connection");
            bytes += received;
            count -= received;
        }
    }

    uint16_t ReadWord(const uint8_t* bytes)
    {
        return static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
    }
}

Master::Master(const std::wstring& ipAddress, uint16_t port)
{
    WSADATA data{};
    const int startupError = WSAStartup(MAKEWORD(2, 2), &data);
    if (startupError != 0)
        throw WinsockError("WSAStartup", startupError);

    try
    {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        if (InetPtonW(AF_INET, ipAddress.c_str(), &address.sin_addr) != 1)
            throw std::invalid_argument("Invalid IPv4 address");

        socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket_ == INVALID_SOCKET)
            throw WinsockError("socket", WSAGetLastError());

        u_long nonBlocking = 1;
        if (ioctlsocket(socket_, FIONBIO, &nonBlocking) == SOCKET_ERROR)
            throw WinsockError("ioctlsocket", WSAGetLastError());

        if (connect(socket_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
        {
            const int error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK)
                throw WinsockError("connect", error);

            WaitForSocket(socket_, false, Clock::now() + Timeout);
            int connectionError = 0;
            int length = sizeof(connectionError);
            if (getsockopt(socket_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&connectionError), &length) == SOCKET_ERROR)
                throw WinsockError("getsockopt", WSAGetLastError());
            if (connectionError != 0)
                throw WinsockError("connect", connectionError);
        }
    }
    catch (...)
    {
        if (socket_ != INVALID_SOCKET)
            closesocket(socket_);
        WSACleanup();
        throw;
    }
}

Master::~Master()
{
    closesocket(socket_);
    WSACleanup();
}

std::vector<uint16_t> Master::ReadHoldingRegisters(uint8_t unitId, uint16_t startAddress, uint16_t quantity)
{
    if (quantity == 0 || quantity > 125 || static_cast<unsigned>(startAddress) + quantity > 65536)
        throw std::invalid_argument("Invalid register range");

    const uint16_t transaction = ++transactionId_;
    const uint8_t request[]{
        static_cast<uint8_t>(transaction >> 8), static_cast<uint8_t>(transaction),
        0, 0, 0, 6, unitId, ReadHolding,
        static_cast<uint8_t>(startAddress >> 8), static_cast<uint8_t>(startAddress),
        static_cast<uint8_t>(quantity >> 8), static_cast<uint8_t>(quantity)
    };

    const auto deadline = Clock::now() + Timeout;
    SendAll(socket_, request, sizeof(request), deadline);

    uint8_t header[7]{};
    ReceiveAll(socket_, header, sizeof(header), deadline);
    const uint16_t length = ReadWord(header + 4);
    if (ReadWord(header) != transaction || ReadWord(header + 2) != 0 || header[6] != unitId ||
        length < 3 || length > 254)
    {
        throw std::runtime_error("Invalid MBAP response header");
    }

    std::vector<uint8_t> response(length - 1);
    ReceiveAll(socket_, response.data(), length - 1, deadline);
    if (response[0] == (ReadHolding | 0x80) && response.size() == 2)
        throw std::runtime_error("Modbus exception " + std::to_string(response[1]));

    const unsigned byteCount = quantity * 2;
    if (response[0] != ReadHolding || response.size() != byteCount + 2 || response[1] != byteCount)
        throw std::runtime_error("Invalid response to function 03");

    std::vector<uint16_t> registers;
    registers.reserve(quantity);
    for (unsigned offset = 2; offset < response.size(); offset += 2)
        registers.push_back(ReadWord(response.data() + offset));
    return registers;
}
