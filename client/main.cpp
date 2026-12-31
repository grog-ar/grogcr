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

    // B37: движок объявлен ПОСЛЕ pipeline/sources, значит уничтожается ПЕРВЫМ.
    // Иначе контекстные свойства умирают раньше QML-сцены и биндинги на выходе
    // читают уже нулевой videoPipeline ("Cannot read property … of null").
    // Конструктор VideoPipeline по-прежнему раньше загрузки Main.qml: именно он
    // создаёт приёмник и регистрирует QML-тип видеоповерхности.
    VideoSourceModel sources;
    VideoPipeline pipeline(&sources);
    // B22: приёмник держит СЫРОЙ указатель на QQuickItem (свойство "widget").
    // Гасим тракт до разрушения QML-сцены, пока поверхность ещё жива.
    // stop() идемпотентен — повторный вызов в ~VideoPipeline безопасен.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &pipeline, [&pipeline] {
        pipeline.stop();
    });
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("sourceModel", &sources);
    engine.rootContext()->setContextProperty("videoPipeline", &pipeline);

    engine.loadFromModule("Grogar", "Main");
    if (engine.rootObjects().isEmpty())
        return -1;

    return app.exec();
}
