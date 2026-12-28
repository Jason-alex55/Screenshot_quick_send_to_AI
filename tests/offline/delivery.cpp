// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "ai/aideliverybar.h"
#include <QApplication>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QToolButton>

// In-memory page double. No browser, sockets, URL, credentials, or clipboard.
class OfflinePage final : public QWidget
{
    Q_OBJECT
public:
    QPlainTextEdit editor;
    int attachments = 0;
    int writes = 0;
    int sends = 0;
    bool acknowledge = true;

    void attach(bool success = true)
    {
        ++attachments;
        emit fileInjected(success ? "{}" : R"({"error":"fixture"})");
    }
    void insertPrompt(const QString& text)
    {
        ++writes;
        editor.setPlainText(text);
        if (acknowledge) {
            emit promptInserted(true);
        }
    }
    void autoSend()
    {
        ++sends;
        emit autoSendFinished(true);
    }
    void cancelComposition() {}

signals:
    void navigationStarted(const QString&);
    void navigationFailed();
    void fileInjected(const QString&);
    void promptInserted(bool);
    void autoSendFinished(bool);
};

class DeliveryTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qApp->setOrganizationName("AIShotOffline");
        qApp->setApplicationName("Delivery");
    }

    void manual()
    {
        OfflinePage page;
        AiDeliveryBar bar(nullptr);
        bar.bind(&page);
        QVERIFY(!bar.beginAttachment());
        bar.prepare({"fixture", {}, ai::SendMode::Manual});
        QVERIFY(bar.beginAttachment());
        page.attach();
        QTRY_COMPARE(page.editor.toPlainText(), QStringLiteral("fixture"));
        QCOMPARE(page.sends, 0);
        QVERIFY(!bar.beginAttachment());
        auto* dismiss = bar.findChild<QToolButton*>("aiDismissStatus");
        QVERIFY(dismiss && dismiss->isVisible());
        dismiss->click();
        QVERIFY(bar.isHidden());
    }

    void retryAfterMissingAttachment()
    {
        OfflinePage page;
        AiDeliveryBar bar(nullptr);
        bar.bind(&page);
        QSignalSpy retry(&bar, &AiDeliveryBar::retryImage);
        bar.prepare({}, false);
        auto* button = bar.findChild<QToolButton*>("aiRetry");
        QVERIFY(button && button->isVisible());
        button->click();
        QCOMPARE(retry.count(), 1);
        bar.prepare({});
        QVERIFY(bar.beginAttachment());
        page.attach(false);
        QVERIFY(button->isVisible());
        button->click();
        QCOMPARE(retry.count(), 2);
        bar.prepare({});
        QVERIFY(bar.beginAttachment());
        page.attach();
        QVERIFY(!button->isVisible());
        QCOMPARE(page.sends, 0);
    }

    void timeoutRetriesTextOnly()
    {
        OfflinePage page;
        page.acknowledge = false;
        AiDeliveryBar bar(nullptr);
        bar.bind(&page);
        QSignalSpy retry(&bar, &AiDeliveryBar::retryImage);
        bar.prepare({"fixture", {}, ai::SendMode::Automatic});
        QVERIFY(bar.beginAttachment());
        page.attach();
        auto* button = bar.findChild<QToolButton*>("aiRetry");
        QVERIFY(button);
        QTRY_VERIFY_WITH_TIMEOUT(button->isVisible(), 6000);
        QCOMPARE(page.sends, 0);
        page.acknowledge = true;
        button->click();
        QTRY_COMPARE(page.sends, 1);
        QCOMPARE(page.writes, 2);
        QCOMPARE(page.attachments, 1);
        QCOMPARE(retry.count(), 0);
        QVERIFY(!bar.beginAttachment());
    }

    void navigationCancelsDelayedSend()
    {
        OfflinePage page;
        AiDeliveryBar bar(nullptr);
        bar.bind(&page);
        bar.prepare({{}, {}, ai::SendMode::Automatic});
        QVERIFY(bar.beginAttachment());
        page.attach();
        emit page.navigationStarted({});
        QTest::qWait(900);
        QCOMPARE(page.sends, 0);
        bar.prepare({});
        emit page.navigationFailed();
        QVERIFY(!bar.beginAttachment());
        auto* retry = bar.findChild<QToolButton*>("aiRetry");
        QVERIFY(retry && retry->isVisible());
    }

    void tabIsolation()
    {
        OfflinePage first, second;
        AiDeliveryBar bar(nullptr);
        bar.bind(&first);
        bar.bind(&second);
        bar.prepare({"fixture", {}, ai::SendMode::Manual});
        QVERIFY(bar.beginAttachment());
        first.attach(false);
        second.attach();
        QTRY_COMPARE(second.writes, 1);
        QCOMPARE(first.writes, 0);
        bar.reset();
        QVERIFY(bar.isHidden());
        QVERIFY(!bar.beginAttachment());
    }
};

QTEST_MAIN(DeliveryTest)
#include "delivery.moc"
