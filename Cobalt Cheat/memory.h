#pragma once
#include <windows.h>
#include <cstdint>

class Memory {
public:
    HANDLE hProcess = nullptr;
    uintptr_t clientBase = 0;

    bool Attach(const wchar_t* processName);
    void Detach();

    template<typename T>
    T Read(uintptr_t addr) {
        T val{};
        if (addr && hProcess) {
            ReadProcessMemory(hProcess, (LPCVOID)addr, &val, sizeof(T), nullptr);
        }
        return val;
    }

    uintptr_t GetModuleBase(const wchar_t* moduleName);
};