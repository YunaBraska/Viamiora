#include <libebook/libebook.h>

#include "SystemContacts.hpp"
#include "SearchMatcher.hpp"

#include <QFutureWatcher>
#include <QScopeGuard>
#include <QtConcurrentRun>
#include <algorithm>
#include <memory>
#include <optional>

namespace {
using SearchResult = std::optional<QVariantList>;

SearchResult readLocalAddressBook(const QString &query) {
    const std::unique_ptr<ESourceRegistry, decltype(&g_object_unref)> registry(
        e_source_registry_new_sync(nullptr, nullptr), g_object_unref);
    if (!registry) return std::nullopt;
    // Use the system's local address book without opening its other account providers.
    const std::unique_ptr<ESource, decltype(&g_object_unref)> source(
        e_source_registry_ref_builtin_address_book(registry.get()), g_object_unref);
    if (!source) return std::nullopt;
    const std::unique_ptr<EClient, decltype(&g_object_unref)> client(
        e_book_client_connect_sync(source.get(), 5, nullptr, nullptr), g_object_unref);
    if (!client) return std::nullopt;
    if (query.isEmpty()) return QVariantList{};
    const auto text = query.toUtf8();
    const std::unique_ptr<EBookQuery, decltype(&e_book_query_unref)> filter(
        e_book_query_any_field_contains(text.constData()), e_book_query_unref);
    const std::unique_ptr<gchar, decltype(&g_free)> expression(e_book_query_to_string(filter.get()), g_free);
    GSList *contacts = nullptr;
    const bool success = e_book_client_get_contacts_sync(E_BOOK_CLIENT(client.get()),
        expression.get(), &contacts, nullptr, nullptr);
    const auto cleanup = qScopeGuard([&] { g_slist_free_full(contacts, g_object_unref); });
    if (!success) return std::nullopt;

    QList<QPair<int, QVariantMap>> ranked;
    for (auto *node = contacts; node; node = node->next) {
        const auto *fullName = static_cast<const char *>(e_contact_get_const(E_CONTACT(node->data), E_CONTACT_FULL_NAME));
        const auto name = QString::fromUtf8(fullName);
        for (auto *attr = e_vcard_get_attributes(E_VCARD(node->data)); attr; attr = attr->next) {
            auto *attribute = static_cast<EVCardAttribute *>(attr->data);
            if (g_ascii_strcasecmp(e_vcard_attribute_get_name(attribute), EVC_EMAIL) != 0) continue;
            const auto *values = e_vcard_attribute_get_values(attribute);
            if (!values || !values->data) continue;
            const auto email = QString::fromUtf8(static_cast<const char *>(values->data)).trimmed();
            if (email.isEmpty()) continue;
            const auto score = qMax(SearchMatcher::score(query, name), SearchMatcher::score(query, email) - 30);
            if (score <= 0) continue;
            ranked.append({score, QVariantMap{{QStringLiteral("name"), name.isEmpty() ? email : name},
                                               {QStringLiteral("email"), email}}});
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    QVariantList results;
    for (qsizetype i = 0; i < qMin<qsizetype>(ranked.size(), 25); ++i) results.append(ranked.at(i).second);
    return results;
}
}

SystemContacts::SystemContacts(QObject *parent)
    : QObject(parent), m_status(tr("Search your local address book when needed.")) {}

QVariantList SystemContacts::results() const { return m_results; }
QString SystemContacts::status() const { return m_status; }
bool SystemContacts::authorized() const { return m_authorized; }

bool SystemContacts::requestAccess() { return readLinuxAddressBook({}); }

void SystemContacts::refreshAuthorization() {
    // There is no separate OS grant to refresh. Explicit searches check availability.
}

bool SystemContacts::search(const QString &query) {
    const auto text = query.trimmed();
    if (text.size() >= 2) return readLinuxAddressBook(text);
    ++m_requestId;
    m_results.clear();
    m_status = tr("Enter at least two characters to search Contacts.");
    emit changed();
    return false;
}

bool SystemContacts::readLinuxAddressBook(const QString &query) {
    const auto requestId = ++m_requestId;
    m_results.clear();
    m_status = query.isEmpty() ? tr("Connecting to your local address book…") : tr("Searching Contacts…");
    emit changed();
    auto *watcher = new QFutureWatcher<SearchResult>(this);
    connect(watcher, &QFutureWatcher<SearchResult>::finished, this, [this, watcher, requestId, query] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (m_requestId != requestId) return;
        m_authorized = result.has_value();
        m_results = result.value_or(QVariantList{});
        m_status = !result ? tr("Your local address book is unavailable.")
                  : query.isEmpty() ? tr("Local address book is available.")
                  : result->isEmpty() ? tr("No matching Contacts.") : QString();
        emit changed();
    });
    watcher->setFuture(QtConcurrent::run(readLocalAddressBook, query));
    return true;
}
