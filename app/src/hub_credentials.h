#pragma once

#include <QString>

// The Hugging Face access token, kept in the operating system's password store:
// Secret Service (libsecret, loaded at run time) on Linux, the Keychain on macOS and
// Credential Manager on Windows. It is never written to QSettings or the data directory.
// Without a usable store, save() fails and the caller keeps the token for this session only.
//
// Calls are synchronous; the store may show its own unlock prompt.
// MAGNITE_CREDENTIAL_STORE=memory swaps in a process-local store for tests.
namespace HubCredentials {

struct Result {
    bool ok = false;
    QString value;   // load(): the token, or empty when none is saved
    QString error;   // why it failed, for the user
};

QString storeName();   // "your keyring", "the Keychain", "Windows Credential Manager"
Result load();
Result save(const QString &token);
Result remove();

// Whether a token was saved, so launches skip the store (and any unlock prompt) otherwise.
bool remembered();

}  // namespace HubCredentials
