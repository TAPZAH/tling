#include "offline_translator/excel_addin_registry.hpp"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace offline_translator {
namespace {

#ifdef _WIN32
constexpr wchar_t kExcelOptionsKey[] =
    L"Software\\Microsoft\\Office\\16.0\\Excel\\Options";
constexpr wchar_t kXllFileName[] = L"TLingExcel.xll";

std::wstring lower_wide(std::wstring text) {
    std::transform(
        text.begin(),
        text.end(),
        text.begin(),
        [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
    return text;
}

bool is_open_value_name(const std::wstring& name) {
    const std::wstring lower = lower_wide(name);
    if (lower == L"open") {
        return true;
    }
    if (lower.rfind(L"open", 0) != 0 || lower.size() <= 4) {
        return false;
    }
    for (std::size_t index = 4; index < lower.size(); ++index) {
        if (lower[index] < L'0' || lower[index] > L'9') {
            return false;
        }
    }
    return true;
}

struct OpenValue {
    std::wstring name;
    std::wstring data;
};

std::vector<OpenValue> read_open_values(HKEY key) {
    std::vector<OpenValue> result;
    std::wstring buffer(32768, L'\0');
    for (DWORD index = 0;; ++index) {
        DWORD name_size = 256;
        std::wstring name(name_size, L'\0');
        DWORD type = 0;
        DWORD data_size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
        const LONG status = RegEnumValueW(
            key,
            index,
            name.data(),
            &name_size,
            nullptr,
            &type,
            reinterpret_cast<LPBYTE>(buffer.data()),
            &data_size);
        if (status == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (status != ERROR_SUCCESS) {
            continue;
        }
        if (type != REG_SZ && type != REG_EXPAND_SZ) {
            continue;
        }
        name.resize(name_size);
        if (!is_open_value_name(name)) {
            continue;
        }
        const std::size_t chars =
            data_size / sizeof(wchar_t);
        std::wstring data(buffer.data(), chars);
        while (!data.empty() && data.back() == L'\0') {
            data.pop_back();
        }
        result.push_back({std::move(name), std::move(data)});
    }
    return result;
}

std::wstring addin_value(const std::filesystem::path& xll_path) {
    return L"/R \"" + xll_path.wstring() + L"\"";
}

bool value_points_to_tling(const std::wstring& data) {
    return lower_wide(data).find(lower_wide(kXllFileName)) !=
        std::wstring::npos;
}
#endif

}  // namespace

bool register_excel_addin(
    const std::filesystem::path& xll_path,
    std::wstring* error) {
#ifdef _WIN32
    if (xll_path.empty()) {
        if (error) {
            *error = L"Не указан путь к TLingExcel.xll";
        }
        return false;
    }
    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kExcelOptionsKey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_QUERY_VALUE | KEY_SET_VALUE,
        nullptr,
        &key,
        nullptr);
    if (opened != ERROR_SUCCESS) {
        if (error) {
            *error = L"Не удалось открыть параметры Excel в реестре";
        }
        return false;
    }
    const std::wstring desired = addin_value(xll_path);
    std::vector<OpenValue> values = read_open_values(key);
    std::vector<std::wstring> tling_names;
    for (const auto& value : values) {
        if (value_points_to_tling(value.data)) {
            tling_names.push_back(value.name);
        }
    }
    const std::wstring data = desired;
    const DWORD bytes =
        static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    if (!tling_names.empty()) {
        for (std::size_t index = 1; index < tling_names.size(); ++index) {
            RegDeleteValueW(key, tling_names[index].c_str());
        }
        const LONG status = RegSetValueExW(
            key,
            tling_names.front().c_str(),
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(data.c_str()),
            bytes);
        RegCloseKey(key);
        if (status != ERROR_SUCCESS) {
            if (error) {
                *error = L"Не удалось обновить параметр Excel";
            }
            return false;
        }
        return true;
    }
    bool used[1000]{};
    bool open_used = false;
    for (const auto& value : values) {
        const std::wstring lower = lower_wide(value.name);
        if (lower == L"open") {
            open_used = true;
            continue;
        }
        const std::wstring suffix = lower.substr(4);
        if (!suffix.empty() && suffix.size() <= 3) {
            const long number = std::wcstol(suffix.c_str(), nullptr, 10);
            if (number >= 1 && number < 1000) {
                used[number] = true;
            }
        }
    }
    std::wstring target_name;
    if (!open_used) {
        target_name = L"OPEN";
    } else {
        for (int number = 1; number < 1000; ++number) {
            if (!used[number]) {
                target_name = L"OPEN" + std::to_wstring(number);
                break;
            }
        }
    }
    if (target_name.empty()) {
        RegCloseKey(key);
        if (error) {
            *error = L"Слишком много дополнений Excel в реестре";
        }
        return false;
    }
    const LONG status = RegSetValueExW(
        key,
        target_name.c_str(),
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(data.c_str()),
        bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        if (error) {
            *error = L"Не удалось записать параметр Excel";
        }
        return false;
    }
    return true;
#else
    (void)xll_path;
    if (error) {
        *error = L"Регистрация Excel поддерживается только в Windows";
    }
    return false;
#endif
}

bool unregister_excel_addin(const std::filesystem::path& xll_path) {
#ifdef _WIN32
    (void)xll_path;
    HKEY key = nullptr;
    const LONG opened = RegOpenKeyExW(
        HKEY_CURRENT_USER,
        kExcelOptionsKey,
        0,
        KEY_QUERY_VALUE | KEY_SET_VALUE,
        &key);
    if (opened != ERROR_SUCCESS) {
        return true;
    }
    const std::vector<OpenValue> values = read_open_values(key);
    for (const auto& value : values) {
        if (value_points_to_tling(value.data)) {
            RegDeleteValueW(key, value.name.c_str());
        }
    }
    RegCloseKey(key);
    return true;
#else
    (void)xll_path;
    return true;
#endif
}

}  // namespace offline_translator
