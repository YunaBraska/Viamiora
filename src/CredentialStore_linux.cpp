#include <libsecret/secret.h>

#include "CredentialStore.hpp"
#include <QCoreApplication>
#include <memory>

namespace {
// A fixed schema isolates Viamiora's entries without an account index or a file fallback.
const SecretSchema schema{
    "berlin.yuna.viamiora.PortalLogin", SECRET_SCHEMA_NONE,
    {{"origin", SECRET_SCHEMA_ATTRIBUTE_STRING}, {"account", SECRET_SCHEMA_ATTRIBUTE_STRING}}
};
using Attributes = std::unique_ptr<GHashTable, decltype(&g_hash_table_unref)>;
using Value = std::unique_ptr<SecretValue, decltype(&secret_value_unref)>;

Attributes attributes(const QString &origin, const QString &username = {}) {
    auto *matches = username.isEmpty()
        ? secret_attributes_build(&schema, "origin", origin.toUtf8().constData(), nullptr)
        : secret_attributes_build(&schema, "origin", origin.toUtf8().constData(),
                                  "account", username.toUtf8().constData(), nullptr);
    return Attributes(matches, g_hash_table_unref);
}

void freeItems(GList *items) { g_list_free_full(items, g_object_unref); }

bool unavailable(QString *error) {
    if (error) *error = QCoreApplication::translate("CredentialStore",
        "The system credential store is locked or unavailable.");
    return false;
}
}

QStringList CredentialStore::accounts(const QString &origin) {
    if (origin.isEmpty()) return {};
    const auto filter = attributes(origin);
    const std::unique_ptr<GList, decltype(&freeItems)> items(
        secret_service_search_sync(nullptr, &schema, filter.get(), SECRET_SEARCH_ALL, nullptr, nullptr), freeItems);
    QStringList names;
    for (auto *node = items.get(); node; node = node->next) {
        const Attributes metadata(secret_item_get_attributes(SECRET_ITEM(node->data)), g_hash_table_unref);
        if (!metadata) continue;
        const auto *account = static_cast<const char *>(g_hash_table_lookup(metadata.get(), "account"));
        if (account && *account) names.append(QString::fromUtf8(account));
    }
    names.removeDuplicates();
    return names;
}

std::optional<PortalCredential> CredentialStore::load(const QString &origin, const QString &username,
                                                      QString *error, Access) {
    if (origin.isEmpty() || username.isEmpty()) return std::nullopt;
    const auto filter = attributes(origin, username);
    GError *failure = nullptr;
    // Login discovery and loading must not open an unlock dialog on startup.
    const std::unique_ptr<GList, decltype(&freeItems)> items(
        secret_service_search_sync(nullptr, &schema, filter.get(), SECRET_SEARCH_LOAD_SECRETS, nullptr, &failure),
        freeItems);
    if (failure) {
        g_error_free(failure);
        unavailable(error);
        return std::nullopt;
    }
    if (!items) return std::nullopt;
    const Value value(secret_item_get_secret(SECRET_ITEM(items->data)), secret_value_unref);
    if (!value) {
        unavailable(error);
        return std::nullopt;
    }
    gsize length = 0;
    const auto *bytes = secret_value_get(value.get(), &length);
    return PortalCredential{username, QString::fromUtf8(bytes, static_cast<qsizetype>(length))};
}

bool CredentialStore::save(const QString &origin, const PortalCredential &credential, QString *error) {
    if (origin.isEmpty() || credential.username.isEmpty()) return false;
    const auto fields = attributes(origin, credential.username);
    const auto password = credential.password.toUtf8();
    const Value value(secret_value_new(password.constData(), password.size(), "application/octet-stream"),
                      secret_value_unref);
    return secret_password_storev_binary_sync(&schema, fields.get(), SECRET_COLLECTION_DEFAULT,
        "Viamiora portal login", value.get(), nullptr, nullptr) || unavailable(error);
}

bool CredentialStore::remove(const QString &origin, const QString &username, QString *error) {
    if (origin.isEmpty() || username.trimmed().isEmpty()) return false;
    const auto filter = attributes(origin, username);
    GError *failure = nullptr;
    const std::unique_ptr<GList, decltype(&freeItems)> items(
        secret_service_search_sync(nullptr, &schema, filter.get(), SECRET_SEARCH_ALL, nullptr, &failure), freeItems);
    if (failure) {
        g_error_free(failure);
        return unavailable(error);
    }
    for (auto *node = items.get(); node; node = node->next) {
        auto *item = SECRET_ITEM(node->data);
        if (secret_item_get_locked(item) || !secret_item_delete_sync(item, nullptr, nullptr))
            return unavailable(error);
    }
    return true;
}
