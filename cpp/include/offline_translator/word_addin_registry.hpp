#pragma once

#include <filesystem>
#include <string>

namespace offline_translator {

// Регистрация COM-надстройки TLingWord.dll для контекстного меню Word
// (HKCU, права администратора не требуются).
bool register_word_addin(
    const std::filesystem::path& dll_path,
    std::wstring* error = nullptr);
bool unregister_word_addin(const std::filesystem::path& dll_path);

}  // namespace offline_translator
