#include "app_workspace.h"

#include <cutpro/core/version.h>
#include <cutpro/media/ffmpeg_info.h>
#include <cutpro/render/rhi/rhi_context.h>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickImageProvider>
#include <QQuickStyle>
#include <QTimer>
#include <QVariantMap>

#include <string_view>

int main(int argc, char* argv[]) {
    bool smokeExit = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--smoke-exit") {
            smokeExit = true;
        }
    }

    // Validate FFmpeg LGPL compliance before initializing desktop studio
    if (!cutpro::media::isFfmpegLgplCompliant()) {
        return 2;
    }

    cutpro::render::ensureRenderShadersRegistered();
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    app.setWindowIcon(QIcon(QStringLiteral(":/branding/cutpro-256.png")));
    QCoreApplication::setApplicationName(QStringLiteral("CutPro"));
    QCoreApplication::setOrganizationName(QStringLiteral("CutPro"));
    QCoreApplication::setApplicationVersion(
        QString::fromUtf8(cutpro::core::versionString().data(),
                          static_cast<qsizetype>(cutpro::core::versionString().size())));

    cutpro::app::AppWorkspace workspace;
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &workspace, [&workspace]() {
        workspace.shutdown();
    });

    QQmlApplicationEngine engine;
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(1); },
        Qt::QueuedConnection);

    engine.addImageProvider(
        QString::fromLatin1(cutpro::app::TextPresetController::kImageProviderId),
        workspace.textPresets()->createImageProvider());
    engine.addImageProvider(
        QString::fromLatin1(cutpro::app::LibraryPreviews::kImageProviderId),
        workspace.library()->createImageProvider());
    engine.addImageProvider(
        QString::fromLatin1(cutpro::app::ColorMatchController::kImageProviderId),
        workspace.colorMatch()->createImageProvider());
    engine.addImageProvider(
        QString::fromLatin1(cutpro::app::FilmstripProvider::kImageProviderId),
        workspace.filmstrip()->createImageProvider());
    engine.setInitialProperties(QVariantMap{
        {QStringLiteral("workspace"), QVariant::fromValue(&workspace)},
    });
    engine.loadFromModule("CutPro.App", "Main");
    if (engine.rootObjects().isEmpty()) {
        workspace.shutdown();
        return 1;
    }

    if (smokeExit) {
        QTimer::singleShot(150, &app, [&workspace]() {
            workspace.shutdown();
            QCoreApplication::exit(0);
        });
    }

    const int exitCode = app.exec();
    workspace.shutdown();
    return exitCode;
}
