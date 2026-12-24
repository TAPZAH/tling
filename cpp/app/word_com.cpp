#include "word_com.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <cstdint>

namespace tling_word {
namespace {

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

bool get_property(IDispatch* object, const wchar_t* name, VARIANT* result) {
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
        id,
        IID_NULL,
        LOCALE_USER_DEFAULT,
        DISPATCH_PROPERTYGET,
        &params,
        result,
        nullptr,
        nullptr));
}

bool get_dispatch_prop(
    IDispatch* object,
    const wchar_t* name,
    Dispatch* result) {
    VARIANT value;
    if (!get_property(object, name, &value)) {
        return false;
    }
    result->reset(take_dispatch(&value));
    return static_cast<bool>(*result);
}

long get_long_prop(IDispatch* object, const wchar_t* name, long fallback = 0) {
    VARIANT value;
    if (!get_property(object, name, &value)) {
        return fallback;
    }
    long result = fallback;
    if (value.vt == VT_I4) {
        result = value.lVal;
    } else if (value.vt == VT_I2) {
        result = value.iVal;
    } else if (value.vt == VT_I8) {
        result = static_cast<long>(value.llVal);
    }
    VariantClear(&value);
    return result;
}

std::wstring get_text_prop(IDispatch* object, const wchar_t* name) {
    VARIANT value;
    if (!get_property(object, name, &value)) {
        return {};
    }
    std::wstring result;
    if (value.vt == VT_BSTR && value.bstrVal) {
        result.assign(value.bstrVal, SysStringLen(value.bstrVal));
    }
    VariantClear(&value);
    return result;
}

long active_window_hwnd(IDispatch* app) {
    if (!app) {
        return 0;
    }
    Dispatch window;
    if (!get_dispatch_prop(app, L"ActiveWindow", &window)) {
        return 0;
    }
    long hwnd = get_long_prop(window.get(), L"Hwnd", 0);
    if (hwnd == 0) {
        hwnd = get_long_prop(window.get(), L"HWND", 0);
    }
    return hwnd;
}

IDispatch* application_from_unknown(IUnknown* unknown) {
    if (!unknown) {
        return nullptr;
    }
    IDispatch* dispatch = nullptr;
    const HRESULT status = unknown->QueryInterface(
        IID_IDispatch, reinterpret_cast<void**>(&dispatch));
    return SUCCEEDED(status) ? dispatch : nullptr;
}

IDispatch* find_application_by_window(HWND preferred) {
    if (!preferred) {
        return nullptr;
    }
    const long preferred_value =
        static_cast<long>(reinterpret_cast<intptr_t>(preferred));
    IRunningObjectTable* rot = nullptr;
    if (FAILED(GetRunningObjectTable(0, &rot)) || !rot) {
        return nullptr;
    }
    IDispatch* found = nullptr;
    IEnumMoniker* monikers = nullptr;
    if (SUCCEEDED(rot->EnumRunning(&monikers)) && monikers) {
        IMoniker* moniker = nullptr;
        while (monikers->Next(1, &moniker, nullptr) == S_OK && moniker) {
            IUnknown* object = nullptr;
            if (SUCCEEDED(rot->GetObject(moniker, &object)) && object) {
                IDispatch* candidate = application_from_unknown(object);
                object->Release();
                if (candidate) {
                    if (active_window_hwnd(candidate) == preferred_value) {
                        found = candidate;
                        moniker->Release();
                        break;
                    }
                    candidate->Release();
                }
            }
            moniker->Release();
        }
        monikers->Release();
    }
    rot->Release();
    return found;
}

}  // namespace

struct WordSession::Impl {
    Dispatch app;
    bool com_initialized{false};
};

WordSession::WordSession() : impl_(new Impl()) {}

WordSession::~WordSession() {
    if (impl_) {
        impl_->app.reset();
        if (impl_->com_initialized) {
            CoUninitialize();
        }
        delete impl_;
    }
}

bool WordSession::attach(void* preferred_window, std::wstring* error) {
    if (!impl_) {
        return false;
    }
    if (!impl_->com_initialized) {
        const HRESULT status =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(status)) {
            if (error) {
                *error = L"COM недоступен";
            }
            return false;
        }
        impl_->com_initialized = true;
    }
    CLSID clsid{};
    if (FAILED(CLSIDFromProgID(L"Word.Application", &clsid))) {
        if (error) {
            *error = L"Word не установлен";
        }
        return false;
    }
    IDispatch* app = nullptr;
    if (preferred_window) {
        app = find_application_by_window(
            reinterpret_cast<HWND>(preferred_window));
        if (!app) {
            if (error) {
                *error = L"экземпляр Word не найден";
            }
            return false;
        }
    } else {
        IUnknown* unknown = nullptr;
        if (FAILED(GetActiveObject(clsid, nullptr, &unknown)) || !unknown) {
            if (error) {
                *error = L"Word не запущен";
            }
            return false;
        }
        app = application_from_unknown(unknown);
        unknown->Release();
        if (!app) {
            if (error) {
                *error = L"Word не отвечает";
            }
            return false;
        }
    }
    impl_->app.reset(app);
    return true;
}

bool WordSession::read_selection(std::wstring* text, std::wstring* error) {
    if (!impl_ || !impl_->app) {
        if (error) {
            *error = L"Word не подключён";
        }
        return false;
    }
    Dispatch selection;
    if (!get_dispatch_prop(impl_->app.get(), L"Selection", &selection)) {
        if (error) {
            *error = L"не удалось получить выделение";
        }
        return false;
    }
    const std::wstring value = get_text_prop(selection.get(), L"Text");
    if (value.empty()) {
        if (error) {
            *error = L"выделение пусто";
        }
        return false;
    }
    if (text) {
        *text = value;
    }
    return true;
}

bool WordSession::replace_selection(const std::wstring& text, std::wstring* error) {
    if (!impl_ || !impl_->app) {
        if (error) {
            *error = L"Word не подключён";
        }
        return false;
    }
    Dispatch selection;
    if (!get_dispatch_prop(impl_->app.get(), L"Selection", &selection)) {
        if (error) {
            *error = L"не удалось получить выделение";
        }
        return false;
    }
    DISPID id = 0;
    LPOLESTR wide = const_cast<LPOLESTR>(L"TypeText");
    if (FAILED(selection.get()->GetIDsOfNames(
            IID_NULL, &wide, 1, LOCALE_USER_DEFAULT, &id))) {
        if (error) {
            *error = L"не найдена команда вставки текста Word";
        }
        return false;
    }
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_BSTR;
    arg.bstrVal = SysAllocStringLen(
        text.data(), static_cast<UINT>(text.size()));
    DISPPARAMS params{&arg, nullptr, 1, 0};
    VARIANT result;
    VariantInit(&result);
    const HRESULT status = selection.get()->Invoke(
        id,
        IID_NULL,
        LOCALE_USER_DEFAULT,
        DISPATCH_METHOD | DISPATCH_PROPERTYGET,
        &params,
        &result,
        nullptr,
        nullptr);
    VariantClear(&arg);
    VariantClear(&result);
    if (FAILED(status)) {
        if (error) {
            *error = L"не удалось заменить выделение Word";
        }
        return false;
    }
    return true;
}

}  // namespace tling_word
