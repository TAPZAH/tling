// TLing Word COM add-in: adds a temporary "TLing" submenu to Word context
// menus and forwards the chosen action to TLing.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kProgId[] = L"TLingWord.Addin";
constexpr wchar_t kActionMessageName[] = L"TLing.WordContextAction";
constexpr wchar_t kMenuTag[] = L"TLingWordMenu";
constexpr wchar_t kButtonTag[] = L"TLingWordButton";
constexpr wchar_t kPreviewCaption[] = L"Word: Перевести";
constexpr wchar_t kAddCaption[] = L"Word: добавить";
constexpr wchar_t kReplaceCaption[] = L"Word: заменить";

std::atomic<long> g_object_count{0};
std::atomic<long> g_lock_count{0};
std::atomic<long> g_button_serial{0};
class ButtonClickSink;
std::vector<ButtonClickSink*> g_click_sinks;
void disconnect_all_button_sinks();

void addin_log(const std::string& line) {
    wchar_t temp[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    if (length == 0 || length >= MAX_PATH) {
        return;
    }
    const std::wstring path =
        std::wstring(temp, length) + L"tling-word-debug.log";
    const HANDLE file = CreateFileW(
        path.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(
        file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(file);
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

class Dispatch {
public:
    Dispatch() = default;
    explicit Dispatch(IDispatch* value) : value_(value) {}
    ~Dispatch() { reset(); }
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;
    Dispatch(Dispatch&& other) noexcept : value_(other.value_) {
        other.value_ = nullptr;
    }
    Dispatch& operator=(Dispatch&& other) noexcept {
        if (this != &other) {
            reset(other.value_);
            other.value_ = nullptr;
        }
        return *this;
    }
    IDispatch* get() const { return value_; }
    IDispatch* operator->() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }
    IDispatch* release() {
        IDispatch* result = value_;
        value_ = nullptr;
        return result;
    }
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
    if (FAILED(object->GetIDsOfNames(
            IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        return false;
    }
    VariantInit(result);
    DISPPARAMS params{};
    return SUCCEEDED(object->Invoke(
        id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &params,
        result, nullptr, nullptr));
}

bool put_prop(IDispatch* object, const wchar_t* name, VARIANT* value) {
    if (!object) {
        return false;
    }
    DISPID id = 0;
    LPOLESTR wide = const_cast<LPOLESTR>(name);
    if (FAILED(object->GetIDsOfNames(
            IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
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
    if (FAILED(object->GetIDsOfNames(
            IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        return false;
    }
    std::vector<VARIANT> reversed(static_cast<std::size_t>(arg_count));
    for (int index = 0; index < arg_count; ++index) {
        reversed[static_cast<std::size_t>(arg_count - 1 - index)] =
            args_natural[index];
    }
    DISPPARAMS params{};
    if (arg_count > 0) {
        params.rgvarg = reversed.data();
        params.cArgs = static_cast<UINT>(arg_count);
    }
    VariantInit(result);
    return SUCCEEDED(object->Invoke(
        id, IID_NULL, LOCALE_USER_DEFAULT,
        DISPATCH_METHOD | DISPATCH_PROPERTYGET, &params, result, nullptr,
        nullptr));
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

long get_int_prop(IDispatch* object, const wchar_t* name, long fallback = 0) {
    VARIANT value;
    if (!get_prop(object, name, &value)) {
        return fallback;
    }
    long result = fallback;
    if (value.vt == VT_I4) {
        result = value.lVal;
    } else if (value.vt == VT_I2) {
        result = value.iVal;
    }
    VariantClear(&value);
    return result;
}

std::wstring get_text_prop(IDispatch* object, const wchar_t* name) {
    VARIANT value;
    if (!get_prop(object, name, &value)) {
        return {};
    }
    std::wstring result = variant_text(value);
    VariantClear(&value);
    return result;
}

IDispatch* add_control(
    IDispatch* controls,
    long type,
    const wchar_t* caption,
    const wchar_t* tag,
    const wchar_t* on_action) {
    VARIANT args[5] = {
        make_int(type),
        make_missing(),
        make_missing(),
        make_missing(),
        make_bool(true)};
    VARIANT result;
    const bool ok = call_method(controls, L"Add", args, 5, &result);
    for (VARIANT& arg : args) {
        VariantClear(&arg);
    }
    if (!ok) {
        addin_log("word: Controls.Add failed type=" + std::to_string(type));
        return nullptr;
    }
    IDispatch* control = take_dispatch(&result);
    if (!control) {
        addin_log("word: Controls.Add returned no dispatch");
        return nullptr;
    }
    VARIANT caption_value = make_bstr(caption);
    const bool cap_ok = put_prop(control, L"Caption", &caption_value);
    VariantClear(&caption_value);
    VARIANT tag_value = make_bstr(tag);
    const bool tag_ok = put_prop(control, L"Tag", &tag_value);
    VariantClear(&tag_value);
    bool action_ok = true;
    if (on_action) {
        VARIANT action_value = make_bstr(on_action);
        action_ok = put_prop(control, L"OnAction", &action_value);
        VariantClear(&action_value);
    }
    (void)cap_ok;
    (void)tag_ok;
    (void)action_ok;
    return control;
}

bool is_target_popup(IDispatch* bar, const std::wstring& name) {
    if (get_int_prop(bar, L"Type", -1) != 2) {
        return false;
    }
    return name == L"Text" || name == L"Lists" ||
        name == L"Table Text" || name == L"Table Cells" ||
        name == L"Table Lists" || name == L"Whole Table" ||
        name == L"Spelling" || name == L"Grammar" ||
        name == L"Grammar (2)" || name == L"Linked Text" ||
        name == L"Hyperlink Context Menu";
}

void remove_tagged_controls(IDispatch* app) {
    disconnect_all_button_sinks();
    if (!app) {
        return;
    }
    Dispatch bars(get_dispatch_prop(app, L"CommandBars"));
    if (!bars) {
        return;
    }
    const long count = get_int_prop(bars.get(), L"Count", 0);
    for (long index = 1; index <= count; ++index) {
        Dispatch bar(collection_item(bars.get(), index));
        if (!bar) {
            continue;
        }
        Dispatch controls(get_dispatch_prop(bar.get(), L"Controls"));
        if (!controls) {
            continue;
        }
        const long control_count =
            get_int_prop(controls.get(), L"Count", 0);
        for (long control_index = control_count; control_index >= 1;
             --control_index) {
            Dispatch control(collection_item(controls.get(), control_index));
            if (!control) {
                continue;
            }
            const std::wstring tag = get_text_prop(control.get(), L"Tag");
            if (tag == kMenuTag) {
                VARIANT ignored;
                call_method(control.get(), L"Delete", nullptr, 0, &ignored);
                VariantClear(&ignored);
            }
        }
    }
}

void send_action(int action, IDispatch* app);

class ButtonClickSink : public IDispatch {
public:
    ButtonClickSink(
        int action,
        std::wstring button_tag,
        IDispatch* app,
        const IID& event_iid)
        : action_(action),
          button_tag_(std::move(button_tag)),
          event_iid_(event_iid) {
        if (app) {
            application_ = app;
            application_->AddRef();
        }
    }
    ~ButtonClickSink() {
        disconnect_connection();
        if (application_) {
            application_->Release();
        }
    }
    void set_connection(
        IConnectionPoint* point,
        DWORD cookie,
        IConnectionPointContainer* container,
        IEnumConnectionPoints* points) {
        disconnect_connection();
        connection_point_ = point;
        cookie_ = cookie;
        container_ = container;
        points_ = points;
    }
    void disconnect_connection() {
        if (connection_point_) {
            if (cookie_ != 0) {
                connection_point_->Unadvise(cookie_);
            }
            connection_point_->Release();
            connection_point_ = nullptr;
            cookie_ = 0;
        }
        if (points_) {
            points_->Release();
            points_ = nullptr;
        }
        if (container_) {
            container_->Release();
            container_ = nullptr;
        }
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID riid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDispatch ||
            IsEqualIID(riid, event_iid_)) {
            *object = static_cast<IDispatch*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = --ref_count_;
        if (count == 0) {
            delete this;
        }
        return static_cast<ULONG>(count);
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (count) {
            *count = 0;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(
        UINT, LCID, ITypeInfo**) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(
        REFIID,
        LPOLESTR* names,
        UINT count,
        LCID,
        DISPID* dispid) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Invoke(
        DISPID dispid,
        REFIID,
        LCID,
        WORD flags,
        DISPPARAMS* params,
        VARIANT* result,
        EXCEPINFO*,
        UINT*) override {
        bool matched = false;
        if (params && params->cArgs > 0) {
            const VARIANT& ctrl = params->rgvarg[params->cArgs - 1];
            IDispatch* ctrl_dispatch = nullptr;
            if (ctrl.vt == VT_DISPATCH) {
                ctrl_dispatch = ctrl.pdispVal;
            } else if (
                ctrl.vt == (VT_DISPATCH | VT_BYREF) && ctrl.ppdispVal) {
                ctrl_dispatch = *ctrl.ppdispVal;
            }
            if (ctrl_dispatch) {
                matched = get_text_prop(ctrl_dispatch, L"Tag") ==
                    button_tag_;
            }
        }
        if (params && params->cArgs >= 2) {
            const VARIANT& cancel = params->rgvarg[0];
            if (cancel.vt == (VT_BOOL | VT_BYREF) && cancel.pboolVal) {
                *cancel.pboolVal = VARIANT_TRUE;
            }
        }
        if (result) {
            VariantInit(result);
        }
        if (matched) {
            addin_log(
                "word: click action=" + std::to_string(action_) +
                " dispid=" + std::to_string(dispid));
            send_action(action_, application_);
        }
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    int action_{0};
    std::wstring button_tag_;
    IID event_iid_{};
    IDispatch* application_{nullptr};
    IConnectionPoint* connection_point_{nullptr};
    IConnectionPointContainer* container_{nullptr};
    IEnumConnectionPoints* points_{nullptr};
    DWORD cookie_{0};
};

void disconnect_all_button_sinks() {
    for (ButtonClickSink* sink : g_click_sinks) {
        sink->disconnect_connection();
        sink->Release();
    }
    g_click_sinks.clear();
}

bool advise_button_click(
    IDispatch* button,
    int action,
    const std::wstring& button_tag,
    IDispatch* app) {
    if (!button) {
        return false;
    }
    IConnectionPointContainer* container = nullptr;
    HRESULT hr = button->QueryInterface(
        IID_IConnectionPointContainer, reinterpret_cast<void**>(&container));
    if (FAILED(hr) || !container) {
        addin_log(
            "word: QI IConnectionPointContainer failed hr=" +
            std::to_string(static_cast<long>(hr)));
        return false;
    }
    IEnumConnectionPoints* points = nullptr;
    hr = container->EnumConnectionPoints(&points);
    if (FAILED(hr) || !points) {
        addin_log(
            "word: EnumConnectionPoints failed hr=" +
            std::to_string(static_cast<long>(hr)));
        container->Release();
        return false;
    }
    IConnectionPoint* point = nullptr;
    ULONG fetched = 0;
    while (points->Next(1, &point, &fetched) == S_OK && point) {
        IID iid{};
        point->GetConnectionInterface(&iid);
        auto* sink = new ButtonClickSink(action, button_tag, app, iid);
        DWORD cookie = 0;
        const HRESULT advise = point->Advise(sink, &cookie);
        if (SUCCEEDED(advise)) {
            sink->set_connection(point, cookie, container, points);
            g_click_sinks.push_back(sink);
            return true;
        }
        point->Release();
        sink->Release();
    }
    points->Release();
    container->Release();
    return false;
}

void add_word_menu_to_bar(IDispatch* bar, IDispatch* app) {
    Dispatch controls(get_dispatch_prop(bar, L"Controls"));
    if (!controls) {
        return;
    }
    Dispatch popup(add_control(
        controls.get(), 10, L"TLing", kMenuTag, nullptr));
    if (!popup) {
        return;
    }
    Dispatch popup_controls(get_dispatch_prop(popup.get(), L"Controls"));
    if (!popup_controls) {
        return;
    }
    const auto add_button = [&](int action, const wchar_t* caption) {
        const long serial = ++g_button_serial;
        const std::wstring tag = std::wstring(kButtonTag) + L":" +
            std::to_wstring(action) + L":" + std::to_wstring(serial);
        Dispatch control(add_control(
            popup_controls.get(), 1, caption, tag.c_str(), nullptr));
        if (control) {
            advise_button_click(control.get(), action, tag, app);
        }
    };
    add_button(1, kPreviewCaption);
    add_button(2, kAddCaption);
    add_button(3, kReplaceCaption);
}

void setup_menus(IDispatch* app) {
    if (!app) {
        addin_log("word: no application for menus");
        return;
    }
    remove_tagged_controls(app);
    Dispatch bars(get_dispatch_prop(app, L"CommandBars"));
    if (!bars) {
        addin_log("word: CommandBars unavailable");
        return;
    }
    const long count = get_int_prop(bars.get(), L"Count", 0);
    int added = 0;
    for (long index = 1; index <= count; ++index) {
        Dispatch bar(collection_item(bars.get(), index));
        if (!bar) {
            continue;
        }
        const std::wstring name = get_text_prop(bar.get(), L"Name");
        if (!is_target_popup(bar.get(), name)) {
            continue;
        }
        add_word_menu_to_bar(bar.get(), app);
        ++added;
    }
    addin_log(
        "word: menus added=" + std::to_string(added) + " of " +
        std::to_string(count));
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

BOOL CALLBACK enum_word_main_window(HWND window, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId()) {
        return TRUE;
    }
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, 64) &&
        _wcsicmp(class_name, L"OpusApp") == 0) {
        *reinterpret_cast<HWND*>(param) = window;
        return FALSE;
    }
    return TRUE;
}

HWND word_main_window() {
    HWND hwnd = nullptr;
    EnumWindows(enum_word_main_window, reinterpret_cast<LPARAM>(&hwnd));
    return hwnd;
}

long active_window_hwnd(IDispatch* app) {
    if (!app) {
        return 0;
    }
    Dispatch window(get_dispatch_prop(app, L"ActiveWindow"));
    if (!window) {
        return 0;
    }
    long hwnd = get_int_prop(window.get(), L"Hwnd", 0);
    if (hwnd == 0) {
        hwnd = get_int_prop(window.get(), L"HWND", 0);
    }
    return hwnd;
}

void send_action(int action, IDispatch* app) {
    const UINT message = RegisterWindowMessageW(kActionMessageName);
    const std::wstring exe = sibling_tling_path();
    HWND tling = find_sibling_tling(exe);
    long hwnd_value = active_window_hwnd(app);
    HWND word_window = reinterpret_cast<HWND>(static_cast<intptr_t>(hwnd_value));
    if (!word_window) {
        word_window = word_main_window();
        hwnd_value = static_cast<long>(reinterpret_cast<intptr_t>(word_window));
    }
    addin_log(
        "word: action=" + std::to_string(action) +
        " msg=" + std::to_string(message) +
        " tling=" + std::to_string(reinterpret_cast<uintptr_t>(tling)) +
        " word_hwnd=" +
        std::to_string(reinterpret_cast<uintptr_t>(word_window)));
    if (tling && message != 0) {
        PostMessageW(
            tling, message, static_cast<WPARAM>(action),
            reinterpret_cast<LPARAM>(word_window));
        return;
    }
    if (exe.empty()) {
        return;
    }
    std::wstring cmd = quote_arg(exe) + L" --word-action=" +
        std::to_wstring(action);
    if (word_window) {
        cmd += L" --word-hwnd=" +
            std::to_wstring(static_cast<unsigned long long>(
                reinterpret_cast<uintptr_t>(word_window)));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    const std::size_t slash = exe.find_last_of(L"\\/");
    const std::wstring dir =
        slash == std::wstring::npos ? L"." : exe.substr(0, slash);
    if (CreateProcessW(
            exe.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, 0,
            nullptr, dir.c_str(), &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        addin_log("word: launched TLing action=" + std::to_string(action));
    } else {
        addin_log(
            "word: launch failed err=" + std::to_string(GetLastError()));
    }
}

struct __declspec(uuid("B65AD801-ABAF-11D0-BB8B-00A0C90F2744"))
    IDTExtensibility2 : public IDispatch {
    virtual HRESULT STDMETHODCALLTYPE OnConnection(
        IDispatch* Application,
        long ConnectMode,
        IDispatch* AddInInst,
        SAFEARRAY** custom) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnDisconnection(
        long RemoveMode,
        SAFEARRAY** custom) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnAddinsUpdate(SAFEARRAY** custom) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnStartupComplete(
        SAFEARRAY** custom) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnBeginShutdown(
        SAFEARRAY** custom) = 0;
};

const CLSID CLSID_TLingWordAddin = {
    0x7e2b4c1a, 0x5d3f, 0x4a8e,
    {0x9b, 0x61, 0x2f, 0x0c, 0x8d, 0x7a, 0x6e, 0x45}};

class WordAddin : public IDTExtensibility2 {
public:
    WordAddin() {
        ++g_object_count;
    }
    ~WordAddin() {
        reset_app();
        --g_object_count;
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID riid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == __uuidof(IDTExtensibility2)) {
            *object = static_cast<IDTExtensibility2*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IDispatch) {
            *object = static_cast<IDispatch*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = --ref_count_;
        if (count == 0) {
            delete this;
        }
        return static_cast<ULONG>(count);
    }

    // IDispatch
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (count) {
            *count = 0;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(
        UINT, LCID, ITypeInfo**) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(
        REFIID,
        LPOLESTR* names,
        UINT count,
        LCID,
        DISPID* dispid) override {
        if (!names || count != 1 || !dispid || !names[0]) {
            return E_INVALIDARG;
        }
        const std::wstring name = names[0];
        if (name == L"TLingWordPreview") {
            *dispid = 1;
            return S_OK;
        }
        if (name == L"TLingWordAdd") {
            *dispid = 2;
            return S_OK;
        }
        if (name == L"TLingWordReplace") {
            *dispid = 3;
            return S_OK;
        }
        if (name == L"OnAction") {
            *dispid = 4;
            return S_OK;
        }
        return DISP_E_UNKNOWNNAME;
    }
    HRESULT STDMETHODCALLTYPE Invoke(
        DISPID dispid,
        REFIID,
        LCID,
        WORD,
        DISPPARAMS*,
        VARIANT* result,
        EXCEPINFO*,
        UINT*) override {
        if (result) {
            VariantInit(result);
        }
        int action = 0;
        if (dispid == 1 || dispid == 4) {
            action = 1;
        } else if (dispid == 2) {
            action = 2;
        } else if (dispid == 3) {
            action = 3;
        }
        if (action != 0) {
            send_action(action, application_.get());
            return S_OK;
        }
        if (dispid == DISPID_VALUE) {
            send_action(1, application_.get());
            return S_OK;
        }
        return S_OK;
    }

    // IDTExtensibility2
    HRESULT STDMETHODCALLTYPE OnConnection(
        IDispatch* Application,
        long ConnectMode,
        IDispatch*,
        SAFEARRAY**) override {
        addin_log(
            "word: OnConnection mode=" + std::to_string(ConnectMode) +
            " app=" + std::to_string(reinterpret_cast<uintptr_t>(Application)));
        reset_app();
        if (Application) {
            application_.reset(Application);
            application_->AddRef();
        }
        setup_menus(application_.get());
        menus_installed_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDisconnection(
        long RemoveMode, SAFEARRAY**) override {
        addin_log("word: OnDisconnection mode=" + std::to_string(RemoveMode));
        remove_tagged_controls(application_.get());
        menus_installed_ = false;
        reset_app();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnAddinsUpdate(SAFEARRAY**) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnStartupComplete(SAFEARRAY**) override {
        addin_log(
            "word: OnStartupComplete installed=" +
            std::to_string(menus_installed_ ? 1 : 0));
        if (!menus_installed_) {
            setup_menus(application_.get());
            menus_installed_ = true;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnBeginShutdown(SAFEARRAY**) override {
        addin_log("word: OnBeginShutdown");
        return S_OK;
    }

private:
    void reset_app() {
        application_.reset();
    }

    std::atomic<long> ref_count_{1};
    Dispatch application_;
    bool menus_installed_{false};
};

class ClassFactory : public IClassFactory {
public:
    ClassFactory() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID riid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = --ref_count_;
        if (count == 0) {
            delete this;
        }
        return static_cast<ULONG>(count);
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(
        IUnknown* outer, REFIID riid, void** object) override {
        if (outer) {
            return CLASS_E_NOAGGREGATION;
        }
        auto* addin = new WordAddin();
        const HRESULT status = addin->QueryInterface(riid, object);
        addin->Release();
        return status;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) {
            ++g_lock_count;
        } else {
            --g_lock_count;
        }
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
};

}  // namespace

STDAPI DllGetClassObject(
    REFCLSID clsid, REFIID riid, void** object) {
    if (!object) {
        return E_POINTER;
    }
    *object = nullptr;
    if (clsid != CLSID_TLingWordAddin) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto* factory = new ClassFactory();
    const HRESULT status = factory->QueryInterface(riid, object);
    factory->Release();
    return status;
}

STDAPI DllCanUnloadNow() {
    return (g_object_count.load() == 0 && g_lock_count.load() == 0)
        ? S_OK
        : S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
