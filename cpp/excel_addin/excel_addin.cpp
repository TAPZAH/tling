// TLingExcel.xll - Excel add-in that adds a temporary "TLing" submenu to
// native Excel context menus and forwards actions to TLing.exe.
//
// Actions (sent to TLing):
//   1 = cell range: preview translation (no Excel changes)
//   2 = cell range: append original + separator + translation
//   3 = cell range: replace with translation
//   4 = text edit:   preview translation (no changes)
//   5 = text edit:   append original + separator + translation
//   6 = text edit:   replace selection with translation

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <ole2.h>
#include <oleauto.h>
#include <oleacc.h>
#include <shellapi.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using XCHAR = wchar_t;
using RW = INT32;
using COL = INT32;
using IDSHEET = DWORD_PTR;
using BOOLX = INT32;

struct XLREF12 {
    RW rwFirst;
    RW rwLast;
    COL colFirst;
    COL colLast;
};

struct XLMREF12 {
    WORD count;
    XLREF12 reftbl[1];
};

struct XLOPER12;
using LPXLOPER12 = XLOPER12*;

struct XLOPER12 {
    union {
        double num;
        XCHAR* str;
        BOOLX xbool;
        int err;
        int w;
        struct {
            WORD count;
            XLREF12 ref;
        } sref;
        struct {
            XLMREF12* lpmref;
            IDSHEET idSheet;
        } mref;
        struct {
            XLOPER12* lparray;
            RW rows;
            COL columns;
        } array;
        struct {
            union {
                int level;
                int tbctrl;
                IDSHEET idSheet;
            } valflow;
            RW rw;
            COL col;
            BYTE xlflow;
        } flow;
        struct {
            union {
                BYTE* lpbData;
                HANDLE hdata;
            } h;
            long cbData;
        } bigdata;
    } val;
    DWORD xltype;
};

constexpr DWORD xltypeNum = 0x0001;
constexpr DWORD xltypeStr = 0x0002;
constexpr DWORD xltypeInt = 0x0800;
constexpr int xlretSuccess = 0;
constexpr int xlfRegister = 149;
constexpr int xlGetHwnd = 8 | 0x4000;

using Excel12Entry = int(WINAPI*)(int, int, XLOPER12**, XLOPER12*);

Excel12Entry excel12_entry() {
    static Excel12Entry entry = []() -> Excel12Entry {
        const HMODULE excel = GetModuleHandleW(nullptr);
        if (!excel) {
            return nullptr;
        }
        return reinterpret_cast<Excel12Entry>(
            reinterpret_cast<void*>(GetProcAddress(excel, "MdCallBack12")));
    }();
    return entry;
}

int call_excel12(int fn, XLOPER12* result, int count, XLOPER12** args) {
    Excel12Entry entry = excel12_entry();
    if (!entry) {
        return 32;
    }
    return entry(fn, count, args, result);
}

std::wstring module_path() {
    wchar_t buffer[4096]{};
    HMODULE module = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&module_path),
        &module);
    const DWORD length = GetModuleFileNameW(module, buffer, 4096);
    if (length == 0 || length >= 4096) {
        return {};
    }
    return std::wstring(buffer, length);
}

std::string to_utf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
        nullptr, nullptr);
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(),
        size, nullptr, nullptr);
    return result;
}

void xll_log(const std::string& line) {
    wchar_t temp[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    if (length == 0 || length >= MAX_PATH) {
        return;
    }
    const std::wstring path = std::wstring(temp, length) + L"tling-xll-debug.log";
    const HANDLE file = CreateFileW(
        path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(file);
}

class Dispatch {
public:
    Dispatch() = default;
    explicit Dispatch(IDispatch* value) : value_(value) {}
    ~Dispatch() { reset(); }
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;
    Dispatch(Dispatch&& other) noexcept : value_(other.value_) { other.value_ = nullptr; }
    Dispatch& operator=(Dispatch&& other) noexcept {
        if (this != &other) {
            reset(other.value_);
            other.value_ = nullptr;
        }
        return *this;
    }
    IDispatch* get() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }
    void reset(IDispatch* value = nullptr) {
        if (value_) {
            value_->Release();
        }
        value_ = value;
    }

private:
    IDispatch* value_{nullptr};
};

IDispatch* take_dispatch(VARIANT* value) {
    if (value->vt != VT_DISPATCH || !value->pdispVal) {
        VariantClear(value);
        return nullptr;
    }
    IDispatch* result = value->pdispVal;
    value->vt = VT_EMPTY;
    value->pdispVal = nullptr;
    return result;
}

bool get_prop(IDispatch* object, const wchar_t* name, VARIANT* result) {
    if (!object) {
        return false;
    }
    DISPID id = 0;
    LPOLESTR wide = const_cast<LPOLESTR>(name);
    if (FAILED(object->GetIDsOfNames(IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        return false;
    }
    VariantInit(result);
    DISPPARAMS params{};
    return SUCCEEDED(object->Invoke(
        id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &params, result,
        nullptr, nullptr));
}

bool put_prop(IDispatch* object, const wchar_t* name, VARIANT* value) {
    if (!object) {
        return false;
    }
    DISPID id = 0;
    LPOLESTR wide = const_cast<LPOLESTR>(name);
    if (FAILED(object->GetIDsOfNames(IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        return false;
    }
    DISPID put_id = DISPID_PROPERTYPUT;
    DISPPARAMS params{value, &put_id, 1, 1};
    return SUCCEEDED(object->Invoke(
        id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &params,
        nullptr, nullptr, nullptr));
}

bool call_method(
    IDispatch* object,
    const wchar_t* name,
    VARIANT* args_natural,
    int arg_count,
    VARIANT* result) {
    if (!object) {
        return false;
    }
    DISPID id = 0;
    LPOLESTR wide = const_cast<LPOLESTR>(name);
    if (FAILED(object->GetIDsOfNames(IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        return false;
    }
    std::vector<VARIANT> reversed(static_cast<std::size_t>(arg_count));
    for (int index = 0; index < arg_count; ++index) {
        reversed[static_cast<std::size_t>(arg_count - 1 - index)] = args_natural[index];
    }
    DISPPARAMS params{};
    if (arg_count > 0) {
        params.rgvarg = reversed.data();
        params.cArgs = static_cast<UINT>(arg_count);
    }
    VariantInit(result);
    return SUCCEEDED(object->Invoke(
        id, IID_NULL, LOCALE_USER_DEFAULT,
        DISPATCH_METHOD | DISPATCH_PROPERTYGET, &params, result, nullptr, nullptr));
}

VARIANT make_int(long value) {
    VARIANT result;
    VariantInit(&result);
    result.vt = VT_I4;
    result.lVal = value;
    return result;
}
VARIANT make_bool(bool value) {
    VARIANT result;
    VariantInit(&result);
    result.vt = VT_BOOL;
    result.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    return result;
}
VARIANT make_bstr(const wchar_t* value) {
    VARIANT result;
    VariantInit(&result);
    result.vt = VT_BSTR;
    result.bstrVal = SysAllocString(value ? value : L"");
    return result;
}
VARIANT make_missing() {
    VARIANT result;
    VariantInit(&result);
    result.vt = VT_ERROR;
    result.scode = DISP_E_PARAMNOTFOUND;
    return result;
}
std::wstring variant_text(const VARIANT& value) {
    if (value.vt == VT_BSTR && value.bstrVal) {
        return std::wstring(value.bstrVal, SysStringLen(value.bstrVal));
    }
    return {};
}

IDispatch* get_dispatch_prop(IDispatch* object, const wchar_t* name) {
    VARIANT value;
    if (!get_prop(object, name, &value)) {
        return nullptr;
    }
    return take_dispatch(&value);
}

IDispatch* collection_item(IDispatch* collection, long index) {
    VARIANT arg = make_int(index);
    VARIANT result;
    const bool ok = call_method(collection, L"Item", &arg, 1, &result);
    VariantClear(&arg);
    if (!ok) {
        return nullptr;
    }
    return take_dispatch(&result);
}

HWND excel_hwnd() {
    XLOPER12 result{};
    const int status = call_excel12(xlGetHwnd, &result, 0, nullptr);
    if (status != xlretSuccess) {
        return nullptr;
    }
    HWND hwnd = nullptr;
    if ((result.xltype & xltypeInt) == xltypeInt) {
        hwnd = reinterpret_cast<HWND>(static_cast<intptr_t>(result.val.w));
    } else if ((result.xltype & xltypeNum) == xltypeNum) {
        hwnd = reinterpret_cast<HWND>(
            static_cast<intptr_t>(static_cast<long long>(result.val.num)));
    }
    return hwnd;
}

struct WindowSearch {
    std::vector<HWND> windows;
};

BOOL CALLBACK enum_top_window(HWND window, LPARAM param) {
    auto* search = reinterpret_cast<WindowSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId()) {
        return TRUE;
    }
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, 64) &&
        _wcsicmp(class_name, L"XLMAIN") == 0) {
        search->windows.push_back(window);
    }
    return TRUE;
}

BOOL CALLBACK enum_child_window(HWND window, LPARAM param) {
    auto* search = reinterpret_cast<WindowSearch*>(param);
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, 64) &&
        (_wcsicmp(class_name, L"EXCEL7") == 0 ||
         _wcsicmp(class_name, L"EXCEL6") == 0)) {
        search->windows.push_back(window);
    }
    return TRUE;
}

IDispatch* excel_application_from_window(HWND window) {
    IDispatch* accessible = nullptr;
    const HRESULT hr = AccessibleObjectFromWindow(
        window, static_cast<DWORD>(OBJID_NATIVEOM), IID_IDispatch,
        reinterpret_cast<void**>(&accessible));
    if (FAILED(hr) || !accessible) {
        return nullptr;
    }
    Dispatch root(accessible);
    VARIANT app_value;
    if (get_prop(root.get(), L"Application", &app_value)) {
        IDispatch* app = take_dispatch(&app_value);
        if (app) {
            return app;
        }
    }
    VARIANT bars_value;
    if (get_prop(root.get(), L"CommandBars", &bars_value)) {
        VariantClear(&bars_value);
        root.reset();
        return accessible;
    }
    return nullptr;
}

IDispatch* current_excel_application() {
    // Prefer the window reported by the C API for this Excel instance.
    if (HWND hwnd = excel_hwnd()) {
        if (IDispatch* app = excel_application_from_window(hwnd)) {
            return app;
        }
        WindowSearch child;
        EnumChildWindows(hwnd, enum_child_window, reinterpret_cast<LPARAM>(&child));
        for (HWND child_window : child.windows) {
            if (IDispatch* app = excel_application_from_window(child_window)) {
                return app;
            }
        }
    }
    WindowSearch search;
    EnumWindows(enum_top_window, reinterpret_cast<LPARAM>(&search));
    for (HWND window : search.windows) {
        if (IDispatch* app = excel_application_from_window(window)) {
            return app;
        }
        WindowSearch child;
        EnumChildWindows(window, enum_child_window, reinterpret_cast<LPARAM>(&child));
        for (HWND child_window : child.windows) {
            if (IDispatch* app = excel_application_from_window(child_window)) {
                return app;
            }
        }
    }
    return nullptr;
}

std::wstring bar_name(IDispatch* bar) {
    VARIANT value;
    if (!get_prop(bar, L"Name", &value)) {
        return {};
    }
    std::wstring name = variant_text(value);
    VariantClear(&value);
    return name;
}

IDispatch* add_control(
    IDispatch* controls,
    long type,
    const wchar_t* caption,
    const wchar_t* tag,
    const wchar_t* on_action) {
    VARIANT args[5] = {
        make_int(type), make_missing(), make_missing(), make_missing(), make_bool(true)};
    VARIANT result;
    const bool ok = call_method(controls, L"Add", args, 5, &result);
    for (VARIANT& arg : args) {
        VariantClear(&arg);
    }
    if (!ok) {
        return nullptr;
    }
    IDispatch* control = take_dispatch(&result);
    if (!control) {
        return nullptr;
    }
    VARIANT caption_value = make_bstr(caption);
    put_prop(control, L"Caption", &caption_value);
    VariantClear(&caption_value);
    VARIANT tag_value = make_bstr(tag);
    put_prop(control, L"Tag", &tag_value);
    VariantClear(&tag_value);
    if (on_action) {
        VARIANT action_value = make_bstr(on_action);
        put_prop(control, L"OnAction", &action_value);
        VariantClear(&action_value);
    }
    return control;
}

constexpr wchar_t kCellMenuTag[] = L"TLingExcelCellMenu";
constexpr wchar_t kTextMenuTag[] = L"TLingExcelTextMenu";
constexpr wchar_t kButtonTag[] = L"TLingExcelButton";
constexpr wchar_t kActionMessageName[] = L"TLing.ExcelContextAction";
constexpr UINT_PTR kSetupMenusTimer = 0x544C;
constexpr UINT kInitialMenuTimerMs = 150;
constexpr UINT kMaintenanceMenuTimerMs = 1000;
HWND g_timer_hwnd = nullptr;
UINT g_timer_interval_ms = 0;
struct MenuBarCache {
    long index;
    bool cell;
};
std::vector<MenuBarCache> g_menu_bars;

void add_button(IDispatch* popup, const wchar_t* caption, const wchar_t* on_action) {
    Dispatch controls(get_dispatch_prop(popup, L"Controls"));
    if (!controls) {
        return;
    }
    Dispatch button(add_control(controls.get(), 1, caption, kButtonTag, on_action));
}

void remove_tagged_controls(IDispatch* app) {
    if (!app) {
        return;
    }
    Dispatch bars(get_dispatch_prop(app, L"CommandBars"));
    if (!bars) {
        return;
    }
    VARIANT count_value;
    if (!get_prop(bars.get(), L"Count", &count_value)) {
        return;
    }
    const long count = count_value.vt == VT_I4 ? count_value.lVal : 0;
    VariantClear(&count_value);
    for (long index = 1; index <= count; ++index) {
        Dispatch bar(collection_item(bars.get(), index));
        if (!bar) {
            continue;
        }
        Dispatch controls(get_dispatch_prop(bar.get(), L"Controls"));
        if (!controls) {
            continue;
        }
        VARIANT ctrl_count_value;
        if (!get_prop(controls.get(), L"Count", &ctrl_count_value)) {
            continue;
        }
        const long ctrl_count = ctrl_count_value.vt == VT_I4 ? ctrl_count_value.lVal : 0;
        VariantClear(&ctrl_count_value);
        for (long control_index = ctrl_count; control_index >= 1; --control_index) {
            Dispatch control(collection_item(controls.get(), control_index));
            if (!control) {
                continue;
            }
            VARIANT tag_value;
            if (!get_prop(control.get(), L"Tag", &tag_value)) {
                continue;
            }
            const std::wstring tag = variant_text(tag_value);
            VariantClear(&tag_value);
            if (tag == kCellMenuTag || tag == kTextMenuTag) {
                VARIANT ignored;
                call_method(control.get(), L"Delete", nullptr, 0, &ignored);
                VariantClear(&ignored);
            }
        }
    }
}

void setup_menus(IDispatch* app) {
    if (!app) {
        xll_log("xll: no application for menu setup");
        return;
    }
    remove_tagged_controls(app);
    Dispatch bars(get_dispatch_prop(app, L"CommandBars"));
    if (!bars) {
        xll_log("xll: CommandBars unavailable");
        return;
    }
    VARIANT count_value;
    if (!get_prop(bars.get(), L"Count", &count_value) || count_value.vt != VT_I4) {
        VariantClear(&count_value);
        xll_log("xll: CommandBars.Count unavailable");
        return;
    }
    const long count = count_value.lVal;
    VariantClear(&count_value);
    g_menu_bars.clear();
    for (long index = 1; index <= count; ++index) {
        Dispatch bar(collection_item(bars.get(), index));
        if (!bar) {
            continue;
        }
        const std::wstring name = bar_name(bar.get());
        const bool is_cell = _wcsicmp(name.c_str(), L"Cell") == 0;
        const bool is_formula = _wcsicmp(name.c_str(), L"Formula Bar") == 0;
        if (!is_cell && !is_formula) {
            continue;
        }
        Dispatch controls(get_dispatch_prop(bar.get(), L"Controls"));
        if (!controls) {
            continue;
        }
        Dispatch popup(add_control(
            controls.get(), 10, L"TLing",
            is_cell ? kCellMenuTag : kTextMenuTag, nullptr));
        if (!popup) {
            continue;
        }
        if (is_cell) {
            add_button(popup.get(), L"Excel: Перевести", L"TLingExcelCellPreview");
            add_button(popup.get(), L"Excel: добавить", L"TLingExcelCellAdd");
            add_button(popup.get(), L"Excel: заменить", L"TLingExcelCellReplace");
        } else {
            add_button(popup.get(), L"Перевести", L"TLingExcelTextPreview");
            add_button(popup.get(), L"Добавить", L"TLingExcelTextAdd");
            add_button(popup.get(), L"Заменить", L"TLingExcelTextReplace");
        }
        g_menu_bars.push_back({index, is_cell});
        xll_log(std::string("xll: added menu to ") + to_utf8(name));
    }
}

bool menus_present(IDispatch* app) {
    if (!app || g_menu_bars.empty()) {
        return false;
    }
    Dispatch bars(get_dispatch_prop(app, L"CommandBars"));
    if (!bars) {
        return false;
    }
    for (const MenuBarCache& cached : g_menu_bars) {
        Dispatch bar(collection_item(bars.get(), cached.index));
        if (!bar) {
            return false;
        }
        const std::wstring name = bar_name(bar.get());
        const wchar_t* expected = cached.cell ? L"Cell" : L"Formula Bar";
        if (_wcsicmp(name.c_str(), expected) != 0) {
            return false;
        }
        Dispatch controls(get_dispatch_prop(bar.get(), L"Controls"));
        if (!controls) {
            return false;
        }
        VARIANT count_value;
        if (!get_prop(controls.get(), L"Count", &count_value) ||
            count_value.vt != VT_I4) {
            VariantClear(&count_value);
            return false;
        }
        const long control_count = count_value.lVal;
        VariantClear(&count_value);
        bool found = false;
        const wchar_t* tag =
            cached.cell ? kCellMenuTag : kTextMenuTag;
        for (long control_index = 1; control_index <= control_count;
             ++control_index) {
            Dispatch control(collection_item(controls.get(), control_index));
            if (!control) {
                continue;
            }
            VARIANT tag_value;
            if (!get_prop(control.get(), L"Tag", &tag_value)) {
                continue;
            }
            const std::wstring value = variant_text(tag_value);
            VariantClear(&tag_value);
            if (value == tag) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

bool try_setup_menus() {
    const HRESULT cohr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IDispatch* app = current_excel_application();
    bool ready = false;
    if (app) {
        if (menus_present(app)) {
            ready = true;
        } else {
            setup_menus(app);
            ready = menus_present(app);
            if (ready) {
                xll_log("xll: menus are ready");
            }
        }
        app->Release();
    }
    if (SUCCEEDED(cohr)) {
        CoUninitialize();
    }
    return ready;
}

VOID CALLBACK setup_menus_timer(HWND, UINT, UINT_PTR timer_id, DWORD) {
    if (timer_id != kSetupMenusTimer) {
        return;
    }
    if (try_setup_menus() && g_timer_hwnd &&
        g_timer_interval_ms != kMaintenanceMenuTimerMs) {
        // Excel can reset context menus after startup load; keep checking
        // for the rest of the session and restore the submenu if needed.
        g_timer_interval_ms = kMaintenanceMenuTimerMs;
        SetTimer(
            g_timer_hwnd,
            kSetupMenusTimer,
            kMaintenanceMenuTimerMs,
            setup_menus_timer);
        xll_log("xll: menu maintenance active");
    }
}

void schedule_menus_setup(UINT interval_ms) {
    if (g_timer_hwnd) {
        return;
    }
    HWND hwnd = excel_hwnd();
    if (!hwnd) {
        WindowSearch search;
        EnumWindows(enum_top_window, reinterpret_cast<LPARAM>(&search));
        if (!search.windows.empty()) {
            hwnd = search.windows.front();
        }
    }
    if (!hwnd) {
        xll_log("xll: no window for deferred menu setup");
        return;
    }
    if (SetTimer(hwnd, kSetupMenusTimer, interval_ms, setup_menus_timer) ==
        0) {
        xll_log(
            "xll: failed to schedule menu setup err=" +
            std::to_string(GetLastError()));
        return;
    }
    g_timer_hwnd = hwnd;
    g_timer_interval_ms = interval_ms;
    xll_log(
        interval_ms == kInitialMenuTimerMs
            ? "xll: menu setup deferred until Excel window is ready"
            : "xll: menu maintenance scheduled");
}

std::wstring quote_arg(const std::wstring& value) {
    std::wstring result = L"\"";
    for (wchar_t ch : value) {
        if (ch == L'"') {
            result += L"\\\"";
        } else {
            result += ch;
        }
    }
    result += L'"';
    return result;
}

std::wstring sibling_tling_path() {
    const std::wstring self = module_path();
    if (self.empty()) {
        return {};
    }
    const std::size_t slash = self.find_last_of(L"\\/");
    const std::wstring dir =
        slash == std::wstring::npos ? L"." : self.substr(0, slash);
    return dir + L"\\TLing.exe";
}

std::wstring lower_wide(std::wstring text) {
    for (wchar_t& ch : text) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return text;
}

struct TlingWindowSearch {
    std::wstring exe_path;
    HWND found{nullptr};
};

BOOL CALLBACK enum_tling_window(HWND window, LPARAM param) {
    auto* search = reinterpret_cast<TlingWindowSearch*>(param);
    wchar_t class_name[64]{};
    if (!GetClassNameW(window, class_name, 64) ||
        _wcsicmp(class_name, L"TLingWindow") != 0) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == 0) {
        return TRUE;
    }
    const HANDLE process =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return TRUE;
    }
    wchar_t buffer[4096]{};
    DWORD size = 4096;
    bool match = false;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size)) {
        match = lower_wide(std::wstring(buffer, size)) == search->exe_path;
    }
    CloseHandle(process);
    if (match) {
        search->found = window;
        return FALSE;
    }
    return TRUE;
}

HWND find_sibling_tling(const std::wstring& exe_path) {
    if (exe_path.empty()) {
        return nullptr;
    }
    TlingWindowSearch search{lower_wide(exe_path), nullptr};
    EnumWindows(enum_tling_window, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

void launch_tling(int action, HWND excel_window) {
    const std::wstring exe = sibling_tling_path();
    if (exe.empty()) {
        return;
    }
    const std::size_t slash = exe.find_last_of(L"\\/");
    const std::wstring dir =
        slash == std::wstring::npos ? L"." : exe.substr(0, slash);
    std::wstring cmd = quote_arg(exe) + L" --excel-action=" + std::to_wstring(action);
    if (excel_window) {
        cmd += L" --excel-hwnd=" +
            std::to_wstring(static_cast<unsigned long long>(
                reinterpret_cast<uintptr_t>(excel_window)));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    if (CreateProcessW(
            exe.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
            dir.c_str(), &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        xll_log("xll: launched TLing action=" + std::to_string(action));
    } else {
        xll_log("xll: launch failed err=" + std::to_string(GetLastError()));
    }
}

void send_action(int action) {
    const UINT message = RegisterWindowMessageW(kActionMessageName);
    const std::wstring exe = sibling_tling_path();
    HWND tling = find_sibling_tling(exe);
    HWND excel_window = excel_hwnd();
    xll_log(
        "xll: action=" + std::to_string(action) + " msg=" + std::to_string(message) +
        " tling=" + std::to_string(reinterpret_cast<uintptr_t>(tling)) +
        " excel_hwnd=" + std::to_string(reinterpret_cast<uintptr_t>(excel_window)) +
        " exe=" + to_utf8(exe));
    if (tling && message != 0) {
        PostMessageW(tling, message, static_cast<WPARAM>(action),
                      reinterpret_cast<LPARAM>(excel_window));
        return;
    }
    launch_tling(action, excel_window);
}

bool register_command(const std::wstring& module, const wchar_t* procedure, const wchar_t* function) {
    auto make_str = [](const std::wstring& input) {
        std::wstring buffer(input.size() + 1, L'\0');
        buffer[0] = static_cast<wchar_t>(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            buffer[i + 1] = input[i];
        }
        return buffer;
    };
    const std::wstring module_text = module;
    const std::wstring procedure_text = procedure;
    const std::wstring type_text = L">";
    const std::wstring function_text = function;
    const std::wstring arg_text;
    const std::wstring category_text = L"TLing";
    const std::wstring shortcut_text;
    const std::wstring help_text;

    std::vector<std::wstring> storage;
    storage.push_back(make_str(module_text));
    storage.push_back(make_str(procedure_text));
    storage.push_back(make_str(type_text));
    storage.push_back(make_str(function_text));
    storage.push_back(make_str(arg_text));
    storage.push_back(make_str(category_text));
    storage.push_back(make_str(shortcut_text));
    storage.push_back(make_str(help_text));

    std::vector<XLOPER12> opers(9);
    for (std::size_t i = 0; i < 9; ++i) {
        opers[i].xltype = (i == 5) ? xltypeNum : xltypeStr;
    }
    // xlfRegister args: module, procedure, typeText, functionText, argumentText,
    // macroType, category, shortcutText, helpTopic, ...
    opers[0].val.str = storage[0].data();  // module
    opers[1].val.str = storage[1].data();  // procedure
    opers[2].val.str = storage[2].data();  // type
    opers[3].val.str = storage[3].data();  // function
    opers[4].val.str = storage[4].data();  // argument
    opers[5].val.num = 2.0;                 // macroType command
    opers[6].val.str = storage[5].data();  // category
    opers[7].val.str = storage[6].data();  // shortcut
    opers[8].val.str = storage[7].data();  // helpTopic

    LPXLOPER12 args[9]{};
    for (std::size_t i = 0; i < 9; ++i) {
        args[i] = &opers[i];
    }
    XLOPER12 result{};
    const int status = call_excel12(xlfRegister, &result, 9, args);
    const bool ok = status == xlretSuccess && ((result.xltype & xltypeNum) == xltypeNum);
    xll_log(
        std::string("xll: register ") + to_utf8(function) + " status=" +
        std::to_string(status) + " ok=" + (ok ? "1" : "0"));
    return ok;
}

}  // namespace

extern "C" __declspec(dllexport) int WINAPI xlAutoOpen() {
    xll_log("=== xlAutoOpen ===");
    const std::wstring module = module_path();
    register_command(module, L"TLingExcelCellPreview", L"TLingExcelCellPreview");
    register_command(module, L"TLingExcelCellAdd", L"TLingExcelCellAdd");
    register_command(module, L"TLingExcelCellReplace", L"TLingExcelCellReplace");
    register_command(module, L"TLingExcelTextPreview", L"TLingExcelTextPreview");
    register_command(module, L"TLingExcelTextAdd", L"TLingExcelTextAdd");
    register_command(module, L"TLingExcelTextReplace", L"TLingExcelTextReplace");

    // COM may not be initialized on this thread in all Excel hosting modes.
    // At startup Excel may call xlAutoOpen before the workbook window exists;
    // in that case postpone the menu setup until Excel creates its window.
    if (!try_setup_menus()) {
        schedule_menus_setup(kInitialMenuTimerMs);
    } else {
        schedule_menus_setup(kMaintenanceMenuTimerMs);
    }
    return 1;
}

extern "C" __declspec(dllexport) int WINAPI xlAutoClose() {
    xll_log("=== xlAutoClose ===");
    if (g_timer_hwnd) {
        KillTimer(g_timer_hwnd, kSetupMenusTimer);
        g_timer_hwnd = nullptr;
    }
    g_timer_interval_ms = 0;
    g_menu_bars.clear();
    const HRESULT cohr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IDispatch* app = current_excel_application();
    remove_tagged_controls(app);
    if (app) {
        app->Release();
    }
    if (SUCCEEDED(cohr)) {
        CoUninitialize();
    }
    return 1;
}

extern "C" __declspec(dllexport) int WINAPI xlAutoAdd(void) {
    return 1;
}
extern "C" __declspec(dllexport) int WINAPI xlAutoRemove(void) {
    return 1;
}
extern "C" __declspec(dllexport) void WINAPI xlAutoFree12(LPXLOPER12) {}

extern "C" __declspec(dllexport) void WINAPI TLingExcelCellPreview() { send_action(1); }
extern "C" __declspec(dllexport) void WINAPI TLingExcelCellAdd() { send_action(2); }
extern "C" __declspec(dllexport) void WINAPI TLingExcelCellReplace() { send_action(3); }
extern "C" __declspec(dllexport) void WINAPI TLingExcelTextPreview() { send_action(4); }
extern "C" __declspec(dllexport) void WINAPI TLingExcelTextAdd() { send_action(5); }
extern "C" __declspec(dllexport) void WINAPI TLingExcelTextReplace() { send_action(6); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
