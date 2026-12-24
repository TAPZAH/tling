#pragma once

#include <string>

namespace tling_word {

// Подключение к запущенному Word и работа с текущим выделением через COM.
// Все вызовы — с одного STA-потока: создавайте объект и работайте с ним в
// одном потоке (CoInitializeEx внутри attach).
class WordSession {
public:
    WordSession();
    ~WordSession();
    WordSession(const WordSession&) = delete;
    WordSession& operator=(const WordSession&) = delete;

    // preferred_window — HWND ActiveWindow (или nullptr для активного Word).
    bool attach(void* preferred_window, std::wstring* error);
    bool read_selection(std::wstring* text, std::wstring* error);
    bool replace_selection(const std::wstring& text, std::wstring* error);

private:
    struct Impl;
    Impl* impl_{nullptr};
};

}  // namespace tling_word
