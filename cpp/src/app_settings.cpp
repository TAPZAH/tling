#include "offline_translator/app_settings.hpp"
#include "offline_translator/app_language.hpp"
#include "offline_translator/clipboard_history.hpp"
#include "offline_translator/hotkey.hpp"
#include "offline_translator/selection.hpp"

#include "fs_utils.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace offline_translator {
namespace {

std::filesystem::path executable_directory() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(
        nullptr,
        buffer,
        MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return {};
    }
    std::filesystem::path path(std::wstring(buffer, length));
    return path.parent_path();
#else
    return {};
#endif
}

nlohmann::json read_json_object(const std::filesystem::path& path) {
    nlohmann::json data = nlohmann::json::object();
    try {
        if (!std::filesystem::is_regular_file(path)) {
            return data;
        }
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            return data;
        }
        nlohmann::json parsed = nlohmann::json::parse(in, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            return data;
        }
        return parsed;
    } catch (...) {
        return nlohmann::json::object();
    }
}

std::string read_string(
    const nlohmann::json& data,
    const char* key,
    const std::string& fallback) {
    try {
        if (!data.contains(key) || !data[key].is_string()) {
            return fallback;
        }
        return data[key].get<std::string>();
    } catch (...) {
        return fallback;
    }
}

int read_int(const nlohmann::json& data, const char* key, int fallback) {
    try {
        if (!data.contains(key) || !data[key].is_number()) {
            return fallback;
        }
        return data[key].get<int>();
    } catch (...) {
        return fallback;
    }
}

bool read_bool(const nlohmann::json& data, const char* key, bool fallback) {
    try {
        if (!data.contains(key) || !data[key].is_boolean()) {
            return fallback;
        }
        return data[key].get<bool>();
    } catch (...) {
        return fallback;
    }
}

std::string read_engine(const nlohmann::json& data) {
    const auto engine = read_string(data, "engine", "argos");
    if (engine == "nllb" || engine == "argos" || engine == "firefox" ||
        engine == "marian" || engine == "google") {
        return engine;
    }
    return "argos";
}

std::string read_architecture(const nlohmann::json& data) {
    const auto architecture = read_string(data, "architecture", "tiny");
    if (architecture == "tiny" || architecture == "base") {
        return architecture;
    }
    return "tiny";
}

std::string read_ui_language(const nlohmann::json& data) {
    const auto language = read_string(data, "ui_language", "auto");
    if (language == "auto") {
        return language;
    }
    for (const auto& option : ui_language_options()) {
        if (language == option.code) {
            return language;
        }
    }
    return "auto";
}

std::string read_result_window_mode(const nlohmann::json& data) {
    const auto mode = read_string(
        data,
        "result_window_mode",
        std::string{kResultWindowClickToClose});
    if (mode == kResultWindowClickToClose ||
        mode == kResultWindowSelectable) {
        return mode;
    }
    return std::string{kResultWindowClickToClose};
}

std::string read_translate_hotkey(const nlohmann::json& data) {
    const auto spec = read_string(
        data,
        "translate_hotkey",
        std::string{kDefaultTranslateHotkey});
    if (const auto parsed = parse_hotkey(spec)) {
        return format_hotkey(*parsed);
    }
    return std::string{kDefaultTranslateHotkey};
}

std::string read_excel_hotkey(const nlohmann::json& data) {
    const auto spec = read_string(
        data,
        "excel_hotkey",
        std::string{kDefaultExcelHotkey});
    if (const auto parsed = parse_hotkey(spec)) {
        const std::string formatted = format_hotkey(*parsed);
        // Старый базовый вариант мигрируем на новый (Alt+E); если
        // пользователь задал другую комбинацию — оставляем её.
        if (formatted == "Ctrl+Alt+T") {
            return std::string{kDefaultExcelHotkey};
        }
        return formatted;
    }
    return std::string{kDefaultExcelHotkey};
}

std::string read_ui_theme(const nlohmann::json& data) {
    return normalize_ui_theme(read_string(data, "ui_theme", "light"));
}

std::string read_popup_modifier(const nlohmann::json& data) {
    const auto spec = read_string(data, "popup_modifier", "");
    const auto normalized = normalize_popup_modifier(spec);
    if (!spec.empty() && spec == normalized) {
        return normalized;
    }
    if (read_bool(data, "popup_requires_ctrl", false)) {
        return std::string{kPopupModifierCtrl};
    }
    return std::string{kPopupModifierNone};
}

}  // анонимное пространство имён

std::filesystem::path default_data_root() {
    const auto env_home = fs_utils::getenv_string("OFFLINE_TRANSLATOR_HOME");
    if (!env_home.empty()) {
        return std::filesystem::path(env_home);
    }
    const auto portable = executable_directory() / "data";
    try {
        if (std::filesystem::is_directory(portable)) {
            return portable;
        }
    } catch (const std::filesystem::filesystem_error&) {
    }
    return fs_utils::user_home() / ".local" / "share" / "offline-translator";
}

std::filesystem::path default_settings_path() {
    return default_data_root() / "settings.json";
}

AppSettings load_settings() {
    return load_settings(default_settings_path());
}

AppSettings load_settings(const std::filesystem::path& path) {
    AppSettings settings;
    try {
        const auto data = read_json_object(path);
        settings.engine = read_engine(data);
        settings.source_language = read_string(data, "source_language", "en");
        settings.target_language = read_string(data, "target_language", "ru");
        if (settings.source_language.empty()) {
            settings.source_language = "en";
        }
        if (settings.target_language.empty()) {
            settings.target_language = "ru";
        }
        settings.fallback_target_language =
            read_string(data, "fallback_target_language", "en");
        if (settings.fallback_target_language.empty()) {
            settings.fallback_target_language = "en";
        }
        settings.window_width = read_int(data, "window_width", 0);
        settings.window_height = read_int(data, "window_height", 0);
        if (settings.window_width < 0) {
            settings.window_width = 0;
        }
        if (settings.window_height < 0) {
            settings.window_height = 0;
        }
        settings.popup_modifier = read_popup_modifier(data);
        settings.popup_requires_ctrl =
            settings.popup_modifier == kPopupModifierCtrl;
        settings.double_ctrl_c_translation =
            read_bool(data, "double_ctrl_c_translation", false);
        settings.selection_popup_enabled =
            read_bool(data, "selection_popup_enabled", true);
        if (!settings.selection_popup_enabled) {
            settings.double_ctrl_c_translation = true;
        }
        settings.result_window_mode = read_result_window_mode(data);
        settings.translate_hotkey = read_translate_hotkey(data);
        settings.architecture = read_architecture(data);
        settings.ui_language = read_ui_language(data);
        settings.ui_theme = read_ui_theme(data);
        settings.auto_copy_selection =
            read_bool(data, "auto_copy_selection", false);
        settings.turbo_translation =
            read_bool(data, "turbo_translation", false);
        settings.google_api_key =
            read_string(data, "google_api_key", std::string{});
        settings.check_updates_on_startup =
            read_bool(data, "check_updates_on_startup", true);
        settings.clipboard_history_limit = normalize_clipboard_history_limit(
            read_int(
                data,
                "clipboard_history_limit",
                kDefaultClipboardHistoryLimit));
        settings.append_separator = normalize_append_separator(
            read_string(data, "append_separator", " / "));
        settings.excel_translation =
            read_bool(data, "excel_translation", true);
        settings.excel_hotkey = read_excel_hotkey(data);
        settings.excel_write_method = normalize_excel_write_method(
            read_string(data, "excel_write_method", "clipboard"));
        settings.excel_context_menu =
            read_bool(data, "excel_context_menu", true);
        settings.word_context_menu =
            read_bool(data, "word_context_menu", true);
        settings.image_float_button =
            read_bool(data, "image_float_button", false);
        settings.image_float_button_x =
            read_int(data, "image_float_button_x", -1);
        settings.image_float_button_y =
            read_int(data, "image_float_button_y", -1);
        settings.ocr_engine = normalize_ocr_engine(
            read_string(data, "ocr_engine", "auto"));
        settings.ocr_quality =
            read_string(data, "ocr_quality", "fast") == "accurate"
                ? "accurate"
                : "fast";
        settings.ocr_only = read_bool(data, "ocr_only", false);
    } catch (...) {
        return AppSettings{};
    }
    return settings;
}

void save_settings(const AppSettings& settings) {
    save_settings(default_settings_path(), settings);
}

void save_settings(
    const std::filesystem::path& path,
    const AppSettings& settings) {
    nlohmann::json data = read_json_object(path);
    data["engine"] = settings_engine_name(
        engine_kind_from_settings(settings.engine));
    data["source_language"] = settings.source_language;
    data["target_language"] = settings.target_language;
    data["fallback_target_language"] = settings.fallback_target_language.empty()
        ? std::string{"en"}
        : settings.fallback_target_language;
    if (settings.window_width > 0) {
        data["window_width"] = settings.window_width;
    }
    if (settings.window_height > 0) {
        data["window_height"] = settings.window_height;
    }
    const auto popup_modifier =
        normalize_popup_modifier(settings.popup_modifier);
    const bool popup_requires_ctrl = popup_modifier == kPopupModifierCtrl;
    const bool selection_popup_enabled = settings.selection_popup_enabled;
    const bool double_ctrl_c_translation =
        selection_popup_enabled ? settings.double_ctrl_c_translation : true;
    data["popup_requires_ctrl"] = popup_requires_ctrl;
    data["popup_modifier"] = popup_modifier;
    data["double_ctrl_c_translation"] = double_ctrl_c_translation;
    data["selection_popup_enabled"] = selection_popup_enabled;
    data["result_window_mode"] = settings.result_window_mode;
    data["translate_hotkey"] = settings.translate_hotkey;
    if (settings.architecture == "tiny" || settings.architecture == "base") {
        data["architecture"] = settings.architecture;
    }
    data["ui_language"] = settings.ui_language;
    data["ui_theme"] = normalize_ui_theme(settings.ui_theme);
    data["auto_copy_selection"] = settings.auto_copy_selection;
    data["turbo_translation"] = settings.turbo_translation;
    data["google_api_key"] = settings.google_api_key;
    data["check_updates_on_startup"] = settings.check_updates_on_startup;
    data["clipboard_history_limit"] =
        normalize_clipboard_history_limit(settings.clipboard_history_limit);
    data["append_separator"] =
        normalize_append_separator(settings.append_separator);
    data["excel_translation"] = settings.excel_translation;
    data["excel_hotkey"] = settings.excel_hotkey;
    data["excel_write_method"] =
        normalize_excel_write_method(settings.excel_write_method);
    data["excel_context_menu"] = settings.excel_context_menu;
    data["word_context_menu"] = settings.word_context_menu;
    data["image_float_button"] = settings.image_float_button;
    data["image_float_button_x"] = settings.image_float_button_x;
    data["image_float_button_y"] = settings.image_float_button_y;
    data["ocr_engine"] = normalize_ocr_engine(settings.ocr_engine);
    data["ocr_quality"] =
        settings.ocr_quality == "accurate" ? "accurate" : "fast";
    data["ocr_only"] = settings.ocr_only;
    fs_utils::write_text_file(path, data.dump(2) + "\n");
}

EngineKind engine_kind_from_settings(std::string_view engine) {
    if (engine == "nllb") {
        return EngineKind::nllb;
    }
    if (engine == "firefox") {
        return EngineKind::firefox;
    }
    if (engine == "marian") {
        return EngineKind::marian;
    }
    if (engine == "google") {
        return EngineKind::google;
    }
    return EngineKind::argos;
}

std::string normalize_ui_theme(std::string_view theme) {
    if (theme == kUiThemeDark) {
        return std::string{kUiThemeDark};
    }
    return std::string{kUiThemeLight};
}

std::string normalize_append_separator(std::string_view separator) {
    if (separator == kAppendSeparatorDash) {
        return std::string{kAppendSeparatorDash};
    }
    return std::string{kAppendSeparatorSlash};
}

std::string normalize_excel_write_method(std::string_view method) {
    if (method == kExcelWriteCom) {
        return std::string{kExcelWriteCom};
    }
    if (method == kExcelWriteAuto) {
        return std::string{kExcelWriteAuto};
    }
    return std::string{kExcelWriteClipboard};
}

std::string normalize_ocr_engine(std::string_view engine) {
    if (engine == kOcrEngineTesseract) {
        return std::string{kOcrEngineTesseract};
    }
    if (engine == kOcrEnginePaddle) {
        return std::string{kOcrEnginePaddle};
    }
    return std::string{kOcrEngineAuto};
}

std::string settings_engine_name(EngineKind engine_kind) {
    if (engine_kind == EngineKind::nllb) {
        return "nllb";
    }
    if (engine_kind == EngineKind::argos) {
        return "argos";
    }
    if (engine_kind == EngineKind::firefox) {
        return "firefox";
    }
    if (engine_kind == EngineKind::marian) {
        return "marian";
    }
    if (engine_kind == EngineKind::google) {
        return "google";
    }
    throw std::invalid_argument("Неизвестный тип движка");
}

}  // пространство имён offline_translator
