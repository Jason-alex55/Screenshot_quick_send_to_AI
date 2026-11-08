// SPDX-License-Identifier: GPL-3.0-or-later

#include "ai/captureaicoordinator.h"
#include "ai/mockprovideradapter.h"

#include <QCoreApplication>
#include <QImage>
#include <QTextStream>
#include <cstdio>

namespace {
bool check(bool condition, const QString& message)
{
    if (!condition) {
        QTextStream(stderr) << "FAIL: " << message << '\n';
    }
    return condition;
}

bool run()
{
    std::fprintf(stderr, "step:run-start\n");
    std::fflush(stderr);
    MockProviderAdapter provider;
    std::fprintf(stderr, "step:provider\n");
    std::fflush(stderr);
    CaptureAiCoordinator coordinator;
    std::fprintf(stderr, "step:coordinator\n");
    std::fflush(stderr);
    coordinator.setProvider(&provider);
    std::fprintf(stderr, "step:set-provider\n");
    std::fflush(stderr);
    coordinator.beginCapture();
    std::fprintf(stderr, "step:begin\n");
    std::fflush(stderr);

    const QImage raw(12, 8, QImage::Format_RGB32);
    const QImage edited(6, 4, QImage::Format_RGB32);
    bool ok = true;

    ok &= check(coordinator.onSelectionCommitted(raw),
                "first raw selection is submitted");
    std::fprintf(stderr, "step:first-submit\n");
    std::fflush(stderr);
    ok &= check(!coordinator.onSelectionCommitted(raw),
                "raw selection is submitted only once");
    ok &= check(provider.requests().size() == 1,
                "deduplication keeps one provider request");
    if (!provider.requests().isEmpty()) {
        const ChatRequest& request = provider.requests().constFirst();
        ok &= check(request.imageSource == CaptureImageSource::RawSelection,
                    "automatic request is marked raw-selection");
        ok &= check(request.image.size() == raw.size(),
                    "automatic request owns a frozen image copy");
        ok &= check(!request.operationId.isNull(),
                    "request has an operation id");
    }

    const RequestHandle manualHandle = coordinator.onManualSearch(edited);
    ok &= check(manualHandle != 0, "manual edited image is submitted");
    ok &= check(provider.requests().size() == 2,
                "manual request is independent from automatic deduplication");
    if (provider.requests().size() > 1) {
        ok &= check(provider.requests().at(1).imageSource ==
                      CaptureImageSource::EditedCanvas,
                    "manual request is marked edited-canvas");
    }

    ok &= check(coordinator.onManualSearch(QImage()) == 0,
                "empty images are rejected");

    provider.setCompleteImmediately(false);
    const RequestHandle cancellable = coordinator.onManualSearch(raw);
    ok &= check(cancellable != 0, "cancellable request is submitted");
    ok &= check(coordinator.cancelActiveRequest(), "active request cancels");
    ok &= check(provider.wasCancelled(cancellable),
                "provider receives cancellation");

    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    std::fprintf(stderr, "step:main-before-app\n");
    std::fflush(stderr);
    QCoreApplication app(argc, argv);
    std::fprintf(stderr, "step:app\n");
    std::fflush(stderr);
    return run() ? 0 : 1;
}
