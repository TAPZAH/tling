#pragma once

#include <filesystem>
#include <string>

namespace offline_translator {

// Регистрация XLL-дополнения TLingExcel в контекстном меню Excel через
// HKCU\Software\Microsoft\Office\16.0\Excel\Options (значения OPEN, OPEN1…).
// Права администратора не требуются; существующие значения сохраняются.
bool register_excel_addin(
    const std::filesystem::path& xll_path,
    std::wstring* error = nullptr);
// Удаляет значения OPEN/OPENn, указывающие на TLingExcel.xll.
bool unregister_excel_addin(const std::filesystem::path& xll_path);

}  // namespace offline_translator
