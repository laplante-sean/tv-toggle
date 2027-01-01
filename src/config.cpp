#include "config.h"

#include <wincrypt.h>

#include <cstring>
#include <cwchar>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

std::wstring IniPath() { return ProgramFolder() + L"\\TvToggle.ini"; }

std::wstring Read(const wchar_t* section, const wchar_t* name) {
    std::wstring value(4096, 0);
    value.resize(GetPrivateProfileStringW(section, name, L"", value.data(), (DWORD)value.size(), IniPath().c_str()));
    return value;
}

std::wstring ToHex(const void* data, size_t size) {
    static const wchar_t digits[] = L"0123456789abcdef";
    std::wstring out;
    for (size_t i = 0; i < size; ++i) {
        BYTE b = ((const BYTE*)data)[i];
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

std::vector<BYTE> FromHex(const std::wstring& text) {
    auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1; };
    std::vector<BYTE> out;
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        int a = digit(text[i]), b = digit(text[i + 1]);
        if (a < 0 || b < 0) return {};
        out.push_back((BYTE)(a << 4 | b));
    }
    return out;
}

std::wstring Encrypt(const std::wstring& text) {
    if (text.empty()) return {};
    DATA_BLOB in{(DWORD)(text.size() * sizeof(wchar_t)), (BYTE*)text.data()}, out{};
    if (!CryptProtectData(&in, L"TV Toggle", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::wstring hex = ToHex(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return hex;
}

std::wstring Decrypt(const std::wstring& hex) {
    auto bytes = FromHex(hex);
    if (bytes.empty()) return {};
    DATA_BLOB in{(DWORD)bytes.size(), bytes.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::wstring text((wchar_t*)out.pbData, out.cbData / sizeof(wchar_t));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return text;
}

}  // namespace

std::wstring ProgramFolder() {
    std::wstring path(1024, 0);
    path.resize(GetModuleFileNameW((HMODULE)&__ImageBase, path.data(), (DWORD)path.size()));
    return path.substr(0, path.find_last_of(L'\\'));
}

MonitorId LoadTvId() { return {Read(L"Displays", L"Tv"), Read(L"Displays", L"TvName")}; }

Config LoadConfig() {
    Config c;
    c.tv = LoadTvId();
    c.main = {Read(L"Displays", L"Main"), Read(L"Displays", L"MainName")};
    auto mode = FromHex(Read(L"Displays", L"TvMode"));
    TvMode m;
    if (mode.size() == sizeof(m)) {
        memcpy(&m, mode.data(), sizeof(m));
        if (m.version == TvMode{}.version) c.tvMode = m;
    }
    c.address = Read(L"Tv", L"Address");
    c.key = Decrypt(Read(L"Tv", L"Key"));
    c.mac = Read(L"Tv", L"Mac");
    c.hdmiPort = _wtoi(Read(L"Tv", L"HdmiPort").c_str());
    if (c.hdmiPort < 0 || c.hdmiPort > 4) c.hdmiPort = 0;
    c.turnOffTv = Read(L"Tv", L"TurnOffWhenLeaving") == L"1";
    c.backWhenOff = Read(L"Tv", L"SwitchBackWhenOff") != L"0";
    std::wstring button = Read(L"Controller", L"Button");
    if (!button.empty()) c.controllerButton = wcstoul(button.c_str(), nullptr, 16);
    return c;
}

bool SaveConfig(const Config& c) {
    std::wstring path = IniPath();
    // Windows keeps an .ini in Unicode only if it already starts with a byte-order mark.
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        const wchar_t start[] = L"\xFEFF; TV Toggle settings. Change them by running TvToggle.exe.\r\n";
        DWORD written;
        WriteFile(f, start, sizeof(start) - sizeof(wchar_t), &written, nullptr);
        CloseHandle(f);
    }
    bool ok = true;
    auto write = [&](const wchar_t* section, const wchar_t* name, const std::wstring& value) {
        ok &= WritePrivateProfileStringW(section, name, value.c_str(), path.c_str()) != 0;
    };
    write(L"Displays", L"Tv", c.tv.path);
    write(L"Displays", L"TvName", c.tv.name);
    write(L"Displays", L"Main", c.main.path);
    write(L"Displays", L"MainName", c.main.name);
    write(L"Displays", L"TvMode", c.tvMode ? ToHex(&*c.tvMode, sizeof(TvMode)) : L"");
    write(L"Tv", L"Address", c.address);
    write(L"Tv", L"Key", Encrypt(c.key));
    write(L"Tv", L"Mac", c.mac);
    write(L"Tv", L"HdmiPort", std::to_wstring(c.hdmiPort));
    write(L"Tv", L"TurnOffWhenLeaving", c.turnOffTv ? L"1" : L"0");
    write(L"Tv", L"SwitchBackWhenOff", c.backWhenOff ? L"1" : L"0");
    wchar_t button[9];
    swprintf_s(button, L"%08x", c.controllerButton);
    write(L"Controller", L"Button", button);
    return ok;
}
