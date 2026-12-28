#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSGRendererInterface>

#include <gst/gst.h>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "VideoPipeline.h"
#include "VideoSourceModel.h"

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // Логи (qInfo, GStreamer) идут в UTF-8; без этого консоль Windows показывает мохибейк.
    SetConsoleOutputCP(CP_UTF8);
#endif
    QGuiApplication app(argc, argv);
    gst_init(&argc, &argv);

#ifdef Q_OS_WIN
    const QString pluginDir = QDir(QCoreApplication::applicationDirPath()).filePath("gst-plugins");
    gst_registry_scan_path(gst_registry_get(), pluginDir.toUtf8().constData());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
#else
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
#endif

    QQmlApplicationEngine engine;
    VideoSourceModel sources;
    VideoPipeline pipeline(&sources);

    engine.rootContext()->setContextProperty("sourceModel", &sources);
    engine.rootContext()->setContextProperty("videoPipeline", &pipeline);

    engine.loadFromModule("Grogar", "Main");
    if (engine.rootObjects().isEmpty())
        return -1;

    return app.exec();
}
