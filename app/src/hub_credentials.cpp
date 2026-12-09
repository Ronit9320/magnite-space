#include "hub_credentials.h"

#include <QSettings>
#include <QtGlobal>

namespace {
constexpr auto kRememberedKey = "huggingface/tokenSaved";
constexpr auto kService = "Magnite Space";
constexpr auto kAccount = "huggingface-token";

bool memoryStore() { return qEnvironmentVariable("MAGNITE_CREDENTIAL_STORE") == "memory"; }
QString &memoryToken() {
    static QString token;
    return token;
}

HubCredentials::Result failure(const QString &error) { return {false, {}, error}; }
HubCredentials::Result success(const QString &value = {}) { return {true, value, {}}; }
}  // namespace

// ---------------------------------------------------------------------------------------
#if defined(Q_OS_MACOS)
#include <Security/Security.h>

namespace {
QString describe(OSStatus status) {
    CFStringRef message = SecCopyErrorMessageString(status, nullptr);
    const QString text = message ? QString::fromCFString(message) : QString("error %1").arg(status);
    if (message) CFRelease(message);
    return text;
}

CFMutableDictionaryRef query() {
    CFMutableDictionaryRef q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFStringRef service = QString(kService).toCFString();
    CFStringRef account = QString(kAccount).toCFString();
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, service);
    CFDictionarySetValue(q, kSecAttrAccount, account);
    CFRelease(service);
    CFRelease(account);
    return q;
}

HubCredentials::Result platformLoad() {
    CFMutableDictionaryRef q = query();
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef data = nullptr;
    const OSStatus status = SecItemCopyMatching(q, &data);
    CFRelease(q);
    if (status == errSecItemNotFound) return success();
    if (status != errSecSuccess) return failure(describe(status));
    const auto *bytes = reinterpret_cast<const char *>(CFDataGetBytePtr(static_cast<CFDataRef>(data)));
    const QString token = QString::fromUtf8(bytes, CFDataGetLength(static_cast<CFDataRef>(data)));
    CFRelease(data);
    return success(token);
}

HubCredentials::Result platformRemove() {
    CFMutableDictionaryRef q = query();
    const OSStatus status = SecItemDelete(q);
    CFRelease(q);
    return status == errSecSuccess || status == errSecItemNotFound ? success() : failure(describe(status));
}

HubCredentials::Result platformSave(const QString &token) {
    platformRemove();
    CFMutableDictionaryRef q = query();
    const QByteArray utf8 = token.toUtf8();
    CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(utf8.constData()), utf8.size());
    CFDictionarySetValue(q, kSecValueData, data);
    CFDictionarySetValue(q, kSecAttrAccessible, kSecAttrAccessibleWhenUnlocked);
    const OSStatus status = SecItemAdd(q, nullptr);
    CFRelease(data);
    CFRelease(q);
    return status == errSecSuccess ? success() : failure(describe(status));
}
}  // namespace

QString HubCredentials::storeName() { return "the Keychain"; }

// ---------------------------------------------------------------------------------------
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>

#include <string>

namespace {
const std::wstring &target() {
    static const std::wstring name = QString("%1/%2").arg(kService, kAccount).toStdWString();
    return name;
}

QString describe(DWORD code) {
    wchar_t *buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    const QString text = buffer ? QString::fromWCharArray(buffer).trimmed() : QString("error %1").arg(code);
    if (buffer) LocalFree(buffer);
    return text;
}

HubCredentials::Result platformLoad() {
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target().c_str(), CRED_TYPE_GENERIC, 0, &credential)) {
        const DWORD code = GetLastError();
        return code == ERROR_NOT_FOUND ? success() : failure(describe(code));
    }
    const QString token = QString::fromUtf8(reinterpret_cast<const char *>(credential->CredentialBlob),
                                            static_cast<int>(credential->CredentialBlobSize));
    CredFree(credential);
    return success(token);
}

HubCredentials::Result platformSave(const QString &token) {
    QByteArray utf8 = token.toUtf8();
    std::wstring user = QString("huggingface").toStdWString();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target().c_str());
    credential.UserName = user.data();
    credential.CredentialBlobSize = static_cast<DWORD>(utf8.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(utf8.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&credential, 0) ? success() : failure(describe(GetLastError()));
}

HubCredentials::Result platformRemove() {
    if (CredDeleteW(target().c_str(), CRED_TYPE_GENERIC, 0)) return success();
    const DWORD code = GetLastError();
    return code == ERROR_NOT_FOUND ? success() : failure(describe(code));
}
}  // namespace

QString HubCredentials::storeName() { return "Windows Credential Manager"; }

// ---------------------------------------------------------------------------------------
#else
#include <dlfcn.h>
#include <cstdint>

// libsecret is loaded at run time so the app neither builds nor starts against it: a
// system without it (or without a Secret Service) simply cannot save the token. The
// declarations mirror <libsecret/secret-schema.h> and GLib's GError, whose layouts are ABI.
namespace {
struct SecretSchemaAttribute {
    const char *name;
    int type;   // SECRET_SCHEMA_ATTRIBUTE_STRING = 0
};
struct SecretSchema {
    const char *name;
    int flags;   // SECRET_SCHEMA_NONE = 0
    SecretSchemaAttribute attributes[32];
    int reserved;
    void *reserved1, *reserved2, *reserved3, *reserved4, *reserved5, *reserved6, *reserved7;
};
struct GError {
    std::uint32_t domain;
    int code;
    char *message;
};

using StoreFn = int (*)(const SecretSchema *, const char *, const char *, const char *, void *, GError **, ...);
using LookupFn = char *(*)(const SecretSchema *, void *, GError **, ...);
using ClearFn = int (*)(const SecretSchema *, void *, GError **, ...);
using FreeFn = void (*)(char *);
using ErrorFreeFn = void (*)(GError *);

struct Secret {
    StoreFn store = nullptr;
    LookupFn lookup = nullptr;
    ClearFn clear = nullptr;
    FreeFn freePassword = nullptr;
    ErrorFreeFn freeError = nullptr;
    bool ready() const { return store && lookup && clear && freePassword && freeError; }
};

const Secret &secret() {
    static const Secret api = [] {
        Secret result;
        void *library = dlopen("libsecret-1.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!library) return result;
        result.store = reinterpret_cast<StoreFn>(dlsym(library, "secret_password_store_sync"));
        result.lookup = reinterpret_cast<LookupFn>(dlsym(library, "secret_password_lookup_sync"));
        result.clear = reinterpret_cast<ClearFn>(dlsym(library, "secret_password_clear_sync"));
        result.freePassword = reinterpret_cast<FreeFn>(dlsym(library, "secret_password_free"));
        result.freeError = reinterpret_cast<ErrorFreeFn>(dlsym(library, "g_error_free"));   // from its GLib
        return result;
    }();
    return api;
}

const SecretSchema &schema() {
    static const SecretSchema value = [] {
        SecretSchema s{};
        s.name = "space.magnite.HuggingFaceToken";
        s.attributes[0] = {"account", 0};
        return s;
    }();
    return value;
}

const char *kUnavailable = "No system keyring is available (libsecret and a Secret Service such as "
                           "GNOME Keyring or KWallet are needed).";

QString takeError(GError *error) {
    const QString text = error && error->message ? QString::fromUtf8(error->message) : QString("unknown error");
    if (error) secret().freeError(error);
    return text;
}

HubCredentials::Result platformLoad() {
    if (!secret().ready()) return failure(kUnavailable);
    GError *error = nullptr;
    char *password = secret().lookup(&schema(), nullptr, &error, "account", kAccount, nullptr);
    if (error) return failure(takeError(error));
    const QString token = password ? QString::fromUtf8(password) : QString();
    if (password) secret().freePassword(password);
    return success(token);
}

HubCredentials::Result platformSave(const QString &token) {
    if (!secret().ready()) return failure(kUnavailable);
    GError *error = nullptr;
    const QByteArray utf8 = token.toUtf8();
    const int stored = secret().store(&schema(), "default", "Magnite Space — Hugging Face access token",
                                      utf8.constData(), nullptr, &error, "account", kAccount, nullptr);
    if (error) return failure(takeError(error));
    return stored ? success() : failure("the keyring refused the token");
}

HubCredentials::Result platformRemove() {
    if (!secret().ready()) return failure(kUnavailable);
    GError *error = nullptr;
    secret().clear(&schema(), nullptr, &error, "account", kAccount, nullptr);   // false = nothing to clear
    return error ? failure(takeError(error)) : success();
}
}  // namespace

QString HubCredentials::storeName() { return "your keyring"; }
#endif
// ---------------------------------------------------------------------------------------

HubCredentials::Result HubCredentials::load() {
    if (memoryStore()) return success(memoryToken());
    return platformLoad();
}

HubCredentials::Result HubCredentials::save(const QString &token) {
    Result result;
    if (memoryStore()) {
        memoryToken() = token;
        result = success();
    } else {
        result = platformSave(token);
    }
    if (result.ok) QSettings().setValue(kRememberedKey, true);
    return result;
}

HubCredentials::Result HubCredentials::remove() {
    Result result;
    if (memoryStore()) {
        memoryToken().clear();
        result = success();
    } else {
        result = platformRemove();
    }
    if (result.ok) QSettings().remove(kRememberedKey);
    return result;
}

bool HubCredentials::remembered() { return QSettings().value(kRememberedKey, false).toBool(); }
