#include "offsets.h"
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <cstdio>

#pragma comment(lib, "winhttp.lib")

// Упрощённый поиск значения по ключу в JSON-строке
static uintptr_t FindJsonValue(const std::string& json, const std::string& key) {
    std::string pattern = "\"" + key + "\"";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return 0;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return 0;
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
    if (pos >= json.size()) return 0;
    return strtoull(json.c_str() + pos, nullptr, 0);
}

bool LoadOffsets(Offsets& off) {
    HINTERNET hSession = WinHttpOpen(L"CS2Cheat/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    HINTERNET hConnect = WinHttpConnect(hSession, L"raw.githubusercontent.com",
                                        INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET",
        L"/webaibtw/cs2-dumper/main/output/offsets.json",
        NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return false; }

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL)) {
        WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession);
        return false;
    }

    std::string json;
    DWORD size = 0;
    while (WinHttpQueryDataAvailable(hRequest, &size) && size > 0) {
        std::string chunk(size, '\0');
        DWORD read = 0;
        WinHttpReadData(hRequest, &chunk[0], size, &read);
        json.append(chunk.c_str(), read);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    // Парсим нужные оффсеты
    off.dwEntityList       = FindJsonValue(json, "dwEntityList");
    off.dwLocalPlayerPawn  = FindJsonValue(json, "dwLocalPlayerPawn");
    off.dwViewMatrix       = FindJsonValue(json, "dwViewMatrix");
    off.dwBuildNumber      = FindJsonValue(json, "dwBuildNumber");

    // Поля сущностей (из client_dll struct)
    off.m_iHealth          = FindJsonValue(json, "m_iHealth");
    off.m_iTeamNum         = FindJsonValue(json, "m_iTeamNum");
    off.m_vOldOrigin       = FindJsonValue(json, "m_vOldOrigin");
    off.m_hPlayerPawn      = FindJsonValue(json, "m_hPlayerPawn");

    printf("[Zebra] Offsets loaded: EntityList=0x%llX LocalPawn=0x%llX ViewMatrix=0x%llX\n",
           off.dwEntityList, off.dwLocalPlayerPawn, off.dwViewMatrix);
    return off.dwEntityList != 0;
}