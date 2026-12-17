#include "CredentialStore.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QScopeGuard>
#include <windows.h>
#include <wincred.h>

namespace {
QString digest(const QString &value) {
    return QString::fromLatin1(QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256).toHex());
}

std::wstring scope(const QString &origin) {
    return (QStringLiteral("berlin.yuna.viamiora.portal.") + digest(origin) + u'.').toStdWString();
}

std::wstring target(const QString &origin, const QString &username) {
    // Credential Manager compares targets case-insensitively. Usernames need not be.
    return scope(origin) + digest(username).toStdWString();
}

void clearPassword(CREDENTIALW *item) {
    if (item->CredentialBlobSize) SecureZeroMemory(item->CredentialBlob, item->CredentialBlobSize);
}

bool unavailable(QString *error) {
    if (error) *error = QCoreApplication::translate("CredentialStore",
        "The saved login could not be accessed in Windows Credential Manager.");
    return false;
}
}

QStringList CredentialStore::accounts(const QString &origin) {
    if (origin.isEmpty()) return {};
    const auto filter = scope(origin) + L'*';
    DWORD count = 0;
    PCREDENTIALW *items = nullptr;
    if (!CredEnumerateW(filter.c_str(), 0, &count, &items)) return {};
    const auto cleanup = qScopeGuard([&] { CredFree(items); });
    QStringList names;
    for (DWORD i = 0; i < count; ++i) {
        const auto item = items[i];
        clearPassword(item);
        if (item->Type != CRED_TYPE_GENERIC || !item->UserName) continue;
        const auto name = QString::fromWCharArray(item->UserName);
        if (!name.isEmpty() && target(origin, name) == item->TargetName) names.append(name);
    }
    return names;
}

std::optional<PortalCredential> CredentialStore::load(const QString &origin, const QString &username,
                                                      QString *error, Access) {
    if (origin.isEmpty() || username.isEmpty()) return std::nullopt;
    const auto name = target(origin, username);
    PCREDENTIALW item = nullptr;
    if (!CredReadW(name.c_str(), CRED_TYPE_GENERIC, 0, &item)) {
        if (GetLastError() != ERROR_NOT_FOUND) unavailable(error);
        return std::nullopt;
    }
    const auto cleanup = qScopeGuard([&] { clearPassword(item); CredFree(item); });
    return PortalCredential{username, QString::fromUtf8(
        reinterpret_cast<const char *>(item->CredentialBlob), item->CredentialBlobSize)};
}

bool CredentialStore::save(const QString &origin, const PortalCredential &credential, QString *error) {
    if (origin.isEmpty() || credential.username.isEmpty()) return false;
    auto name = target(origin, credential.username);
    auto username = credential.username.toStdWString();
    auto password = credential.password.toUtf8();
    const auto cleanup = qScopeGuard([&] { SecureZeroMemory(password.data(), password.size()); });
    if (username.size() > CRED_MAX_USERNAME_LENGTH || password.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        if (error) *error = QCoreApplication::translate("CredentialStore",
            "The login is too long to save in Windows Credential Manager.");
        return false;
    }
    CREDENTIALW item{};
    item.Type = CRED_TYPE_GENERIC;
    item.TargetName = name.data();
    item.CredentialBlob = reinterpret_cast<LPBYTE>(password.data());
    item.CredentialBlobSize = static_cast<DWORD>(password.size());
    item.Persist = CRED_PERSIST_LOCAL_MACHINE;
    item.UserName = username.data();
    return CredWriteW(&item, 0) || unavailable(error);
}

bool CredentialStore::remove(const QString &origin, const QString &username, QString *error) {
    if (origin.isEmpty() || username.trimmed().isEmpty()) return false;
    const auto name = target(origin, username);
    return CredDeleteW(name.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND || unavailable(error);
}
