// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "componentdownloadtest.h"

#include "componentstore.h"
#include "modelruntime.h"
#include "mtengine.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>

#include <functional>

namespace translate {

namespace {

void addCheck(QStringList* report,
              bool ok,
              const QString& name,
              const QString& detail = QString())
{
    report->append((ok ? QStringLiteral("OK   ") : QStringLiteral("FAIL "))
                   + name +
                   (detail.isEmpty() ? QString() : QStringLiteral(" — ") + detail));
}

bool waitFor(const std::function<bool()>& done, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return done();
}

} // namespace

int runTranslateDownloadTest(QStringList* reportOut)
{
    QStringList report;
    int failures = 0;
    auto check = [&](bool ok, const QString& name, const QString& detail = QString()) {
        addCheck(&report, ok, name, detail);
        if (!ok) {
            ++failures;
        }
    };

    const QString base = qEnvironmentVariable("AISHOT_TRANSLATE_PACKAGES_URL").trimmed();
    check(!base.isEmpty(),
          QStringLiteral("download test: AISHOT_TRANSLATE_PACKAGES_URL is set"),
          base);

    QTemporaryDir tempRoot;
    check(tempRoot.isValid(), QStringLiteral("download test: temporary models root"));
    qputenv("AISHOT_MODELS_DIR", QDir::toNativeSeparators(tempRoot.path()).toLocal8Bit());
    const QString root = tempRoot.path();
    check(QDir::cleanPath(modelsRootDir()) == QDir::cleanPath(root),
          QStringLiteral("download test: AISHOT_MODELS_DIR overrides the models root"),
          modelsRootDir());

    auto* store = ComponentStore::instance();
    check(!store->baseUrl().isEmpty() &&
            store->manifestUrl().endsWith(QStringLiteral("manifest.json")),
          QStringLiteral("download test: manifest URL is derived from the base URL"),
          store->manifestUrl());
    check(!store->isInstalled(QStringLiteral("mt-runtime")) &&
            !store->isInstalled(QStringLiteral("zh-en")),
          QStringLiteral("download test: empty root reports nothing installed"));

    // Only when the development DLLs beside the exe are absent too: the
    // engine must fail with the friendly "download the base component" text,
    // not trip over the delay-loaded DLL.
    if (!localRuntimeInstalled(root)) {
        MtEngine engine;
        QString preloadError;
        const bool preloadOk =
          engine.preload(QStringLiteral("zh-en"), root, &preloadError);
        check(!preloadOk &&
                preloadError.contains(QStringLiteral("未安装本地翻译基础组件")),
              QStringLiteral("download test: missing runtime gives a friendly error"),
              preloadError);
    }

    bool manifestDone = false;
    QObject::connect(store, &ComponentStore::manifestChanged, store, [&manifestDone]() {
        manifestDone = true;
    });
    store->reloadManifest();
    check(waitFor([&]() { return manifestDone && !store->manifestLoading(); }, 20000),
          QStringLiteral("download test: manifest request finished"));
    check(store->manifestLoaded() && store->manifestError().isEmpty(),
          QStringLiteral("download test: manifest parsed"),
          store->manifestError());
    check(store->components().size() == 5,
          QStringLiteral("download test: manifest lists runtime + four directions"),
          QStringLiteral("%1 components").arg(store->components().size()));
    const PackageComponent zhEn = store->component(QStringLiteral("zh-en"));
    check(zhEn.id == QStringLiteral("zh-en") &&
            zhEn.depends.contains(QStringLiteral("mt-runtime")) &&
            zhEn.files.size() == 5,
          QStringLiteral("download test: zh-en requires mt-runtime and has 5 files"),
          QStringLiteral("depends=%1 files=%2")
            .arg(zhEn.depends.join(QStringLiteral(",")))
            .arg(zhEn.files.size()));

    bool zhDone = false;
    bool zhOk = false;
    QString zhError;
    QObject::connect(store,
                     &ComponentStore::componentFinished,
                     store,
                     [&](const QString& id, bool ok, const QString& error) {
                         if (id == QStringLiteral("zh-en")) {
                             zhDone = true;
                             zhOk = ok;
                             zhError = error;
                         }
                     });

    store->download(QStringLiteral("zh-en"));
    check(store->state(QStringLiteral("mt-runtime")) == ComponentStore::State::Downloading &&
            store->state(QStringLiteral("zh-en")) == ComponentStore::State::Queued,
          QStringLiteral("download test: zh-en queues its runtime dependency first"),
          QStringLiteral("runtime=%1 zh-en=%2")
            .arg(int(store->state(QStringLiteral("mt-runtime"))))
            .arg(int(store->state(QStringLiteral("zh-en")))));

    const bool finished = waitFor([&]() { return zhDone; }, 180000);
    check(finished && zhOk && zhError.isEmpty(),
          QStringLiteral("download test: zh-en downloads runtime + model files"),
          zhError.isEmpty() ? QStringLiteral("downloaded") : zhError);
    check(store->isInstalled(QStringLiteral("mt-runtime")) &&
            store->isInstalled(QStringLiteral("zh-en")),
          QStringLiteral("download test: runtime and zh-en report installed"));
    const QStringList expectedFiles{
        QStringLiteral("runtime/ctranslate2.dll"),
        QStringLiteral("runtime/libiomp5md.dll"),
        QStringLiteral("translation/zh-en/model.bin"),
        QStringLiteral("translation/zh-en/config.json"),
        QStringLiteral("translation/zh-en/source.spm"),
        QStringLiteral("translation/zh-en/target.spm"),
        QStringLiteral("translation/zh-en/shared_vocabulary.json")
    };
    bool filesOk = true;
    QStringList missing;
    for (const QString& rel : expectedFiles) {
        if (!QFileInfo::exists(QDir(root).filePath(rel))) {
            filesOk = false;
            missing << rel;
        }
    }
    check(filesOk,
          QStringLiteral("download test: all runtime and zh-en files exist"),
          missing.join(QStringLiteral(", ")));
    check(localRuntimeInstalled(root),
          QStringLiteral("download test: downloaded runtime satisfies localRuntimeInstalled"));
    check(store->received(QStringLiteral("zh-en")) == store->total(QStringLiteral("zh-en")),
          QStringLiteral("download test: received bytes match component total"),
          QStringLiteral("%1/%2")
            .arg(store->received(QStringLiteral("zh-en")))
            .arg(store->total(QStringLiteral("zh-en"))));

    store->remove(QStringLiteral("zh-en"));
    check(!store->isInstalled(QStringLiteral("zh-en")) &&
            !QDir(QDir(root).filePath(QStringLiteral("translation/zh-en"))).exists(),
          QStringLiteral("download test: removing zh-en deletes its folder"));
    check(store->isInstalled(QStringLiteral("mt-runtime")),
          QStringLiteral("download test: removing zh-en keeps the shared runtime"));
    store->remove(QStringLiteral("mt-runtime"));
    check(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("runtime/ctranslate2.dll"))) &&
            !store->isInstalled(QStringLiteral("mt-runtime")),
          QStringLiteral("download test: removing mt-runtime deletes the DLLs"));

    qunsetenv("AISHOT_MODELS_DIR");
    report.append(QString());
    report.append(failures == 0 ? QStringLiteral("download test: ALL PASSED")
                                : QStringLiteral("download test: %1 FAILED").arg(failures));
    if (reportOut != nullptr) {
        *reportOut = report;
    }
    return failures;
}

} // namespace translate
