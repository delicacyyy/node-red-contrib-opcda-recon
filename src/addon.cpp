#ifndef _WIN32_DCOM
#define _WIN32_DCOM
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <node_api.h>

#include <windows.h>
#include <comcat.h>
#include <objbase.h>
#include <ocidl.h>
#include <oleauto.h>

#include <OpcEnum.h>
#include <opccomn.h>
#include <opcda.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

void NapiCheck(napi_env env, napi_status status, const char* operation);
void CallSubscriptionJs(napi_env env, napi_value jsCallback, void* context, void* data);

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { Reset(); }

    T* Get() const { return ptr_; }
    T** Put() {
        Reset();
        return &ptr_;
    }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    void Attach(T* value) {
        Reset();
        ptr_ = value;
    }

    void CopyFrom(T* value) {
        Reset();
        ptr_ = value;
        if (ptr_) {
            ptr_->AddRef();
        }
    }

    void Reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

std::string Narrow(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }
    int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return "<wide-string conversion failed>";
    }
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring Widen(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) {
        throw std::runtime_error("input is not valid UTF-8");
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), length);
    return result;
}

std::wstring HResultText(HRESULT hr) {
    wchar_t* buffer = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD length = FormatMessageW(flags, nullptr, static_cast<DWORD>(hr),
                                  MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                  reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstringstream text;
    text << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
         << static_cast<std::uint32_t>(hr);
    if (length && buffer) {
        std::wstring message(buffer, length);
        while (!message.empty() &&
               (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ')) {
            message.pop_back();
        }
        text << L" (" << message << L")";
    }
    if (buffer) {
        LocalFree(buffer);
    }
    return text.str();
}

void Check(HRESULT hr, const wchar_t* operation) {
    if (FAILED(hr)) {
        std::wstring message(operation);
        message += L" failed: ";
        message += HResultText(hr);
        throw std::runtime_error(Narrow(message));
    }
}

std::wstring GuidText(REFGUID guid) {
    wchar_t buffer[64]{};
    StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer)));
    return buffer;
}

std::wstring FileTimeText(const FILETIME& fileTime) {
    if (fileTime.dwLowDateTime == 0 && fileTime.dwHighDateTime == 0) {
        return L"";
    }
    SYSTEMTIME utc{};
    if (!FileTimeToSystemTime(&fileTime, &utc)) {
        return L"";
    }
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
               utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute,
               utc.wSecond, utc.wMilliseconds);
    return buffer;
}

std::wstring VariantTypeText(VARTYPE type) {
    if (type & VT_ARRAY) {
        return L"VT_ARRAY|" + VariantTypeText(type & ~VT_ARRAY);
    }
    switch (type) {
    case VT_EMPTY: return L"VT_EMPTY";
    case VT_NULL: return L"VT_NULL";
    case VT_I1: return L"VT_I1";
    case VT_UI1: return L"VT_UI1";
    case VT_I2: return L"VT_I2";
    case VT_UI2: return L"VT_UI2";
    case VT_I4: return L"VT_I4";
    case VT_UI4: return L"VT_UI4";
    case VT_I8: return L"VT_I8";
    case VT_UI8: return L"VT_UI8";
    case VT_INT: return L"VT_INT";
    case VT_UINT: return L"VT_UINT";
    case VT_R4: return L"VT_R4";
    case VT_R8: return L"VT_R8";
    case VT_BOOL: return L"VT_BOOL";
    case VT_BSTR: return L"VT_BSTR";
    case VT_DATE: return L"VT_DATE";
    case VT_ERROR: return L"VT_ERROR";
    default: {
        std::wstringstream stream;
        stream << L"VARTYPE(" << static_cast<unsigned>(type) << L")";
        return stream.str();
    }
    }
}

std::wstring QualityText(WORD quality) {
    std::wstring major;
    switch (quality & OPC_QUALITY_MASK) {
    case OPC_QUALITY_GOOD: major = L"Good"; break;
    case OPC_QUALITY_UNCERTAIN: major = L"Uncertain"; break;
    default: major = L"Bad"; break;
    }
    std::wstringstream stream;
    stream << major << L" (0x" << std::hex << std::uppercase << std::setw(4)
           << std::setfill(L'0') << quality << L")";
    return stream.str();
}

std::wstring ServerStateText(OPCSERVERSTATE state) {
    switch (state) {
    case OPC_STATUS_RUNNING: return L"RUNNING";
    case OPC_STATUS_FAILED: return L"FAILED";
    case OPC_STATUS_NOCONFIG: return L"NO_CONFIG";
    case OPC_STATUS_SUSPENDED: return L"SUSPENDED";
    case OPC_STATUS_TEST: return L"TEST";
    case OPC_STATUS_COMM_FAULT: return L"COMM_FAULT";
    default: return L"UNKNOWN";
    }
}

struct Connection {
    std::wstring host;
    std::wstring domain;
    std::wstring username;
    std::wstring password;

    bool HasExplicitAuth() const {
        return !username.empty() || !domain.empty() || !password.empty();
    }

    COAUTHIDENTITY Identity() {
        COAUTHIDENTITY identity{};
        identity.User = username.empty() ? nullptr : reinterpret_cast<USHORT*>(username.data());
        identity.UserLength = static_cast<ULONG>(username.size());
        identity.Domain = domain.empty() ? nullptr : reinterpret_cast<USHORT*>(domain.data());
        identity.DomainLength = static_cast<ULONG>(domain.size());
        identity.Password = password.empty() ? nullptr : reinterpret_cast<USHORT*>(password.data());
        identity.PasswordLength = static_cast<ULONG>(password.size());
        identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
        return identity;
    }
};

COAUTHINFO MakeAuthInfo(COAUTHIDENTITY* identity) {
    COAUTHINFO auth{};
    auth.dwAuthnSvc = RPC_C_AUTHN_WINNT;
    auth.dwAuthzSvc = RPC_C_AUTHZ_NONE;
    auth.pwszServerPrincName = nullptr;
    auth.dwAuthnLevel = RPC_C_AUTHN_LEVEL_PKT_PRIVACY;
    auth.dwImpersonationLevel = RPC_C_IMP_LEVEL_IMPERSONATE;
    auth.pAuthIdentityData = identity;
    auth.dwCapabilities = EOAC_NONE;
    return auth;
}

HRESULT SetProxyBlanket(IUnknown* proxy, COAUTHIDENTITY* identity) {
    return CoSetProxyBlanket(proxy, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                             RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_IMP_LEVEL_IMPERSONATE,
                             identity, EOAC_NONE);
}

HRESULT ApplyProxyBlanket(IUnknown* proxy, Connection& connection) {
    if (!proxy || !connection.HasExplicitAuth()) {
        return S_OK;
    }
    COAUTHIDENTITY identity = connection.Identity();
    HRESULT hr = SetProxyBlanket(proxy, &identity);
    if (FAILED(hr)) {
        return hr;
    }
    ComPtr<IUnknown> unknown;
    hr = proxy->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(unknown.Put()));
    if (FAILED(hr)) {
        return hr;
    }
    if (unknown.Get() != proxy) {
        hr = SetProxyBlanket(unknown.Get(), &identity);
    }
    return hr;
}

template <typename T>
HRESULT QueryRemoteInterface(IUnknown* source, REFIID iid, Connection& connection, T** output) {
    if (!source || !output) {
        return E_POINTER;
    }
    *output = nullptr;
    HRESULT hr = source->QueryInterface(iid, reinterpret_cast<void**>(output));
    if (FAILED(hr)) {
        return hr;
    }
    hr = ApplyProxyBlanket(*output, connection);
    if (FAILED(hr)) {
        (*output)->Release();
        *output = nullptr;
    }
    return hr;
}

template <typename T>
HRESULT RemoteCreate(Connection& connection, REFCLSID clsid, REFIID iid, T** output) {
    if (!output) {
        return E_POINTER;
    }
    *output = nullptr;
    COAUTHIDENTITY identity{};
    COAUTHINFO auth{};
    COSERVERINFO serverInfo{};
    serverInfo.pwszName = const_cast<LPWSTR>(connection.host.c_str());
    if (connection.HasExplicitAuth()) {
        identity = connection.Identity();
        auth = MakeAuthInfo(&identity);
        serverInfo.pAuthInfo = &auth;
    }
    MULTI_QI query{};
    query.pIID = &iid;
    HRESULT hr = CoCreateInstanceEx(clsid, nullptr, CLSCTX_REMOTE_SERVER | CLSCTX_LOCAL_SERVER,
                                    &serverInfo, 1, &query);
    if (FAILED(hr)) {
        return hr;
    }
    if (FAILED(query.hr)) {
        return query.hr;
    }
    *output = static_cast<T*>(query.pItf);
    hr = ApplyProxyBlanket(*output, connection);
    if (FAILED(hr)) {
        (*output)->Release();
        *output = nullptr;
    }
    return hr;
}

class ComRuntime {
public:
    ComRuntime() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Check(hr, L"CoInitializeEx");
        initialized_ = true;
        hr = CoInitializeSecurity(nullptr, -1, nullptr, nullptr,
                                  RPC_C_AUTHN_LEVEL_NONE,
                                  RPC_C_IMP_LEVEL_IDENTIFY,
                                  nullptr, EOAC_NONE, nullptr);
        if (FAILED(hr) && hr != RPC_E_TOO_LATE) {
            Check(hr, L"CoInitializeSecurity");
        }
    }

    ~ComRuntime() {
        if (initialized_) {
            CoUninitialize();
        }
    }

private:
    bool initialized_ = false;
};

enum class ValueKind {
    Empty,
    Bool,
    Int64,
    UInt64,
    Double,
    String
};

struct ValueData {
    ValueKind kind = ValueKind::Empty;
    std::wstring variantType;
    bool boolValue = false;
    std::int64_t intValue = 0;
    std::uint64_t uintValue = 0;
    double doubleValue = 0;
    std::wstring stringValue;
};

ValueData ValueFromVariant(const VARIANT& value) {
    ValueData result;
    result.variantType = VariantTypeText(value.vt);
    switch (value.vt) {
    case VT_EMPTY:
    case VT_NULL:
        result.kind = ValueKind::Empty;
        break;
    case VT_BOOL:
        result.kind = ValueKind::Bool;
        result.boolValue = value.boolVal == VARIANT_TRUE;
        break;
    case VT_I1:
        result.kind = ValueKind::Int64;
        result.intValue = value.cVal;
        break;
    case VT_I2:
        result.kind = ValueKind::Int64;
        result.intValue = value.iVal;
        break;
    case VT_I4:
    case VT_INT:
        result.kind = ValueKind::Int64;
        result.intValue = value.lVal;
        break;
    case VT_I8:
        result.kind = ValueKind::Int64;
        result.intValue = value.llVal;
        break;
    case VT_UI1:
        result.kind = ValueKind::UInt64;
        result.uintValue = value.bVal;
        break;
    case VT_UI2:
        result.kind = ValueKind::UInt64;
        result.uintValue = value.uiVal;
        break;
    case VT_UI4:
    case VT_UINT:
        result.kind = ValueKind::UInt64;
        result.uintValue = value.ulVal;
        break;
    case VT_UI8:
        result.kind = ValueKind::UInt64;
        result.uintValue = value.ullVal;
        break;
    case VT_R4:
        result.kind = ValueKind::Double;
        result.doubleValue = value.fltVal;
        break;
    case VT_R8:
        result.kind = ValueKind::Double;
        result.doubleValue = value.dblVal;
        break;
    case VT_BSTR:
        result.kind = ValueKind::String;
        result.stringValue = value.bstrVal ? std::wstring(value.bstrVal, SysStringLen(value.bstrVal)) : L"";
        break;
    default:
        result.kind = ValueKind::String;
        result.stringValue = L"<unprintable>";
        break;
    }
    return result;
}

VARIANT VariantFromWriteValue(const std::wstring& type, const ValueData& input) {
    VARIANT value{};
    VariantInit(&value);
    auto numeric = [&]() -> double {
        if (input.kind == ValueKind::Double) return input.doubleValue;
        if (input.kind == ValueKind::Int64) return static_cast<double>(input.intValue);
        if (input.kind == ValueKind::UInt64) return static_cast<double>(input.uintValue);
        if (input.kind == ValueKind::Bool) return input.boolValue ? 1.0 : 0.0;
        if (input.kind == ValueKind::String) return std::stod(input.stringValue);
        return 0.0;
    };

    if (type == L"bool") {
        value.vt = VT_BOOL;
        value.boolVal = input.kind == ValueKind::Bool
            ? (input.boolValue ? VARIANT_TRUE : VARIANT_FALSE)
            : (numeric() != 0 ? VARIANT_TRUE : VARIANT_FALSE);
    } else if (type == L"i2") {
        value.vt = VT_I2;
        value.iVal = static_cast<SHORT>(numeric());
    } else if (type == L"i4") {
        value.vt = VT_I4;
        value.lVal = static_cast<LONG>(numeric());
    } else if (type == L"ui2") {
        value.vt = VT_UI2;
        value.uiVal = static_cast<USHORT>(numeric());
    } else if (type == L"ui4") {
        value.vt = VT_UI4;
        value.ulVal = static_cast<ULONG>(numeric());
    } else if (type == L"r4") {
        value.vt = VT_R4;
        value.fltVal = static_cast<float>(numeric());
    } else if (type == L"r8") {
        value.vt = VT_R8;
        value.dblVal = numeric();
    } else if (type == L"string") {
        value.vt = VT_BSTR;
        value.bstrVal = SysAllocStringLen(input.stringValue.data(), static_cast<UINT>(input.stringValue.size()));
        if (!value.bstrVal) {
            throw std::bad_alloc();
        }
    } else {
        throw std::runtime_error("unsupported write type");
    }
    return value;
}

class OpcCallback final : public IOPCDataCallback, public IOPCShutdown {
public:
    OpcCallback() {
        event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event_) {
            throw std::runtime_error("CreateEventW failed");
        }
        VariantInit(&value_);
    }

    ~OpcCallback() {
        VariantClear(&value_);
        if (event_) {
            CloseHandle(event_);
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IOPCDataCallback) {
            *object = static_cast<IOPCDataCallback*>(this);
        } else if (iid == IID_IOPCShutdown) {
            *object = static_cast<IOPCShutdown*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++references_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --references_;
        if (!remaining) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnDataChange(
        DWORD, OPCHANDLE, HRESULT, HRESULT, DWORD, OPCHANDLE*, VARIANT*,
        WORD*, FILETIME*, HRESULT*) override {
        SetEvent(event_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnReadComplete(
        DWORD, OPCHANDLE, HRESULT, HRESULT, DWORD count, OPCHANDLE*,
        VARIANT* values, WORD* qualities, FILETIME* timestamps, HRESULT* errors) override {
        std::lock_guard<std::mutex> lock(mutex_);
        readCompleted_ = true;
        itemError_ = count && errors ? errors[0] : E_UNEXPECTED;
        quality_ = count && qualities ? qualities[0] : 0;
        timestamp_ = count && timestamps ? timestamps[0] : FILETIME{};
        VariantClear(&value_);
        if (count && values) {
            VariantCopy(&value_, &values[0]);
        }
        SetEvent(event_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnWriteComplete(
        DWORD, OPCHANDLE, HRESULT masterError, DWORD count, OPCHANDLE*, HRESULT* errors) override {
        std::lock_guard<std::mutex> lock(mutex_);
        writeCompleted_ = true;
        itemError_ = count && errors ? errors[0] : masterError;
        SetEvent(event_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnCancelComplete(DWORD, OPCHANDLE) override {
        SetEvent(event_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ShutdownRequest(LPCWSTR) override {
        SetEvent(event_);
        return S_OK;
    }

    DWORD Wait(DWORD milliseconds) const {
        return WaitForSingleObject(event_, milliseconds);
    }

    bool ReadCompleted() const { return readCompleted_; }
    bool WriteCompleted() const { return writeCompleted_; }
    HRESULT ItemError() const { return itemError_; }
    WORD Quality() const { return quality_; }
    FILETIME Timestamp() const { return timestamp_; }
    ValueData Value() const { return ValueFromVariant(value_); }

private:
    std::atomic<ULONG> references_{1};
    HANDLE event_ = nullptr;
    mutable std::mutex mutex_;
    bool readCompleted_ = false;
    bool writeCompleted_ = false;
    HRESULT itemError_ = S_OK;
    WORD quality_ = 0;
    FILETIME timestamp_{};
    VARIANT value_{};
};

struct SubscriptionEvent {
    std::wstring type;
    std::wstring host;
    std::wstring progId;
    std::wstring itemId;
    ValueData value;
    std::wstring quality;
    WORD qualityRaw = 0;
    std::wstring timestamp;
    std::wstring error;
    std::wstring message;
    bool success = true;
    DWORD revisedUpdateRate = 0;
    DWORD itemCount = 0;
};

class SubscriptionSink final : public IOPCDataCallback, public IOPCShutdown {
public:
    SubscriptionSink(napi_threadsafe_function tsfn,
                     std::wstring host,
                     std::wstring progId,
                     std::vector<std::wstring> itemIds,
                     DWORD revisedUpdateRate)
        : tsfn_(tsfn),
          host_(std::move(host)),
          progId_(std::move(progId)),
          itemIds_(std::move(itemIds)),
          revisedUpdateRate_(revisedUpdateRate) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IOPCDataCallback) {
            *object = static_cast<IOPCDataCallback*>(this);
        } else if (iid == IID_IOPCShutdown) {
            *object = static_cast<IOPCShutdown*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++references_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --references_;
        if (!remaining) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnDataChange(
        DWORD, OPCHANDLE, HRESULT, HRESULT masterError, DWORD count, OPCHANDLE* clientItems,
        VARIANT* values, WORD* qualities, FILETIME* timestamps, HRESULT* errors) override {
        for (DWORD index = 0; index < count; ++index) {
            auto* event = new SubscriptionEvent();
            event->type = L"data";
            event->host = host_;
            event->progId = progId_;
            event->revisedUpdateRate = revisedUpdateRate_;
            event->itemCount = static_cast<DWORD>(itemIds_.size());

            OPCHANDLE clientHandle = clientItems ? clientItems[index] : 0;
            if (clientHandle >= 1 && static_cast<std::size_t>(clientHandle) <= itemIds_.size()) {
                event->itemId = itemIds_[static_cast<std::size_t>(clientHandle - 1)];
            }

            HRESULT itemError = errors ? errors[index] : masterError;
            event->success = SUCCEEDED(itemError);
            event->error = HResultText(itemError);
            if (values) {
                event->value = ValueFromVariant(values[index]);
            }
            if (qualities) {
                event->qualityRaw = qualities[index];
                event->quality = QualityText(qualities[index]);
            }
            if (timestamps) {
                event->timestamp = FileTimeText(timestamps[index]);
            }
            Send(event);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnReadComplete(
        DWORD, OPCHANDLE, HRESULT, HRESULT, DWORD, OPCHANDLE*, VARIANT*, WORD*, FILETIME*, HRESULT*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnWriteComplete(DWORD, OPCHANDLE, HRESULT, DWORD, OPCHANDLE*, HRESULT*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnCancelComplete(DWORD, OPCHANDLE) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ShutdownRequest(LPCWSTR reason) override {
        auto* event = new SubscriptionEvent();
        event->type = L"shutdown";
        event->host = host_;
        event->progId = progId_;
        event->success = false;
        event->message = reason ? reason : L"OPC server requested shutdown";
        event->revisedUpdateRate = revisedUpdateRate_;
        event->itemCount = static_cast<DWORD>(itemIds_.size());
        Send(event);
        return S_OK;
    }

private:
    void Send(SubscriptionEvent* event) {
        napi_status status = napi_call_threadsafe_function(tsfn_, event, napi_tsfn_nonblocking);
        if (status != napi_ok) {
            delete event;
        }
    }

    std::atomic<ULONG> references_{1};
    napi_threadsafe_function tsfn_ = nullptr;
    std::wstring host_;
    std::wstring progId_;
    std::vector<std::wstring> itemIds_;
    DWORD revisedUpdateRate_ = 0;
};

class AdviseConnection {
public:
    ~AdviseConnection() { Disconnect(); }

    HRESULT Connect(IUnknown* source, REFIID callbackInterface, IUnknown* sink, Connection& connection) {
        Disconnect();
        if (!source || !sink) {
            return E_POINTER;
        }
        ComPtr<IConnectionPointContainer> container;
        HRESULT hr = QueryRemoteInterface(source, IID_IConnectionPointContainer, connection, container.Put());
        if (FAILED(hr)) {
            return hr;
        }
        hr = container->FindConnectionPoint(callbackInterface, point_.Put());
        if (FAILED(hr)) {
            return hr;
        }
        hr = ApplyProxyBlanket(point_.Get(), connection);
        if (FAILED(hr)) {
            point_.Reset();
            return hr;
        }
        hr = point_->Advise(sink, &cookie_);
        if (FAILED(hr) && connection.HasExplicitAuth()) {
            HRESULT original = hr;
            HRESULT fallback = SetProxyBlanket(point_.Get(), nullptr);
            if (SUCCEEDED(fallback)) {
                HRESULT retry = point_->Advise(sink, &cookie_);
                if (SUCCEEDED(retry)) {
                    return retry;
                }
                hr = original;
            }
        }
        if (FAILED(hr)) {
            point_.Reset();
        }
        return hr;
    }

    void Disconnect() {
        if (point_ && cookie_) {
            point_->Unadvise(cookie_);
        }
        cookie_ = 0;
        point_.Reset();
    }

private:
    ComPtr<IConnectionPoint> point_;
    DWORD cookie_ = 0;
};

class OpcSession {
public:
    explicit OpcSession(Connection& connection) : connection_(connection) {}

    IOPCServerList* ServerList() {
        if (!serverList_) {
            Check(RemoteCreate(connection_, CLSID_OpcServerList, IID_IOPCServerList, serverList_.Put()),
                  L"Remote activation of OPCEnum");
        }
        return serverList_.Get();
    }

    IOPCServer* Server(const std::wstring& progId) {
        if (!server_) {
            CLSID serverClass{};
            Check(ServerList()->CLSIDFromProgID(progId.c_str(), &serverClass),
                  L"IOPCServerList::CLSIDFromProgID");
            serverClsid_ = serverClass;
            Check(RemoteCreate(connection_, serverClass, IID_IOPCServer, server_.Put()),
                  L"Remote OPC server activation");
        }
        return server_.Get();
    }

    const CLSID& ServerClsid() const { return serverClsid_; }
    HRESULT Blanket(IUnknown* proxy) { return ApplyProxyBlanket(proxy, connection_); }

private:
    Connection& connection_;
    CLSID serverClsid_{};
    ComPtr<IOPCServerList> serverList_;
    ComPtr<IOPCServer> server_;
};

class OpcGroup {
public:
    OpcGroup(IOPCServer* server, const std::wstring& itemId, Connection& connection, DWORD requestedUpdateRate = 1000)
        : itemId_(itemId), connection_(connection) {
        server_.CopyFrom(server);
        LPUNKNOWN groupUnknown = nullptr;
        DWORD revised = 0;
        Check(server_->AddGroup(L"NodeRedOpcDaReconGroup", TRUE, requestedUpdateRate, kClientGroupHandle,
                                nullptr, nullptr, LOCALE_SYSTEM_DEFAULT, &serverGroupHandle_,
                                &revised, IID_IUnknown, &groupUnknown),
              L"IOPCServer::AddGroup");
        revisedUpdateRate_ = revised;
        groupUnknown_.Attach(groupUnknown);
        Check(ApplyProxyBlanket(groupUnknown_.Get(), connection_), L"CoSetProxyBlanket(group)");
        Check(QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCItemMgt, connection_, itemMgt_.Put()),
              L"QueryInterface(IOPCItemMgt)");

        OPCITEMDEF definition{};
        definition.szAccessPath = const_cast<LPWSTR>(L"");
        definition.szItemID = const_cast<LPWSTR>(itemId_.c_str());
        definition.bActive = TRUE;
        definition.hClient = kClientItemHandle;
        definition.vtRequestedDataType = VT_EMPTY;

        OPCITEMRESULT* results = nullptr;
        HRESULT* errors = nullptr;
        HRESULT hr = itemMgt_->AddItems(1, &definition, &results, &errors);
        Check(hr, L"IOPCItemMgt::AddItems");
        HRESULT itemError = errors ? errors[0] : E_UNEXPECTED;
        if (FAILED(itemError)) {
            if (results) {
                if (results[0].pBlob) {
                    CoTaskMemFree(results[0].pBlob);
                }
                CoTaskMemFree(results);
            }
            CoTaskMemFree(errors);
            Check(itemError, L"AddItems item result");
        }
        serverItemHandle_ = results[0].hServer;
        canonicalType_ = results[0].vtCanonicalDataType;
        accessRights_ = results[0].dwAccessRights;
        if (results[0].pBlob) {
            CoTaskMemFree(results[0].pBlob);
        }
        CoTaskMemFree(results);
        CoTaskMemFree(errors);
        itemAdded_ = true;
    }

    ~OpcGroup() {
        callbackConnection_.Disconnect();
        if (itemAdded_ && itemMgt_) {
            HRESULT* errors = nullptr;
            itemMgt_->RemoveItems(1, &serverItemHandle_, &errors);
            CoTaskMemFree(errors);
        }
        itemMgt_.Reset();
        groupUnknown_.Reset();
        if (server_ && serverGroupHandle_) {
            server_->RemoveGroup(serverGroupHandle_, TRUE);
        }
    }

    OPCHANDLE ServerItemHandle() const { return serverItemHandle_; }
    DWORD AccessRights() const { return accessRights_; }
    VARTYPE CanonicalType() const { return canonicalType_; }
    DWORD RevisedUpdateRate() const { return revisedUpdateRate_; }

    HRESULT GetSync(ComPtr<IOPCSyncIO>& output) {
        return QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCSyncIO, connection_, output.Put());
    }

    HRESULT GetAsync(ComPtr<IOPCAsyncIO2>& output) {
        return QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCAsyncIO2, connection_, output.Put());
    }

    HRESULT Advise(OpcCallback* callback) {
        return callbackConnection_.Connect(groupUnknown_.Get(), IID_IOPCDataCallback,
                                           static_cast<IOPCDataCallback*>(callback), connection_);
    }

private:
    static constexpr OPCHANDLE kClientGroupHandle = 1;
    static constexpr OPCHANDLE kClientItemHandle = 1;

    std::wstring itemId_;
    Connection& connection_;
    ComPtr<IOPCServer> server_;
    ComPtr<IUnknown> groupUnknown_;
    ComPtr<IOPCItemMgt> itemMgt_;
    AdviseConnection callbackConnection_;
    OPCHANDLE serverGroupHandle_ = 0;
    OPCHANDLE serverItemHandle_ = 0;
    DWORD revisedUpdateRate_ = 0;
    DWORD accessRights_ = 0;
    VARTYPE canonicalType_ = VT_EMPTY;
    bool itemAdded_ = false;
};

class OpcBatchReadGroup {
public:
    struct Item {
        std::wstring itemId;
        OPCHANDLE clientHandle = 0;
        OPCHANDLE serverHandle = 0;
        VARTYPE canonicalType = VT_EMPTY;
        DWORD accessRights = 0;
        HRESULT addError = E_UNEXPECTED;
        bool added = false;
    };

    OpcBatchReadGroup(IOPCServer* server,
                      const std::vector<std::wstring>& itemIds,
                      Connection& connection,
                      DWORD requestedUpdateRate = 1000)
        : connection_(connection) {
        if (itemIds.empty()) {
            throw std::runtime_error("itemIds must contain at least one item");
        }

        server_.CopyFrom(server);
        LPUNKNOWN groupUnknown = nullptr;
        DWORD revised = 0;
        std::wstringstream groupName;
        groupName << L"NodeRedOpcDaReconBatchRead-"
                  << GetCurrentThreadId() << L"-" << GetTickCount64();
        Check(server_->AddGroup(groupName.str().c_str(), TRUE, requestedUpdateRate,
                                kClientGroupHandle, nullptr, nullptr, LOCALE_SYSTEM_DEFAULT,
                                &serverGroupHandle_, &revised, IID_IUnknown, &groupUnknown),
              L"IOPCServer::AddGroup(batch read)");
        revisedUpdateRate_ = revised;
        groupUnknown_.Attach(groupUnknown);
        Check(ApplyProxyBlanket(groupUnknown_.Get(), connection_), L"CoSetProxyBlanket(batch read group)");
        Check(QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCItemMgt, connection_, itemMgt_.Put()),
              L"QueryInterface(IOPCItemMgt batch read)");

        std::vector<OPCITEMDEF> definitions(itemIds.size());
        for (std::size_t index = 0; index < itemIds.size(); ++index) {
            definitions[index].szAccessPath = const_cast<LPWSTR>(L"");
            definitions[index].szItemID = const_cast<LPWSTR>(itemIds[index].c_str());
            definitions[index].bActive = TRUE;
            definitions[index].hClient = static_cast<OPCHANDLE>(index + 1);
            definitions[index].vtRequestedDataType = VT_EMPTY;
        }

        OPCITEMRESULT* results = nullptr;
        HRESULT* errors = nullptr;
        HRESULT hr = itemMgt_->AddItems(static_cast<DWORD>(definitions.size()),
                                        definitions.data(), &results, &errors);
        Check(hr, L"IOPCItemMgt::AddItems(batch read)");

        items_.reserve(itemIds.size());
        for (std::size_t index = 0; index < itemIds.size(); ++index) {
            Item item;
            item.itemId = itemIds[index];
            item.clientHandle = static_cast<OPCHANDLE>(index + 1);
            item.addError = errors ? errors[index] : E_UNEXPECTED;
            if (SUCCEEDED(item.addError) && results) {
                item.serverHandle = results[index].hServer;
                item.canonicalType = results[index].vtCanonicalDataType;
                item.accessRights = results[index].dwAccessRights;
                item.added = true;
            }
            items_.push_back(std::move(item));
        }

        FreeAddItemResults(results, errors, itemIds.size());
    }

    ~OpcBatchReadGroup() {
        if (!items_.empty() && itemMgt_) {
            std::vector<OPCHANDLE> handles;
            handles.reserve(items_.size());
            for (const auto& item : items_) {
                if (item.added) {
                    handles.push_back(item.serverHandle);
                }
            }
            if (!handles.empty()) {
                HRESULT* errors = nullptr;
                itemMgt_->RemoveItems(static_cast<DWORD>(handles.size()), handles.data(), &errors);
                CoTaskMemFree(errors);
            }
        }
        itemMgt_.Reset();
        groupUnknown_.Reset();
        if (server_ && serverGroupHandle_) {
            server_->RemoveGroup(serverGroupHandle_, TRUE);
        }
    }

    const std::vector<Item>& Items() const { return items_; }
    DWORD RevisedUpdateRate() const { return revisedUpdateRate_; }

    HRESULT GetSync(ComPtr<IOPCSyncIO>& output) {
        return QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCSyncIO, connection_, output.Put());
    }

private:
    static void FreeAddItemResults(OPCITEMRESULT* results, HRESULT* errors, std::size_t count) {
        if (results) {
            for (std::size_t index = 0; index < count; ++index) {
                CoTaskMemFree(results[index].pBlob);
            }
            CoTaskMemFree(results);
        }
        CoTaskMemFree(errors);
    }

    static constexpr OPCHANDLE kClientGroupHandle = 200;

    Connection& connection_;
    ComPtr<IOPCServer> server_;
    ComPtr<IUnknown> groupUnknown_;
    ComPtr<IOPCItemMgt> itemMgt_;
    OPCHANDLE serverGroupHandle_ = 0;
    DWORD revisedUpdateRate_ = 0;
    std::vector<Item> items_;
};

class OpcSubscriptionGroup {
public:
    OpcSubscriptionGroup(IOPCServer* server,
                         const std::vector<std::wstring>& itemIds,
                         Connection& connection,
                         DWORD requestedUpdateRate)
        : connection_(connection) {
        if (itemIds.empty()) {
            throw std::runtime_error("itemIds must contain at least one item");
        }

        server_.CopyFrom(server);
        LPUNKNOWN groupUnknown = nullptr;
        DWORD revised = 0;
        Check(server_->AddGroup(L"NodeRedOpcDaReconSubscription", TRUE, requestedUpdateRate,
                                kClientGroupHandle, nullptr, nullptr, LOCALE_SYSTEM_DEFAULT,
                                &serverGroupHandle_, &revised, IID_IUnknown, &groupUnknown),
              L"IOPCServer::AddGroup(subscription)");
        revisedUpdateRate_ = revised;
        groupUnknown_.Attach(groupUnknown);
        Check(ApplyProxyBlanket(groupUnknown_.Get(), connection_), L"CoSetProxyBlanket(subscription group)");
        Check(QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCItemMgt, connection_, itemMgt_.Put()),
              L"QueryInterface(IOPCItemMgt)");

        std::vector<OPCITEMDEF> definitions(itemIds.size());
        for (std::size_t index = 0; index < itemIds.size(); ++index) {
            definitions[index].szAccessPath = const_cast<LPWSTR>(L"");
            definitions[index].szItemID = const_cast<LPWSTR>(itemIds[index].c_str());
            definitions[index].bActive = TRUE;
            definitions[index].hClient = static_cast<OPCHANDLE>(index + 1);
            definitions[index].vtRequestedDataType = VT_EMPTY;
        }

        OPCITEMRESULT* results = nullptr;
        HRESULT* errors = nullptr;
        HRESULT hr = itemMgt_->AddItems(static_cast<DWORD>(definitions.size()),
                                        definitions.data(), &results, &errors);
        Check(hr, L"IOPCItemMgt::AddItems(subscription)");

        std::wstring failure;
        std::vector<OPCHANDLE> successfulHandles;
        for (std::size_t index = 0; index < itemIds.size(); ++index) {
            HRESULT itemError = errors ? errors[index] : E_UNEXPECTED;
            if (SUCCEEDED(itemError) && results) {
                successfulHandles.push_back(results[index].hServer);
            } else if (failure.empty()) {
                failure = L"AddItems failed for ";
                failure += itemIds[index];
                failure += L": ";
                failure += HResultText(itemError);
            }
        }

        if (!failure.empty()) {
            if (!successfulHandles.empty()) {
                HRESULT* removeErrors = nullptr;
                itemMgt_->RemoveItems(static_cast<DWORD>(successfulHandles.size()),
                                      successfulHandles.data(), &removeErrors);
                CoTaskMemFree(removeErrors);
            }
            FreeItemResults(results, errors, itemIds.size());
            throw std::runtime_error(Narrow(failure));
        }

        items_.reserve(itemIds.size());
        for (std::size_t index = 0; index < itemIds.size(); ++index) {
            SubscriptionItem item;
            item.itemId = itemIds[index];
            item.clientHandle = static_cast<OPCHANDLE>(index + 1);
            item.serverHandle = results[index].hServer;
            item.canonicalType = results[index].vtCanonicalDataType;
            item.accessRights = results[index].dwAccessRights;
            items_.push_back(std::move(item));
        }
        FreeItemResults(results, errors, itemIds.size());
    }

    ~OpcSubscriptionGroup() {
        callbackConnection_.Disconnect();
        if (!items_.empty() && itemMgt_) {
            std::vector<OPCHANDLE> handles;
            handles.reserve(items_.size());
            for (const auto& item : items_) {
                handles.push_back(item.serverHandle);
            }
            HRESULT* errors = nullptr;
            itemMgt_->RemoveItems(static_cast<DWORD>(handles.size()), handles.data(), &errors);
            CoTaskMemFree(errors);
        }
        itemMgt_.Reset();
        groupUnknown_.Reset();
        if (server_ && serverGroupHandle_) {
            server_->RemoveGroup(serverGroupHandle_, TRUE);
        }
    }

    DWORD RevisedUpdateRate() const { return revisedUpdateRate_; }

    HRESULT GetAsync(ComPtr<IOPCAsyncIO2>& output) {
        return QueryRemoteInterface(groupUnknown_.Get(), IID_IOPCAsyncIO2, connection_, output.Put());
    }

    HRESULT Advise(IUnknown* sink) {
        return callbackConnection_.Connect(groupUnknown_.Get(), IID_IOPCDataCallback, sink, connection_);
    }

private:
    struct SubscriptionItem {
        std::wstring itemId;
        OPCHANDLE clientHandle = 0;
        OPCHANDLE serverHandle = 0;
        VARTYPE canonicalType = VT_EMPTY;
        DWORD accessRights = 0;
    };

    static void FreeItemResults(OPCITEMRESULT* results, HRESULT* errors, std::size_t count) {
        if (results) {
            for (std::size_t index = 0; index < count; ++index) {
                CoTaskMemFree(results[index].pBlob);
            }
            CoTaskMemFree(results);
        }
        CoTaskMemFree(errors);
    }

    static constexpr OPCHANDLE kClientGroupHandle = 100;

    Connection& connection_;
    ComPtr<IOPCServer> server_;
    ComPtr<IUnknown> groupUnknown_;
    ComPtr<IOPCItemMgt> itemMgt_;
    AdviseConnection callbackConnection_;
    OPCHANDLE serverGroupHandle_ = 0;
    DWORD revisedUpdateRate_ = 0;
    std::vector<SubscriptionItem> items_;
};

struct ServerInfo {
    std::wstring clsid;
    std::wstring progId;
    std::wstring userType;
    std::vector<std::wstring> categories;
};

struct StatusInfo {
    std::wstring progId;
    std::wstring clsid;
    std::wstring state;
    std::wstring vendor;
    int major = 0;
    int minor = 0;
    int build = 0;
    DWORD groups = 0;
    DWORD bandwidth = 0;
    std::wstring startTime;
    std::wstring currentTime;
    std::wstring lastUpdateTime;
};

struct BrowseInfo {
    std::wstring namespaceType;
    std::vector<std::wstring> items;
    int limit = 100;
    int page = 1;
    int pageSize = 100;
    int offset = 0;
    bool hasMore = false;
    int nextPage = 0;
    std::wstring filter;
    std::wstring browseMode;
    std::wstring browseModeLabel;
    bool fallback = false;
    std::wstring cacheType;
    int pagesCached = 0;
    int itemsCached = 0;
    int totalCount = -1;
};

struct IoInfo {
    ValueData value;
    std::wstring quality;
    WORD qualityRaw = 0;
    std::wstring timestamp;
    std::wstring canonicalType;
    DWORD accessRights = 0;
    DWORD revisedUpdateRate = 0;
    bool success = false;
};

struct BatchReadItemResult {
    std::wstring itemId;
    ValueData value;
    std::wstring quality;
    WORD qualityRaw = 0;
    std::wstring timestamp;
    std::wstring canonicalType;
    DWORD accessRights = 0;
    std::wstring error;
    bool success = false;
};

struct BatchReadInfo {
    int chunkSize = 500;
    std::vector<BatchReadItemResult> results;
    int successCount = 0;
    int failureCount = 0;
};

enum class Operation {
    Validate,
    Discover,
    Status,
    Browse,
    BrowsePage,
    Read,
    ReadBatch,
    Write
};

struct Work {
    napi_env env = nullptr;
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    Operation operation = Operation::Validate;
    Connection connection;
    std::wstring progId;
    std::wstring itemId;
    std::wstring mode = L"sync";
    std::wstring type;
    ValueData writeValue;
    bool allowWrite = false;
    int limit = 100;
    int page = 1;
    int pageSize = 100;
    std::wstring filter;
    bool refresh = false;
    std::vector<std::wstring> itemIds;
    int chunkSize = 500;

    std::vector<ServerInfo> servers;
    StatusInfo status;
    BrowseInfo browse;
    IoInfo io;
    BatchReadInfo batch;
    std::string error;
};

struct BrowseCacheEntry {
    std::wstring mode;
    std::wstring namespaceType;
    std::map<int, std::vector<std::wstring>> pageItems;
    std::map<int, std::wstring> continuationForPage;
    std::map<int, bool> pageHasMore;
    std::vector<std::wstring> flatItems;
};

std::mutex gBrowseCacheMutex;
std::map<std::wstring, BrowseCacheEntry> gBrowseCache;

std::wstring BrowseCacheIdentity(const Connection& connection,
                                 const std::wstring& progId,
                                 const std::wstring& filter) {
    std::wstringstream key;
    key << connection.host << L"\x1f"
        << connection.domain << L"\x1f"
        << connection.username << L"\x1f"
        << connection.password << L"\x1f"
        << progId << L"\x1f"
        << filter;
    return key.str();
}

std::wstring BrowseContinuationCacheKey(const Connection& connection,
                                        const std::wstring& progId,
                                        const std::wstring& filter,
                                        int pageSize) {
    std::wstringstream key;
    key << BrowseCacheIdentity(connection, progId, filter)
        << L"\x1f" << L"iopcbrowse"
        << L"\x1f" << pageSize;
    return key.str();
}

std::wstring BrowseFlatCacheKey(const Connection& connection,
                                const std::wstring& progId,
                                const std::wstring& filter) {
    std::wstringstream key;
    key << BrowseCacheIdentity(connection, progId, filter)
        << L"\x1f" << L"flat-cache";
    return key.str();
}

void TrimBrowseCacheLocked() {
    constexpr std::size_t kMaxEntries = 32;
    while (gBrowseCache.size() > kMaxEntries) {
        gBrowseCache.erase(gBrowseCache.begin());
    }
}

int PageCount(std::size_t count, int pageSize) {
    if (pageSize <= 0 || count == 0) {
        return 0;
    }
    return static_cast<int>((count + static_cast<std::size_t>(pageSize) - 1) /
                            static_cast<std::size_t>(pageSize));
}

LPWSTR AllocCoTaskString(const std::wstring& value) {
    if (value.empty()) {
        return nullptr;
    }
    const std::size_t bytes = (value.size() + 1) * sizeof(wchar_t);
    auto* buffer = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
    if (!buffer) {
        throw std::bad_alloc();
    }
    std::memcpy(buffer, value.c_str(), bytes);
    return buffer;
}

void FreeItemProperty(OPCITEMPROPERTY& property) {
    CoTaskMemFree(property.szItemID);
    CoTaskMemFree(property.szDescription);
    VariantClear(&property.vValue);
}

void FreeItemProperties(OPCITEMPROPERTIES& properties) {
    if (properties.pItemProperties) {
        for (DWORD index = 0; index < properties.dwNumProperties; ++index) {
            FreeItemProperty(properties.pItemProperties[index]);
        }
        CoTaskMemFree(properties.pItemProperties);
    }
}

void FreeBrowseElements(OPCBROWSEELEMENT* elements, DWORD count) {
    if (!elements) {
        return;
    }
    for (DWORD index = 0; index < count; ++index) {
        CoTaskMemFree(elements[index].szName);
        CoTaskMemFree(elements[index].szItemID);
        FreeItemProperties(elements[index].ItemProperties);
    }
    CoTaskMemFree(elements);
}

void PopulateBrowsePageCacheMetadata(Work& work, const BrowseCacheEntry& entry) {
    work.browse.cacheType = entry.mode == L"flat-cache" ? L"full-list" : L"continuation";
    work.browse.pagesCached = entry.mode == L"flat-cache"
        ? PageCount(entry.flatItems.size(), work.pageSize)
        : static_cast<int>(entry.pageItems.size());
    if (entry.mode == L"flat-cache") {
        work.browse.itemsCached = static_cast<int>(entry.flatItems.size());
        work.browse.totalCount = static_cast<int>(entry.flatItems.size());
    } else {
        std::size_t count = 0;
        for (const auto& page : entry.pageItems) {
            count += page.second.size();
        }
        work.browse.itemsCached = static_cast<int>(count);
        work.browse.totalCount = -1;
    }
}

void Discover(Work& work) {
    ComRuntime runtime;
    OpcSession session(work.connection);
    const struct {
        CATID id;
        const wchar_t* label;
    } categories[] = {
        {CATID_OPCDAServer30, L"DA 3.0"},
        {CATID_OPCDAServer20, L"DA 2.0"},
        {CATID_OPCDAServer10, L"DA 1.0"},
    };

    std::map<std::wstring, std::size_t> indexByClsid;
    for (const auto& category : categories) {
        CATID categoryId = category.id;
        ComPtr<IEnumGUID> enumerator;
        HRESULT hr = session.ServerList()->EnumClassesOfCategories(1, &categoryId, 0, nullptr, enumerator.Put());
        if (hr == S_FALSE || !enumerator) {
            continue;
        }
        Check(hr, L"IOPCServerList::EnumClassesOfCategories");
        Check(session.Blanket(enumerator.Get()), L"CoSetProxyBlanket(server enumerator)");
        for (;;) {
            CLSID clsid{};
            ULONG fetched = 0;
            hr = enumerator->Next(1, &clsid, &fetched);
            if (hr == S_FALSE || fetched == 0) {
                break;
            }
            Check(hr, L"IEnumGUID::Next");
            std::wstring clsidText = GuidText(clsid);
            auto found = indexByClsid.find(clsidText);
            if (found == indexByClsid.end()) {
                ServerInfo info;
                info.clsid = clsidText;
                LPOLESTR progId = nullptr;
                LPOLESTR userType = nullptr;
                HRESULT detailsHr = session.ServerList()->GetClassDetails(clsid, &progId, &userType);
                if (SUCCEEDED(detailsHr)) {
                    info.progId = progId ? progId : L"";
                    info.userType = userType ? userType : L"";
                }
                CoTaskMemFree(progId);
                CoTaskMemFree(userType);
                work.servers.push_back(std::move(info));
                found = indexByClsid.emplace(clsidText, work.servers.size() - 1).first;
            }
            work.servers[found->second].categories.emplace_back(category.label);
        }
    }
}

void Status(Work& work) {
    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);
    OPCSERVERSTATUS* status = nullptr;
    Check(server->GetStatus(&status), L"IOPCServer::GetStatus");
    if (!status) {
        throw std::runtime_error("server returned null status");
    }
    work.status.progId = work.progId;
    work.status.clsid = GuidText(session.ServerClsid());
    work.status.state = ServerStateText(status->dwServerState);
    work.status.vendor = status->szVendorInfo ? status->szVendorInfo : L"";
    work.status.major = status->wMajorVersion;
    work.status.minor = status->wMinorVersion;
    work.status.build = status->wBuildNumber;
    work.status.groups = status->dwGroupCount;
    work.status.bandwidth = status->dwBandWidth;
    work.status.startTime = FileTimeText(status->ftStartTime);
    work.status.currentTime = FileTimeText(status->ftCurrentTime);
    work.status.lastUpdateTime = FileTimeText(status->ftLastUpdateTime);
    CoTaskMemFree(status->szVendorInfo);
    CoTaskMemFree(status);
}

void Browse(Work& work) {
    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);
    ComPtr<IOPCBrowseServerAddressSpace> browser;
    Check(QueryRemoteInterface(server, IID_IOPCBrowseServerAddressSpace, work.connection, browser.Put()),
          L"QueryInterface(IOPCBrowseServerAddressSpace)");
    OPCNAMESPACETYPE namespaceType{};
    Check(browser->QueryOrganization(&namespaceType), L"IOPCBrowseServerAddressSpace::QueryOrganization");
    work.browse.namespaceType = namespaceType == OPC_NS_HIERARCHIAL ? L"hierarchical" : L"flat";
    work.browse.limit = work.limit;

    ComPtr<IEnumString> strings;
    Check(browser->BrowseOPCItemIDs(OPC_FLAT, L"", VT_EMPTY, 0, strings.Put()),
          L"IOPCBrowseServerAddressSpace::BrowseOPCItemIDs");
    Check(session.Blanket(strings.Get()), L"CoSetProxyBlanket(item enumerator)");

    while (static_cast<int>(work.browse.items.size()) < work.limit) {
        LPOLESTR item = nullptr;
        ULONG fetched = 0;
        HRESULT hr = strings->Next(1, &item, &fetched);
        if (hr == S_FALSE || fetched == 0) {
            break;
        }
        Check(hr, L"IEnumString::Next");
        work.browse.items.emplace_back(item ? item : L"");
        CoTaskMemFree(item);
    }
}

bool FillCachedIopcBrowsePage(Work& work, const std::wstring& key) {
    std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
    auto found = gBrowseCache.find(key);
    if (found == gBrowseCache.end() || found->second.mode != L"iopcbrowse") {
        return false;
    }
    auto page = found->second.pageItems.find(work.page);
    if (page == found->second.pageItems.end()) {
        return false;
    }
    work.browse.items = page->second;
    work.browse.namespaceType = found->second.namespaceType;
    work.browse.hasMore = found->second.pageHasMore[work.page];
    work.browse.nextPage = work.browse.hasMore ? work.page + 1 : 0;
    work.browse.browseMode = L"iopcbrowse";
    work.browse.browseModeLabel = L"IOPCBrowse continuation paging";
    work.browse.fallback = false;
    PopulateBrowsePageCacheMetadata(work, found->second);
    return true;
}

bool TryBrowsePageWithIopcBrowse(Work& work, const std::wstring& key) {
    if (FillCachedIopcBrowsePage(work, key)) {
        return true;
    }

    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);

    ComPtr<IOPCBrowse> browser;
    HRESULT interfaceHr = QueryRemoteInterface(server, IID_IOPCBrowse, work.connection, browser.Put());
    if (FAILED(interfaceHr)) {
        return false;
    }

    OPCNAMESPACETYPE namespaceType{};
    std::wstring namespaceText = L"unknown";
    ComPtr<IOPCBrowseServerAddressSpace> addressSpace;
    if (SUCCEEDED(QueryRemoteInterface(server, IID_IOPCBrowseServerAddressSpace,
                                       work.connection, addressSpace.Put()))) {
        if (SUCCEEDED(addressSpace->QueryOrganization(&namespaceType))) {
            namespaceText = namespaceType == OPC_NS_HIERARCHIAL ? L"hierarchical" : L"flat";
        }
    }

    int startPage = 1;
    std::wstring continuationToken;
    {
        std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
        BrowseCacheEntry& entry = gBrowseCache[key];
        if (entry.mode.empty()) {
            entry.mode = L"iopcbrowse";
            entry.namespaceType = namespaceText;
            entry.continuationForPage[1] = L"";
            TrimBrowseCacheLocked();
        }
        if (entry.mode != L"iopcbrowse") {
            return false;
        }
        auto cached = entry.pageItems.find(work.page);
        if (cached != entry.pageItems.end()) {
            work.browse.items = cached->second;
            work.browse.namespaceType = entry.namespaceType;
            work.browse.hasMore = entry.pageHasMore[work.page];
            work.browse.nextPage = work.browse.hasMore ? work.page + 1 : 0;
            work.browse.browseMode = L"iopcbrowse";
            work.browse.browseModeLabel = L"IOPCBrowse continuation paging";
            work.browse.fallback = false;
            PopulateBrowsePageCacheMetadata(work, entry);
            return true;
        }
        for (const auto& token : entry.continuationForPage) {
            if (token.first <= work.page && token.first >= startPage) {
                startPage = token.first;
                continuationToken = token.second;
            }
        }
    }

    for (int page = startPage; page <= work.page; ++page) {
        LPWSTR continuation = AllocCoTaskString(continuationToken);
        BOOL moreElements = FALSE;
        DWORD count = 0;
        OPCBROWSEELEMENT* elements = nullptr;
        HRESULT hr = browser->Browse(
            const_cast<LPWSTR>(L""),
            &continuation,
            static_cast<DWORD>(work.pageSize),
            OPC_BROWSE_FILTER_ITEMS,
            work.filter.empty() ? const_cast<LPWSTR>(L"") : const_cast<LPWSTR>(work.filter.c_str()),
            const_cast<LPWSTR>(L""),
            FALSE,
            FALSE,
            0,
            nullptr,
            &moreElements,
            &count,
            &elements
        );

        std::wstring nextToken = continuation ? continuation : L"";
        CoTaskMemFree(continuation);

        if (FAILED(hr)) {
            FreeBrowseElements(elements, count);
            return false;
        }

        std::vector<std::wstring> items;
        items.reserve(count);
        for (DWORD index = 0; index < count; ++index) {
            if (elements[index].szItemID && elements[index].szItemID[0]) {
                items.emplace_back(elements[index].szItemID);
            } else if (elements[index].szName) {
                items.emplace_back(elements[index].szName);
            } else {
                items.emplace_back();
            }
        }
        FreeBrowseElements(elements, count);

        {
            std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
            BrowseCacheEntry& entry = gBrowseCache[key];
            entry.mode = L"iopcbrowse";
            entry.namespaceType = namespaceText;
            entry.pageItems[page] = items;
            entry.pageHasMore[page] = moreElements == TRUE;
            if (moreElements && !nextToken.empty()) {
                entry.continuationForPage[page + 1] = nextToken;
            }
            if (page == work.page) {
                work.browse.items = entry.pageItems[page];
                work.browse.namespaceType = entry.namespaceType;
                work.browse.hasMore = entry.pageHasMore[page];
                work.browse.nextPage = work.browse.hasMore ? page + 1 : 0;
                work.browse.browseMode = L"iopcbrowse";
                work.browse.browseModeLabel = L"IOPCBrowse continuation paging";
                work.browse.fallback = false;
                PopulateBrowsePageCacheMetadata(work, entry);
            }
        }

        if (page == work.page) {
            if (work.page == 1 && work.browse.items.empty() && !work.browse.hasMore) {
                std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
                gBrowseCache.erase(key);
                return false;
            }
            return true;
        }
        if (!moreElements) {
            std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
            BrowseCacheEntry& entry = gBrowseCache[key];
            work.browse.items.clear();
            work.browse.namespaceType = entry.namespaceType;
            work.browse.hasMore = false;
            work.browse.nextPage = 0;
            work.browse.browseMode = L"iopcbrowse";
            work.browse.browseModeLabel = L"IOPCBrowse continuation paging";
            work.browse.fallback = false;
            PopulateBrowsePageCacheMetadata(work, entry);
            return true;
        }
        continuationToken = nextToken;
    }

    return true;
}

void BrowsePageWithFlatCache(Work& work, const std::wstring& key) {
    {
        std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
        auto found = gBrowseCache.find(key);
        if (found != gBrowseCache.end() && found->second.mode == L"flat-cache") {
            const BrowseCacheEntry& entry = found->second;
            const std::size_t offset = static_cast<std::size_t>(work.browse.offset);
            const std::size_t pageSize = static_cast<std::size_t>(work.pageSize);
            const std::size_t end = std::min(offset + pageSize, entry.flatItems.size());
            work.browse.items.clear();
            if (offset < entry.flatItems.size()) {
                work.browse.items.assign(entry.flatItems.begin() + offset, entry.flatItems.begin() + end);
            }
            work.browse.namespaceType = entry.namespaceType;
            work.browse.hasMore = end < entry.flatItems.size();
            work.browse.nextPage = work.browse.hasMore ? work.page + 1 : 0;
            work.browse.browseMode = L"flat-cache";
            work.browse.browseModeLabel = L"Flat enumerator cache fallback";
            work.browse.fallback = true;
            PopulateBrowsePageCacheMetadata(work, entry);
            return;
        }
    }

    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);
    ComPtr<IOPCBrowseServerAddressSpace> browser;
    Check(QueryRemoteInterface(server, IID_IOPCBrowseServerAddressSpace, work.connection, browser.Put()),
          L"QueryInterface(IOPCBrowseServerAddressSpace)");
    OPCNAMESPACETYPE namespaceType{};
    Check(browser->QueryOrganization(&namespaceType), L"IOPCBrowseServerAddressSpace::QueryOrganization");
    std::wstring namespaceText = namespaceType == OPC_NS_HIERARCHIAL ? L"hierarchical" : L"flat";

    ComPtr<IEnumString> strings;
    Check(browser->BrowseOPCItemIDs(OPC_FLAT,
                                    work.filter.empty() ? const_cast<LPWSTR>(L"") : const_cast<LPWSTR>(work.filter.c_str()),
                                    VT_EMPTY, 0, strings.Put()),
          L"IOPCBrowseServerAddressSpace::BrowseOPCItemIDs");
    Check(session.Blanket(strings.Get()), L"CoSetProxyBlanket(item enumerator)");

    std::vector<std::wstring> allItems;
    for (;;) {
        LPOLESTR item = nullptr;
        ULONG fetched = 0;
        HRESULT hr = strings->Next(1, &item, &fetched);
        if (hr == S_FALSE || fetched == 0) {
            break;
        }
        Check(hr, L"IEnumString::Next(flat-cache)");
        allItems.emplace_back(item ? item : L"");
        CoTaskMemFree(item);
    }

    {
        std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
        BrowseCacheEntry& entry = gBrowseCache[key];
        entry.mode = L"flat-cache";
        entry.namespaceType = namespaceText;
        entry.flatItems = std::move(allItems);
        entry.pageItems.clear();
        entry.pageHasMore.clear();
        entry.continuationForPage.clear();
        TrimBrowseCacheLocked();

        const std::size_t offset = static_cast<std::size_t>(work.browse.offset);
        const std::size_t pageSize = static_cast<std::size_t>(work.pageSize);
        const std::size_t end = std::min(offset + pageSize, entry.flatItems.size());
        work.browse.items.clear();
        if (offset < entry.flatItems.size()) {
            work.browse.items.assign(entry.flatItems.begin() + offset, entry.flatItems.begin() + end);
        }
        work.browse.namespaceType = entry.namespaceType;
        work.browse.hasMore = end < entry.flatItems.size();
        work.browse.nextPage = work.browse.hasMore ? work.page + 1 : 0;
        work.browse.browseMode = L"flat-cache";
        work.browse.browseModeLabel = L"Flat enumerator cache fallback";
        work.browse.fallback = true;
        PopulateBrowsePageCacheMetadata(work, entry);
    }
}

void BrowsePage(Work& work) {
    work.browse.page = work.page;
    work.browse.pageSize = work.pageSize;
    work.browse.offset = (work.page - 1) * work.pageSize;
    work.browse.limit = work.pageSize;
    work.browse.filter = work.filter;

    std::wstring continuationKey = BrowseContinuationCacheKey(work.connection, work.progId,
                                                              work.filter, work.pageSize);
    std::wstring flatKey = BrowseFlatCacheKey(work.connection, work.progId, work.filter);
    if (work.refresh) {
        std::lock_guard<std::mutex> lock(gBrowseCacheMutex);
        gBrowseCache.erase(continuationKey);
        gBrowseCache.erase(flatKey);
    }

    if (!TryBrowsePageWithIopcBrowse(work, continuationKey)) {
        BrowsePageWithFlatCache(work, flatKey);
    }
}

IoInfo SyncRead(IOPCServer* server, Connection& connection, const std::wstring& itemId) {
    OpcGroup group(server, itemId, connection);
    ComPtr<IOPCSyncIO> sync;
    Check(group.GetSync(sync), L"QueryInterface(IOPCSyncIO)");
    OPCHANDLE handle = group.ServerItemHandle();
    OPCITEMSTATE* values = nullptr;
    HRESULT* errors = nullptr;
    Check(sync->Read(OPC_DS_DEVICE, 1, &handle, &values, &errors), L"IOPCSyncIO::Read");
    HRESULT itemError = errors ? errors[0] : E_UNEXPECTED;
    IoInfo result;
    if (values) {
        result.value = ValueFromVariant(values[0].vDataValue);
        result.qualityRaw = values[0].wQuality;
        result.quality = QualityText(values[0].wQuality);
        result.timestamp = FileTimeText(values[0].ftTimeStamp);
        VariantClear(&values[0].vDataValue);
    }
    CoTaskMemFree(values);
    CoTaskMemFree(errors);
    Check(itemError, L"sync read item result");
    result.canonicalType = VariantTypeText(group.CanonicalType());
    result.accessRights = group.AccessRights();
    result.revisedUpdateRate = group.RevisedUpdateRate();
    result.success = true;
    return result;
}

IoInfo AsyncRead(IOPCServer* server, Connection& connection, const std::wstring& itemId) {
    OpcGroup group(server, itemId, connection);
    auto* callback = new OpcCallback();
    try {
        Check(group.Advise(callback), L"Advise(IOPCDataCallback)");
        ComPtr<IOPCAsyncIO2> async;
        Check(group.GetAsync(async), L"QueryInterface(IOPCAsyncIO2)");
        Check(async->SetEnable(TRUE), L"IOPCAsyncIO2::SetEnable");
        OPCHANDLE handle = group.ServerItemHandle();
        DWORD cancelId = 0;
        HRESULT* errors = nullptr;
        constexpr DWORD transactionId = 1001;
        HRESULT hr = async->Read(1, &handle, transactionId, &cancelId, &errors);
        HRESULT itemError = errors ? errors[0] : E_UNEXPECTED;
        CoTaskMemFree(errors);
        Check(hr, L"IOPCAsyncIO2::Read");
        Check(itemError, L"async read immediate item result");
        DWORD wait = callback->Wait(15000);
        if (wait != WAIT_OBJECT_0 || !callback->ReadCompleted()) {
            throw std::runtime_error("timed out waiting for OnReadComplete");
        }
        Check(callback->ItemError(), L"async read callback item result");
        IoInfo result;
        result.value = callback->Value();
        result.qualityRaw = callback->Quality();
        result.quality = QualityText(callback->Quality());
        result.timestamp = FileTimeText(callback->Timestamp());
        result.canonicalType = VariantTypeText(group.CanonicalType());
        result.accessRights = group.AccessRights();
        result.revisedUpdateRate = group.RevisedUpdateRate();
        result.success = true;
        callback->Release();
        return result;
    } catch (...) {
        callback->Release();
        throw;
    }
}

void Read(Work& work) {
    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);
    work.io = work.mode == L"async"
        ? AsyncRead(server, work.connection, work.itemId)
        : SyncRead(server, work.connection, work.itemId);
}

std::vector<BatchReadItemResult> SyncReadBatchChunk(IOPCServer* server,
                                                    Connection& connection,
                                                    const std::vector<std::wstring>& itemIds) {
    OpcBatchReadGroup group(server, itemIds, connection);
    std::vector<BatchReadItemResult> results;
    results.reserve(itemIds.size());

    std::vector<OPCHANDLE> handles;
    std::vector<std::size_t> resultIndexes;
    handles.reserve(itemIds.size());
    resultIndexes.reserve(itemIds.size());

    const auto& groupItems = group.Items();
    for (const auto& item : groupItems) {
        BatchReadItemResult result;
        result.itemId = item.itemId;
        result.canonicalType = VariantTypeText(item.canonicalType);
        result.accessRights = item.accessRights;
        if (!item.added) {
            result.success = false;
            result.error = HResultText(item.addError);
        }

        const std::size_t resultIndex = results.size();
        results.push_back(std::move(result));
        if (item.added) {
            handles.push_back(item.serverHandle);
            resultIndexes.push_back(resultIndex);
        }
    }

    if (handles.empty()) {
        return results;
    }

    ComPtr<IOPCSyncIO> sync;
    Check(group.GetSync(sync), L"QueryInterface(IOPCSyncIO batch read)");

    const DWORD readCount = static_cast<DWORD>(handles.size());
    OPCITEMSTATE* values = nullptr;
    HRESULT* errors = nullptr;

    auto cleanup = [&]() {
        if (values) {
            for (DWORD index = 0; index < readCount; ++index) {
                VariantClear(&values[index].vDataValue);
            }
            CoTaskMemFree(values);
            values = nullptr;
        }
        CoTaskMemFree(errors);
        errors = nullptr;
    };

    HRESULT hr = sync->Read(OPC_DS_DEVICE, readCount, handles.data(), &values, &errors);
    if (FAILED(hr)) {
        cleanup();
        Check(hr, L"IOPCSyncIO::Read(batch)");
    }

    for (DWORD index = 0; index < readCount; ++index) {
        BatchReadItemResult& result = results[resultIndexes[index]];
        HRESULT itemError = errors ? errors[index] : E_UNEXPECTED;
        result.success = SUCCEEDED(itemError);
        result.error = HResultText(itemError);
        if (result.success) {
            if (values) {
                result.value = ValueFromVariant(values[index].vDataValue);
                result.qualityRaw = values[index].wQuality;
                result.quality = QualityText(values[index].wQuality);
                result.timestamp = FileTimeText(values[index].ftTimeStamp);
            } else {
                result.success = false;
                result.error = HResultText(E_UNEXPECTED);
            }
        }
    }

    cleanup();
    return results;
}

void ReadBatch(Work& work) {
    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);

    work.batch.chunkSize = work.chunkSize;
    work.batch.results.clear();
    work.batch.successCount = 0;
    work.batch.failureCount = 0;

    for (std::size_t offset = 0; offset < work.itemIds.size();
         offset += static_cast<std::size_t>(work.chunkSize)) {
        const std::size_t end = std::min(offset + static_cast<std::size_t>(work.chunkSize),
                                        work.itemIds.size());
        std::vector<std::wstring> chunk(work.itemIds.begin() + offset, work.itemIds.begin() + end);
        std::vector<BatchReadItemResult> chunkResults = SyncReadBatchChunk(server, work.connection, chunk);
        for (auto& result : chunkResults) {
            if (result.success) {
                ++work.batch.successCount;
            } else {
                ++work.batch.failureCount;
            }
            work.batch.results.push_back(std::move(result));
        }
    }
}

void SyncWrite(IOPCServer* server, Connection& connection, const std::wstring& itemId,
               const std::wstring& type, const ValueData& value, IoInfo& result) {
    OpcGroup group(server, itemId, connection);
    if ((group.AccessRights() & OPC_WRITEABLE) == 0) {
        throw std::runtime_error("server reports that the item is not writable");
    }
    ComPtr<IOPCSyncIO> sync;
    Check(group.GetSync(sync), L"QueryInterface(IOPCSyncIO)");
    VARIANT variant = VariantFromWriteValue(type, value);
    OPCHANDLE handle = group.ServerItemHandle();
    HRESULT* errors = nullptr;
    HRESULT hr = sync->Write(1, &handle, &variant, &errors);
    HRESULT itemError = errors ? errors[0] : E_UNEXPECTED;
    CoTaskMemFree(errors);
    VariantClear(&variant);
    Check(hr, L"IOPCSyncIO::Write");
    Check(itemError, L"sync write item result");
    result.canonicalType = VariantTypeText(group.CanonicalType());
    result.accessRights = group.AccessRights();
    result.revisedUpdateRate = group.RevisedUpdateRate();
    result.success = true;
}

void AsyncWrite(IOPCServer* server, Connection& connection, const std::wstring& itemId,
                const std::wstring& type, const ValueData& value, IoInfo& result) {
    OpcGroup group(server, itemId, connection);
    if ((group.AccessRights() & OPC_WRITEABLE) == 0) {
        throw std::runtime_error("server reports that the item is not writable");
    }
    auto* callback = new OpcCallback();
    try {
        Check(group.Advise(callback), L"Advise(IOPCDataCallback)");
        ComPtr<IOPCAsyncIO2> async;
        Check(group.GetAsync(async), L"QueryInterface(IOPCAsyncIO2)");
        VARIANT variant = VariantFromWriteValue(type, value);
        OPCHANDLE handle = group.ServerItemHandle();
        DWORD cancelId = 0;
        HRESULT* errors = nullptr;
        constexpr DWORD transactionId = 2001;
        HRESULT hr = async->Write(1, &handle, &variant, transactionId, &cancelId, &errors);
        HRESULT itemError = errors ? errors[0] : E_UNEXPECTED;
        CoTaskMemFree(errors);
        VariantClear(&variant);
        Check(hr, L"IOPCAsyncIO2::Write");
        Check(itemError, L"async write immediate item result");
        DWORD wait = callback->Wait(15000);
        if (wait != WAIT_OBJECT_0 || !callback->WriteCompleted()) {
            throw std::runtime_error("timed out waiting for OnWriteComplete");
        }
        Check(callback->ItemError(), L"async write callback item result");
        result.canonicalType = VariantTypeText(group.CanonicalType());
        result.accessRights = group.AccessRights();
        result.revisedUpdateRate = group.RevisedUpdateRate();
        result.success = true;
        callback->Release();
    } catch (...) {
        callback->Release();
        throw;
    }
}

void Write(Work& work) {
    if (!work.allowWrite) {
        throw std::runtime_error("write rejected: allowWrite must be true");
    }
    ComRuntime runtime;
    OpcSession session(work.connection);
    IOPCServer* server = session.Server(work.progId);
    if (work.mode == L"async") {
        AsyncWrite(server, work.connection, work.itemId, work.type, work.writeValue, work.io);
    } else {
        SyncWrite(server, work.connection, work.itemId, work.type, work.writeValue, work.io);
    }
}

void Validate(Work& work) {
    if (work.connection.host.empty()) {
        throw std::runtime_error("host is required");
    }
    ComRuntime runtime;
    OpcSession session(work.connection);
    session.ServerList();
}

class SubscriptionHandle {
public:
    SubscriptionHandle(napi_env env,
                       Connection connection,
                       std::wstring progId,
                       std::vector<std::wstring> itemIds,
                       DWORD updateRateMs,
                       napi_value callback)
        : env_(env),
          connection_(std::move(connection)),
          progId_(std::move(progId)),
          itemIds_(std::move(itemIds)),
          updateRateMs_(updateRateMs) {
        if (itemIds_.empty()) {
            throw std::runtime_error("itemIds must contain at least one item");
        }
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_) {
            throw std::runtime_error("CreateEventW(subscription stop) failed");
        }

        napi_value resourceName = nullptr;
        NapiCheck(env_, napi_create_string_utf8(env_, "opcda.subscribe", NAPI_AUTO_LENGTH, &resourceName),
                  "napi_create_string_utf8(subscription resource)");
        NapiCheck(env_, napi_create_threadsafe_function(env_, callback, nullptr, resourceName,
                                                        0, 1, nullptr, nullptr, nullptr,
                                                        CallSubscriptionJs, &tsfn_),
                  "napi_create_threadsafe_function");
        worker_ = std::thread([this]() { Run(); });
    }

    ~SubscriptionHandle() {
        Close();
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
    }

    SubscriptionHandle(const SubscriptionHandle&) = delete;
    SubscriptionHandle& operator=(const SubscriptionHandle&) = delete;

    void Close() {
        if (!closing_.exchange(true)) {
            if (stopEvent_) {
                SetEvent(stopEvent_);
            }
        }
        if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
            worker_.join();
        }
    }

private:
    void Run() {
        try {
            ComRuntime runtime;
            OpcSession session(connection_);
            IOPCServer* server = session.Server(progId_);
            OpcSubscriptionGroup group(server, itemIds_, connection_, updateRateMs_);
            auto* callback = new SubscriptionSink(tsfn_, connection_.host, progId_, itemIds_,
                                                  group.RevisedUpdateRate());
            try {
                Check(group.Advise(static_cast<IOPCDataCallback*>(callback)), L"Advise(IOPCDataCallback)");
                ComPtr<IOPCAsyncIO2> async;
                Check(group.GetAsync(async), L"QueryInterface(IOPCAsyncIO2)");
                Check(async->SetEnable(TRUE), L"IOPCAsyncIO2::SetEnable");
                EmitReady(group.RevisedUpdateRate());
                WaitForSingleObject(stopEvent_, INFINITE);
                async->SetEnable(FALSE);
            } catch (...) {
                callback->Release();
                throw;
            }
            callback->Release();
        } catch (const std::exception& error) {
            EmitError(Widen(std::string(error.what())));
        } catch (...) {
            EmitError(L"unknown subscription error");
        }
        EmitClosed();
        napi_release_threadsafe_function(tsfn_, napi_tsfn_release);
    }

    void EmitReady(DWORD revisedUpdateRate) {
        auto* event = new SubscriptionEvent();
        event->type = L"ready";
        event->host = connection_.host;
        event->progId = progId_;
        event->revisedUpdateRate = revisedUpdateRate;
        event->itemCount = static_cast<DWORD>(itemIds_.size());
        Send(event);
    }

    void EmitError(const std::wstring& message) {
        auto* event = new SubscriptionEvent();
        event->type = L"error";
        event->host = connection_.host;
        event->progId = progId_;
        event->success = false;
        event->message = message;
        event->itemCount = static_cast<DWORD>(itemIds_.size());
        Send(event);
    }

    void EmitClosed() {
        auto* event = new SubscriptionEvent();
        event->type = L"closed";
        event->host = connection_.host;
        event->progId = progId_;
        event->itemCount = static_cast<DWORD>(itemIds_.size());
        Send(event);
    }

    void Send(SubscriptionEvent* event) {
        napi_status status = napi_call_threadsafe_function(tsfn_, event, napi_tsfn_nonblocking);
        if (status != napi_ok) {
            delete event;
        }
    }

    napi_env env_ = nullptr;
    napi_threadsafe_function tsfn_ = nullptr;
    Connection connection_;
    std::wstring progId_;
    std::vector<std::wstring> itemIds_;
    DWORD updateRateMs_ = 1000;
    HANDLE stopEvent_ = nullptr;
    std::thread worker_;
    std::atomic<bool> closing_{false};
};

// ---- Node-API helpers ----------------------------------------------------

void NapiCheck(napi_env env, napi_status status, const char* operation) {
    if (status != napi_ok) {
        const napi_extended_error_info* info = nullptr;
        napi_get_last_error_info(env, &info);
        std::string message(operation);
        if (info && info->error_message) {
            message += ": ";
            message += info->error_message;
        }
        throw std::runtime_error(message);
    }
}

bool HasProperty(napi_env env, napi_value object, const char* name) {
    bool result = false;
    NapiCheck(env, napi_has_named_property(env, object, name, &result), "napi_has_named_property");
    return result;
}

napi_value GetProperty(napi_env env, napi_value object, const char* name) {
    napi_value value = nullptr;
    NapiCheck(env, napi_get_named_property(env, object, name, &value), "napi_get_named_property");
    return value;
}

std::string GetStringUtf8(napi_env env, napi_value value) {
    size_t length = 0;
    NapiCheck(env, napi_get_value_string_utf8(env, value, nullptr, 0, &length),
              "napi_get_value_string_utf8(length)");
    std::string result(length + 1, '\0');
    NapiCheck(env, napi_get_value_string_utf8(env, value, result.data(), result.size(), &length),
              "napi_get_value_string_utf8(value)");
    result.resize(length);
    return result;
}

std::wstring GetOptionalString(napi_env env, napi_value object, const char* name) {
    if (!HasProperty(env, object, name)) {
        return {};
    }
    napi_value value = GetProperty(env, object, name);
    napi_valuetype type = napi_undefined;
    NapiCheck(env, napi_typeof(env, value, &type), "napi_typeof");
    if (type == napi_undefined || type == napi_null) {
        return {};
    }
    if (type != napi_string) {
        throw std::runtime_error(std::string(name) + " must be a string");
    }
    return Widen(GetStringUtf8(env, value));
}

std::wstring GetRequiredString(napi_env env, napi_value object, const char* name) {
    std::wstring value = GetOptionalString(env, object, name);
    if (value.empty()) {
        throw std::runtime_error(std::string(name) + " is required");
    }
    return value;
}

std::vector<std::wstring> GetRequiredStringArray(napi_env env, napi_value object, const char* name) {
    if (!HasProperty(env, object, name)) {
        throw std::runtime_error(std::string(name) + " is required");
    }
    napi_value value = GetProperty(env, object, name);
    bool isArray = false;
    NapiCheck(env, napi_is_array(env, value, &isArray), "napi_is_array");
    if (!isArray) {
        throw std::runtime_error(std::string(name) + " must be an array of strings");
    }
    uint32_t length = 0;
    NapiCheck(env, napi_get_array_length(env, value, &length), "napi_get_array_length");
    std::vector<std::wstring> result;
    result.reserve(length);
    for (uint32_t index = 0; index < length; ++index) {
        napi_value element = nullptr;
        NapiCheck(env, napi_get_element(env, value, index, &element), "napi_get_element");
        napi_valuetype type = napi_undefined;
        NapiCheck(env, napi_typeof(env, element, &type), "napi_typeof");
        if (type != napi_string) {
            throw std::runtime_error(std::string(name) + " must be an array of strings");
        }
        std::wstring item = Widen(GetStringUtf8(env, element));
        if (!item.empty()) {
            result.push_back(std::move(item));
        }
    }
    if (result.empty()) {
        throw std::runtime_error(std::string(name) + " must contain at least one item");
    }
    return result;
}

int GetOptionalInt(napi_env env, napi_value object, const char* name, int fallback) {
    if (!HasProperty(env, object, name)) {
        return fallback;
    }
    napi_value value = GetProperty(env, object, name);
    napi_valuetype type = napi_undefined;
    NapiCheck(env, napi_typeof(env, value, &type), "napi_typeof");
    if (type == napi_undefined || type == napi_null) {
        return fallback;
    }
    int32_t result = 0;
    NapiCheck(env, napi_get_value_int32(env, value, &result), "napi_get_value_int32");
    return result;
}

bool GetOptionalBool(napi_env env, napi_value object, const char* name, bool fallback) {
    if (!HasProperty(env, object, name)) {
        return fallback;
    }
    napi_value value = GetProperty(env, object, name);
    napi_valuetype type = napi_undefined;
    NapiCheck(env, napi_typeof(env, value, &type), "napi_typeof");
    if (type == napi_undefined || type == napi_null) {
        return fallback;
    }
    bool result = false;
    NapiCheck(env, napi_get_value_bool(env, value, &result), "napi_get_value_bool");
    return result;
}

Connection ParseConnection(napi_env env, napi_value value) {
    Connection connection;
    connection.host = GetRequiredString(env, value, "host");
    connection.domain = GetOptionalString(env, value, "domain");
    connection.username = GetOptionalString(env, value, "username");
    connection.password = GetOptionalString(env, value, "password");
    return connection;
}

ValueData ParseValue(napi_env env, napi_value value) {
    ValueData result;
    napi_valuetype type = napi_undefined;
    NapiCheck(env, napi_typeof(env, value, &type), "napi_typeof");
    switch (type) {
    case napi_boolean: {
        bool boolValue = false;
        NapiCheck(env, napi_get_value_bool(env, value, &boolValue), "napi_get_value_bool");
        result.kind = ValueKind::Bool;
        result.boolValue = boolValue;
        break;
    }
    case napi_number: {
        double number = 0;
        NapiCheck(env, napi_get_value_double(env, value, &number), "napi_get_value_double");
        result.kind = ValueKind::Double;
        result.doubleValue = number;
        break;
    }
    case napi_string:
        result.kind = ValueKind::String;
        result.stringValue = Widen(GetStringUtf8(env, value));
        break;
    case napi_null:
    case napi_undefined:
        result.kind = ValueKind::Empty;
        break;
    default:
        throw std::runtime_error("value must be a boolean, number, string, null, or undefined");
    }
    return result;
}

std::unique_ptr<Work> MakeWork(napi_env env, napi_callback_info info, Operation operation) {
    size_t argc = 2;
    napi_value argv[2]{};
    NapiCheck(env, napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr), "napi_get_cb_info");
    if (argc < 1) {
        throw std::runtime_error("connection argument is required");
    }
    auto work = std::make_unique<Work>();
    work->env = env;
    work->operation = operation;
    work->connection = ParseConnection(env, argv[0]);

    if (operation == Operation::Status) {
        if (argc < 2) throw std::runtime_error("progId argument is required");
        work->progId = Widen(GetStringUtf8(env, argv[1]));
    } else if (operation == Operation::Browse ||
               operation == Operation::BrowsePage ||
               operation == Operation::Read ||
               operation == Operation::ReadBatch ||
               operation == Operation::Write) {
        if (argc < 2) throw std::runtime_error("request argument is required");
        napi_value request = argv[1];
        work->progId = GetRequiredString(env, request, "progId");
        if (operation == Operation::Browse) {
            work->limit = GetOptionalInt(env, request, "limit", 100);
            if (work->limit < 1) work->limit = 1;
            if (work->limit > 10000) work->limit = 10000;
        } else if (operation == Operation::BrowsePage) {
            work->page = GetOptionalInt(env, request, "page", 1);
            if (work->page < 1) work->page = 1;
            work->pageSize = GetOptionalInt(env, request, "pageSize", 100);
            if (work->pageSize < 1) work->pageSize = 100;
            if (work->pageSize > 1000) work->pageSize = 1000;
            work->filter = GetOptionalString(env, request, "filter");
            work->refresh = GetOptionalBool(env, request, "refresh", false);
        } else if (operation == Operation::ReadBatch) {
            work->itemIds = GetRequiredStringArray(env, request, "itemIds");
            work->chunkSize = GetOptionalInt(env, request, "chunkSize", 500);
            if (work->chunkSize < 1) work->chunkSize = 500;
            if (work->chunkSize > 1000) work->chunkSize = 1000;
        } else {
            work->itemId = GetRequiredString(env, request, "itemId");
            work->mode = GetOptionalString(env, request, "mode");
            if (work->mode.empty()) work->mode = L"sync";
            if (work->mode != L"sync" && work->mode != L"async") {
                throw std::runtime_error("mode must be sync or async");
            }
        }
        if (operation == Operation::Write) {
            work->type = GetRequiredString(env, request, "type");
            if (!HasProperty(env, request, "value")) {
                throw std::runtime_error("value is required");
            }
            work->writeValue = ParseValue(env, GetProperty(env, request, "value"));
            work->allowWrite = GetOptionalBool(env, request, "allowWrite", false);
        }
    }
    return work;
}

napi_value CreateString(napi_env env, const std::wstring& value) {
    std::string utf8 = Narrow(value);
    napi_value result = nullptr;
    NapiCheck(env, napi_create_string_utf8(env, utf8.c_str(), utf8.size(), &result),
              "napi_create_string_utf8");
    return result;
}

napi_value CreateBool(napi_env env, bool value) {
    napi_value result = nullptr;
    NapiCheck(env, napi_get_boolean(env, value, &result), "napi_get_boolean");
    return result;
}

napi_value CreateObject(napi_env env) {
    napi_value object = nullptr;
    NapiCheck(env, napi_create_object(env, &object), "napi_create_object");
    return object;
}

void Set(napi_env env, napi_value object, const char* name, napi_value value) {
    NapiCheck(env, napi_set_named_property(env, object, name, value), "napi_set_named_property");
}

void SetString(napi_env env, napi_value object, const char* name, const std::wstring& value) {
    Set(env, object, name, CreateString(env, value));
}

void SetBool(napi_env env, napi_value object, const char* name, bool value) {
    Set(env, object, name, CreateBool(env, value));
}

void SetNumber(napi_env env, napi_value object, const char* name, double value) {
    napi_value number = nullptr;
    NapiCheck(env, napi_create_double(env, value, &number), "napi_create_double");
    Set(env, object, name, number);
}

void SetUint32(napi_env env, napi_value object, const char* name, uint32_t value) {
    napi_value number = nullptr;
    NapiCheck(env, napi_create_uint32(env, value, &number), "napi_create_uint32");
    Set(env, object, name, number);
}

napi_value CreateStringArray(napi_env env, const std::vector<std::wstring>& values) {
    napi_value array = nullptr;
    NapiCheck(env, napi_create_array_with_length(env, values.size(), &array),
              "napi_create_array_with_length");
    for (uint32_t i = 0; i < values.size(); ++i) {
        NapiCheck(env, napi_set_element(env, array, i, CreateString(env, values[i])),
                  "napi_set_element");
    }
    return array;
}

napi_value CreateValue(napi_env env, const ValueData& data) {
    napi_value value = nullptr;
    switch (data.kind) {
    case ValueKind::Empty:
        NapiCheck(env, napi_get_null(env, &value), "napi_get_null");
        break;
    case ValueKind::Bool:
        value = CreateBool(env, data.boolValue);
        break;
    case ValueKind::Int64:
        NapiCheck(env, napi_create_int64(env, data.intValue, &value), "napi_create_int64");
        break;
    case ValueKind::UInt64:
        NapiCheck(env, napi_create_double(env, static_cast<double>(data.uintValue), &value),
                  "napi_create_double");
        break;
    case ValueKind::Double:
        NapiCheck(env, napi_create_double(env, data.doubleValue, &value), "napi_create_double");
        break;
    case ValueKind::String:
        value = CreateString(env, data.stringValue);
        break;
    }
    return value;
}

napi_value CreateDiscoverResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetString(env, result, "host", work.connection.host);
    napi_value array = nullptr;
    NapiCheck(env, napi_create_array_with_length(env, work.servers.size(), &array),
              "napi_create_array_with_length");
    for (uint32_t i = 0; i < work.servers.size(); ++i) {
        napi_value server = CreateObject(env);
        SetString(env, server, "clsid", work.servers[i].clsid);
        SetString(env, server, "progId", work.servers[i].progId);
        SetString(env, server, "userType", work.servers[i].userType);
        Set(env, server, "categories", CreateStringArray(env, work.servers[i].categories));
        NapiCheck(env, napi_set_element(env, array, i, server), "napi_set_element");
    }
    Set(env, result, "servers", array);
    SetUint32(env, result, "count", static_cast<uint32_t>(work.servers.size()));
    return result;
}

napi_value CreateStatusResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetString(env, result, "host", work.connection.host);
    SetString(env, result, "progId", work.status.progId);
    SetString(env, result, "clsid", work.status.clsid);
    SetString(env, result, "state", work.status.state);
    SetString(env, result, "vendor", work.status.vendor);
    SetNumber(env, result, "majorVersion", work.status.major);
    SetNumber(env, result, "minorVersion", work.status.minor);
    SetNumber(env, result, "buildNumber", work.status.build);
    SetUint32(env, result, "groupCount", work.status.groups);
    SetUint32(env, result, "bandwidth", work.status.bandwidth);
    SetString(env, result, "startTime", work.status.startTime);
    SetString(env, result, "currentTime", work.status.currentTime);
    SetString(env, result, "lastUpdateTime", work.status.lastUpdateTime);
    return result;
}

napi_value CreateBrowseResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetString(env, result, "host", work.connection.host);
    SetString(env, result, "progId", work.progId);
    SetString(env, result, "namespaceType", work.browse.namespaceType);
    Set(env, result, "items", CreateStringArray(env, work.browse.items));
    SetUint32(env, result, "count", static_cast<uint32_t>(work.browse.items.size()));
    SetUint32(env, result, "limit", static_cast<uint32_t>(work.browse.limit));
    if (work.operation == Operation::BrowsePage) {
        SetUint32(env, result, "page", static_cast<uint32_t>(work.browse.page));
        SetUint32(env, result, "pageSize", static_cast<uint32_t>(work.browse.pageSize));
        SetUint32(env, result, "offset", static_cast<uint32_t>(work.browse.offset));
        SetBool(env, result, "hasMore", work.browse.hasMore);
        SetUint32(env, result, "nextPage", static_cast<uint32_t>(work.browse.nextPage));
        SetString(env, result, "filter", work.browse.filter);
        SetString(env, result, "browseMode", work.browse.browseMode);
        SetString(env, result, "browseModeLabel", work.browse.browseModeLabel);
        SetBool(env, result, "fallback", work.browse.fallback);
        napi_value cache = CreateObject(env);
        SetString(env, cache, "type", work.browse.cacheType);
        SetUint32(env, cache, "pagesCached", static_cast<uint32_t>(work.browse.pagesCached));
        SetUint32(env, cache, "itemsCached", static_cast<uint32_t>(work.browse.itemsCached));
        if (work.browse.totalCount >= 0) {
            SetUint32(env, cache, "totalCount", static_cast<uint32_t>(work.browse.totalCount));
        }
        Set(env, result, "cache", cache);
    }
    return result;
}

napi_value CreateIoResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetString(env, result, "host", work.connection.host);
    SetString(env, result, "progId", work.progId);
    SetString(env, result, "itemId", work.itemId);
    SetString(env, result, "mode", work.mode);
    SetBool(env, result, "success", work.io.success);
    Set(env, result, "value", CreateValue(env, work.io.value));
    SetString(env, result, "variantType", work.io.value.variantType);
    SetString(env, result, "canonicalType", work.io.canonicalType);
    SetString(env, result, "quality", work.io.quality);
    SetUint32(env, result, "qualityRaw", work.io.qualityRaw);
    SetString(env, result, "timestamp", work.io.timestamp);
    SetUint32(env, result, "accessRights", work.io.accessRights);
    SetUint32(env, result, "revisedUpdateRate", work.io.revisedUpdateRate);
    return result;
}

napi_value CreateBatchReadResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetString(env, result, "host", work.connection.host);
    SetString(env, result, "progId", work.progId);
    SetUint32(env, result, "count", static_cast<uint32_t>(work.batch.results.size()));
    SetUint32(env, result, "successCount", static_cast<uint32_t>(work.batch.successCount));
    SetUint32(env, result, "failureCount", static_cast<uint32_t>(work.batch.failureCount));
    SetUint32(env, result, "chunkSize", static_cast<uint32_t>(work.batch.chunkSize));

    napi_value items = nullptr;
    NapiCheck(env, napi_create_array_with_length(env, work.batch.results.size(), &items),
              "napi_create_array_with_length(batch results)");
    for (uint32_t index = 0; index < work.batch.results.size(); ++index) {
        const BatchReadItemResult& batchItem = work.batch.results[index];
        napi_value item = CreateObject(env);
        SetString(env, item, "itemId", batchItem.itemId);
        SetBool(env, item, "success", batchItem.success);
        Set(env, item, "value", CreateValue(env, batchItem.value));
        SetString(env, item, "variantType", batchItem.value.variantType);
        SetString(env, item, "quality", batchItem.quality);
        SetUint32(env, item, "qualityRaw", batchItem.qualityRaw);
        SetString(env, item, "timestamp", batchItem.timestamp);
        SetString(env, item, "error", batchItem.error);
        SetString(env, item, "canonicalType", batchItem.canonicalType);
        SetUint32(env, item, "accessRights", batchItem.accessRights);
        NapiCheck(env, napi_set_element(env, items, index, item), "napi_set_element(batch item)");
    }
    Set(env, result, "results", items);
    return result;
}

void CallSubscriptionJs(napi_env env, napi_value jsCallback, void*, void* data) {
    std::unique_ptr<SubscriptionEvent> event(static_cast<SubscriptionEvent*>(data));
    if (!env || !jsCallback || !event) {
        return;
    }
    try {
        napi_value payload = CreateObject(env);
        SetString(env, payload, "type", event->type);
        SetString(env, payload, "host", event->host);
        SetString(env, payload, "progId", event->progId);
        SetString(env, payload, "itemId", event->itemId);
        SetBool(env, payload, "success", event->success);
        Set(env, payload, "value", CreateValue(env, event->value));
        SetString(env, payload, "variantType", event->value.variantType);
        SetString(env, payload, "quality", event->quality);
        SetUint32(env, payload, "qualityRaw", event->qualityRaw);
        SetString(env, payload, "timestamp", event->timestamp);
        SetString(env, payload, "error", event->error);
        SetString(env, payload, "message", event->message);
        SetUint32(env, payload, "revisedUpdateRateMs", event->revisedUpdateRate);
        SetUint32(env, payload, "itemCount", event->itemCount);

        napi_value undefined = nullptr;
        NapiCheck(env, napi_get_undefined(env, &undefined), "napi_get_undefined");
        napi_value argv[] = {payload};
        NapiCheck(env, napi_call_function(env, undefined, jsCallback, 1, argv, nullptr),
                  "napi_call_function(subscription)");
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
    }
}

napi_value CreateValidateResult(napi_env env, const Work& work) {
    napi_value result = CreateObject(env);
    SetBool(env, result, "valid", !work.connection.host.empty());
    SetString(env, result, "host", work.connection.host);
    SetBool(env, result, "explicitAuth", work.connection.HasExplicitAuth());
    return result;
}

void Execute(napi_env, void* data) {
    Work* work = static_cast<Work*>(data);
    try {
        switch (work->operation) {
        case Operation::Validate:
            Validate(*work);
            break;
        case Operation::Discover:
            Discover(*work);
            break;
        case Operation::Status:
            Status(*work);
            break;
        case Operation::Browse:
            Browse(*work);
            break;
        case Operation::BrowsePage:
            BrowsePage(*work);
            break;
        case Operation::Read:
            Read(*work);
            break;
        case Operation::ReadBatch:
            ReadBatch(*work);
            break;
        case Operation::Write:
            Write(*work);
            break;
        }
    } catch (const std::exception& error) {
        work->error = error.what();
    }
}

void Complete(napi_env env, napi_status, void* data) {
    std::unique_ptr<Work> work(static_cast<Work*>(data));
    try {
        if (!work->error.empty()) {
            napi_value error = nullptr;
            NapiCheck(env, napi_create_string_utf8(env, work->error.c_str(), work->error.size(), &error),
                      "napi_create_string_utf8(error)");
            NapiCheck(env, napi_reject_deferred(env, work->deferred, error), "napi_reject_deferred");
        } else {
            napi_value result = nullptr;
            switch (work->operation) {
            case Operation::Validate:
                result = CreateValidateResult(env, *work);
                break;
            case Operation::Discover:
                result = CreateDiscoverResult(env, *work);
                break;
            case Operation::Status:
                result = CreateStatusResult(env, *work);
                break;
            case Operation::Browse:
            case Operation::BrowsePage:
                result = CreateBrowseResult(env, *work);
                break;
            case Operation::Read:
            case Operation::Write:
                result = CreateIoResult(env, *work);
                break;
            case Operation::ReadBatch:
                result = CreateBatchReadResult(env, *work);
                break;
            }
            NapiCheck(env, napi_resolve_deferred(env, work->deferred, result), "napi_resolve_deferred");
        }
        NapiCheck(env, napi_delete_async_work(env, work->work), "napi_delete_async_work");
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
    }
}

napi_value StartAsync(napi_env env, napi_callback_info info, Operation operation, const char* name) {
    try {
        std::unique_ptr<Work> work = MakeWork(env, info, operation);
        napi_value promise = nullptr;
        NapiCheck(env, napi_create_promise(env, &work->deferred, &promise), "napi_create_promise");
        napi_value resourceName = nullptr;
        NapiCheck(env, napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &resourceName),
                  "napi_create_string_utf8(resource)");
        NapiCheck(env, napi_create_async_work(env, nullptr, resourceName, Execute, Complete,
                                              work.get(), &work->work),
                  "napi_create_async_work");
        NapiCheck(env, napi_queue_async_work(env, work->work), "napi_queue_async_work");
        work.release();
        return promise;
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
        napi_value undefined = nullptr;
        napi_get_undefined(env, &undefined);
        return undefined;
    }
}

napi_value ValidateConnection(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Validate, "opcda.validateConnection");
}

napi_value DiscoverNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Discover, "opcda.discover");
}

napi_value StatusNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Status, "opcda.status");
}

napi_value BrowseNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Browse, "opcda.browse");
}

napi_value BrowsePageNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::BrowsePage, "opcda.browsePage");
}

napi_value ReadNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Read, "opcda.read");
}

napi_value ReadBatchNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::ReadBatch, "opcda.readBatch");
}

napi_value WriteNode(napi_env env, napi_callback_info info) {
    return StartAsync(env, info, Operation::Write, "opcda.write");
}

napi_value HelloWorldNode(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 2;
        napi_value argv[2]{};
        NapiCheck(env, napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr), "napi_get_cb_info");
        if (argc != 1) {
            throw std::runtime_error("helloWorld expects exactly one string argument");
        }

        napi_valuetype type = napi_undefined;
        NapiCheck(env, napi_typeof(env, argv[0], &type), "napi_typeof(helloWorld value)");
        if (type != napi_string) {
            throw std::runtime_error("helloWorld argument must be a string");
        }

        std::wstring value = Widen(GetStringUtf8(env, argv[0]));
        return CreateString(env, L"Hello World " + value);
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
        napi_value undefined = nullptr;
        napi_get_undefined(env, &undefined);
        return undefined;
    }
}

void FinalizeSubscriptionHandle(napi_env, void* data, void*) {
    delete static_cast<SubscriptionHandle*>(data);
}

napi_value CloseSubscriptionNode(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 0;
        napi_value thisArg = nullptr;
        NapiCheck(env, napi_get_cb_info(env, info, &argc, nullptr, &thisArg, nullptr), "napi_get_cb_info");
        SubscriptionHandle* handle = nullptr;
        NapiCheck(env, napi_unwrap(env, thisArg, reinterpret_cast<void**>(&handle)), "napi_unwrap");
        if (handle) {
            handle->Close();
        }
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
    }
    napi_value undefined = nullptr;
    napi_get_undefined(env, &undefined);
    return undefined;
}

napi_value SubscribeNode(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 3;
        napi_value argv[3]{};
        NapiCheck(env, napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr), "napi_get_cb_info");
        if (argc < 3) {
            throw std::runtime_error("connection, request, and callback arguments are required");
        }
        napi_valuetype callbackType = napi_undefined;
        NapiCheck(env, napi_typeof(env, argv[2], &callbackType), "napi_typeof(callback)");
        if (callbackType != napi_function) {
            throw std::runtime_error("callback argument must be a function");
        }

        Connection connection = ParseConnection(env, argv[0]);
        napi_value request = argv[1];
        std::wstring progId = GetRequiredString(env, request, "progId");
        std::vector<std::wstring> itemIds = GetRequiredStringArray(env, request, "itemIds");
        int updateRate = GetOptionalInt(env, request, "updateRateMs", 1000);
        if (updateRate < 1) {
            updateRate = 1000;
        }

        auto* handle = new SubscriptionHandle(env, std::move(connection), std::move(progId),
                                              std::move(itemIds), static_cast<DWORD>(updateRate), argv[2]);
        napi_value result = CreateObject(env);
        napi_value close = nullptr;
        NapiCheck(env, napi_create_function(env, "close", NAPI_AUTO_LENGTH, CloseSubscriptionNode,
                                            nullptr, &close),
                  "napi_create_function(close)");
        Set(env, result, "close", close);
        NapiCheck(env, napi_wrap(env, result, handle, FinalizeSubscriptionHandle, nullptr, nullptr),
                  "napi_wrap(subscription)");
        return result;
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
        napi_value undefined = nullptr;
        napi_get_undefined(env, &undefined);
        return undefined;
    }
}

void ExportFunction(napi_env env, napi_value exports, const char* name, napi_callback callback) {
    napi_value function = nullptr;
    NapiCheck(env, napi_create_function(env, name, NAPI_AUTO_LENGTH, callback, nullptr, &function),
              "napi_create_function");
    Set(env, exports, name, function);
}

napi_value Init(napi_env env, napi_value exports) {
    try {
        ExportFunction(env, exports, "validateConnection", ValidateConnection);
        ExportFunction(env, exports, "discover", DiscoverNode);
        ExportFunction(env, exports, "status", StatusNode);
        ExportFunction(env, exports, "browse", BrowseNode);
        ExportFunction(env, exports, "browsePage", BrowsePageNode);
        ExportFunction(env, exports, "read", ReadNode);
        ExportFunction(env, exports, "readBatch", ReadBatchNode);
        ExportFunction(env, exports, "write", WriteNode);
        ExportFunction(env, exports, "subscribe", SubscribeNode);
        ExportFunction(env, exports, "helloWorld", HelloWorldNode);
    } catch (const std::exception& error) {
        napi_throw_error(env, nullptr, error.what());
    }
    return exports;
}

} // namespace

NAPI_MODULE(NODE_GYP_MODULE_NAME, Init)
