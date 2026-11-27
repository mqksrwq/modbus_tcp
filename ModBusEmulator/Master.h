#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>

#include <cstdint>
#include <string>
#include <vector>

class Master
{
public:
    Master(const std::wstring& ipAddress, uint16_t port);
    ~Master();

    Master(const Master&) = delete;
    Master& operator=(const Master&) = delete;

    std::vector<uint16_t> ReadHoldingRegisters(uint8_t unitId, uint16_t startAddress, uint16_t quantity);

private:
    SOCKET socket_ = INVALID_SOCKET;
    uint16_t transactionId_ = 0;
};
