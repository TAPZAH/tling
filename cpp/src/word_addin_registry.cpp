#include "offline_translator/word_addin_registry.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace offline_translator {
namespace {

#ifdef _WIN32
constexpr wchar_t kWordClsid[] =
    L"{7E2B4C1A-5D3F-4A8E-9B61-2F0C8D7A6E45}";
constexpr wchar_t kWordProgId[] = L"TLingWord.Addin";
constexpr wchar_t kClsidKey[] =
    L"Software\\Classes\\CLSID\\{7E2B4C1A-5D3F-4A8E-9B61-2F0C8D7A6E45}";
constexpr wchar_t kInprocKey[] =
    L"Software\\Classes\\CLSID\\{7E2B4C1A-5D3F-4A8E-9B61-2F0C8D7A6E45}\\InprocServer32";
constexpr wchar_t kProgIdKey[] = L"Software\\Classes\\TLingWord.Addin";
constexpr wchar_t kProgIdClsidKey[] =
    L"Software\\Classes\\TLingWord.Addin\\CLSID";
constexpr wchar_t kOfficeAddinKey[] =
    L"Software\\Microsoft\\Office\\Word\\Addins\\TLingWord.Addin";

bool set_string_value(
    HKEY key,
    const wchar_t* name,
    const std::wstring& value) {
    const DWORD bytes = static_cast<DWORD>(
        (value.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(
               key,
               name,
               0,
               REG_SZ,
               reinterpret_cast<const BYTE*>(value.c_str()),
               bytes) == ERROR_SUCCESS;
}

bool set_dword_value(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(
               key,
               name,
               0,
               REG_DWORD,
               reinterpret_cast<const BYTE*>(&value),
               sizeof(value)) == ERROR_SUCCESS;
}

bool create_key(const wchar_t* path, HKEY* key) {
    *key = nullptr;
    return RegCreateKeyExW(
               HKEY_CURRENT_USER,
               path,
               0,
               nullptr,
               REG_OPTION_NON_VOLATILE,
               KEY_QUERY_VALUE | KEY_SET_VALUE,
               nullptr,
               key,
               nullptr) == ERROR_SUCCESS;
}
#endif

}  // namespace

bool register_word_addin(
    const std::filesystem::path& dll_path,
    std::wstring* error) {
#ifdef _WIN32
    if (dll_path.empty()) {
        if (error) {
            *error = L"Не указан путь к TLingWord.dll";
        }
        return false;
    }
    const std::wstring dll = dll_path.wstring();
    HKEY inproc = nullptr;
    if (!create_key(kInprocKey, &inproc)) {
        if (error) {
            *error = L"Не удалось открыть параметры COM в реестре";
        }
        return false;
    }
    const bool ok_inproc =
        set_string_value(inproc, L"", dll) &&
        set_string_value(inproc, L"ThreadingModel", L"Apartment");
    RegCloseKey(inproc);
    if (!ok_inproc) {
        if (error) {
            *error = L"Не удалось записать InprocServer32";
        }
        return false;
    }
    HKEY progid = nullptr;
    if (!create_key(kProgIdKey, &progid)) {
        if (error) {
            *error = L"Не удалось записать ProgID надстройки Word";
        }
        return false;
    }
    set_string_value(progid, L"", kWordProgId);
    RegCloseKey(progid);
    HKEY progid_clsid = nullptr;
    if (!create_key(kProgIdClsidKey, &progid_clsid)) {
        if (error) {
            *error = L"Не удалось записать CLSID надстройки Word";
        }
        return false;
    }
    const bool ok_clsid = set_string_value(progid_clsid, L"", kWordClsid);
    RegCloseKey(progid_clsid);
    if (!ok_clsid) {
        if (error) {
            *error = L"Не удалось записать CLSID надстройки Word";
        }
        return false;
    }
    HKEY addin = nullptr;
    if (!create_key(kOfficeAddinKey, &addin)) {
        if (error) {
            *error = L"Не удалось записать надстройку Word для Office";
        }
        return false;
    }
    const bool ok_addin =
        set_string_value(addin, L"FriendlyName", L"TLing Word") &&
        set_string_value(
            addin, L"Description", L"TLing — перевод в контекстном меню Word") &&
        set_dword_value(addin, L"LoadBehavior", 3) &&
        set_dword_value(addin, L"CommandLineSafe", 0);
    RegCloseKey(addin);
    if (!ok_addin) {
        if (error) {
            *error = L"Не удалось записать параметры надстройки Word";
        }
        return false;
    }
    return true;
#else
    (void)dll_path;
    if (error) {
        *error = L"Регистрация Word поддерживается только в Windows";
    }
    return false;
#endif
}

bool unregister_word_addin(const std::filesystem::path& dll_path) {
#ifdef _WIN32
    (void)dll_path;
    RegDeleteTreeW(HKEY_CURRENT_USER, kOfficeAddinKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, kProgIdKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, kClsidKey);
    return true;
#else
    (void)dll_path;
    return true;
#endif
}

}  // namespace offline_translator
