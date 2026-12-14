#include <libebook/libebook.h>

#include "SystemContacts.hpp"
#include <QtTest>
#include <memory>

class SystemContactsLinuxTest final : public QObject {
    Q_OBJECT

private slots:
    void searchesTheDesktopAddressBookWithoutCopyingIt() {
        const auto testData = qgetenv("VIAMIORA_TEST_ADDRESS_BOOK");
        QVERIFY2(!testData.isEmpty() && testData == qgetenv("XDG_DATA_HOME"),
                 "Run in a disposable D-Bus session as in credential-store.yml, never in the user's address book.");
        const std::unique_ptr<ESourceRegistry, decltype(&g_object_unref)> registry(
            e_source_registry_new_sync(nullptr, nullptr), g_object_unref);
        QVERIFY(registry);
        const std::unique_ptr<ESource, decltype(&g_object_unref)> source(
            e_source_registry_ref_builtin_address_book(registry.get()), g_object_unref);
        QVERIFY(source);
        const std::unique_ptr<EClient, decltype(&g_object_unref)> client(
            e_book_client_connect_sync(source.get(), 5, nullptr, nullptr), g_object_unref);
        QVERIFY(client);
        const std::unique_ptr<EContact, decltype(&g_object_unref)> contact(e_contact_new(), g_object_unref);
        e_contact_set(contact.get(), E_CONTACT_FULL_NAME, "Ada Viamiora Test");
        e_contact_set(contact.get(), E_CONTACT_EMAIL_1, "test-ada@example.invalid");
        QVERIFY(e_book_client_add_contact_sync(E_BOOK_CLIENT(client.get()), contact.get(),
            E_BOOK_OPERATION_FLAG_NONE, nullptr, nullptr, nullptr));

        SystemContacts contacts;
        QVERIFY(!contacts.authorized());
        QVERIFY(!contacts.search(QStringLiteral("a")));
        QVERIFY(contacts.results().isEmpty());
        QVERIFY(contacts.requestAccess());
        QTRY_VERIFY(contacts.authorized());
        QVERIFY(contacts.search(QStringLiteral("Viamiora Test")));
        QTRY_COMPARE(contacts.results().size(), 1);
        const auto result = contacts.results().front().toMap();
        QCOMPARE(result.value(QStringLiteral("name")).toString(), QStringLiteral("Ada Viamiora Test"));
        QCOMPARE(result.value(QStringLiteral("email")).toString(), QStringLiteral("test-ada@example.invalid"));
        QVERIFY(contacts.search(QStringLiteral("Viamiora Test")));
        QVERIFY(contacts.search(QStringLiteral("No match in the disposable address book")));
        QTRY_COMPARE(contacts.status(), QStringLiteral("No matching Contacts."));
        QVERIFY(contacts.results().isEmpty());
    }
};

QTEST_GUILESS_MAIN(SystemContactsLinuxTest)
#include "SystemContactsLinuxTest.moc"
