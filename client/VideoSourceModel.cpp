#include "VideoSourceModel.h"

#include <QGuiApplication>
#include <QHash>
#include <QScreen>

#ifdef GROGAR_HAVE_PORTAL
#include "ScreenCastPortal.h"
#endif

#ifdef GROGAR_HAVE_X11
#include "X11Capture.h"
#endif

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#include <string>
#endif

namespace {

#ifdef Q_OS_WIN
struct MonitorRecord
{
    quint64 handle = 0;
    QString deviceName;
    QSize size;
};

BOOL CALLBACK appendMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM user)
{
    auto *records = reinterpret_cast<QVector<MonitorRecord> *>(user);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        records->append({ reinterpret_cast<quint64>(monitor),
                          QString::fromWCharArray(info.szDevice),
                          QSize(info.rcMonitor.right - info.rcMonitor.left,
                                info.rcMonitor.bottom - info.rcMonitor.top) });
    }
    return TRUE;
}

struct WindowRecord
{
    quint64 handle = 0;
    QString title;
};

BOOL CALLBACK appendWindow(HWND window, LPARAM user)
{
    auto *records = reinterpret_cast<QVector<WindowRecord> *>(user);

    if (!IsWindowVisible(window))
        return TRUE;

    // B33: свёрнутое окно кадров не отдаёт — выбор такого пункта даёт лишь
    // ошибку по таймауту хелпера. В список не берём.
    if (IsIconic(window))
        return TRUE;

    wchar_t className[64]{};
    GetClassNameW(window, className, 64);
    if (wcscmp(className, L"Progman") == 0 || wcscmp(className, L"WorkerW") == 0
        || wcscmp(className, L"Shell_TrayWnd") == 0)
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId())
        return TRUE;

    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        return TRUE;

    // Приостановленные UWP-окна невидимы, но EnumWindows их отдаёт: без фильтра
    // в списке были бы пункты, захват которых даёт чёрный кадр.
    DWORD cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked != 0)
        return TRUE;

    const int length = GetWindowTextLengthW(window);
    if (length <= 0)
        return TRUE;
    std::wstring buffer(static_cast<size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(window, buffer.data(), length + 1);
    const QString title = QString::fromWCharArray(buffer.data(), copied);
    if (title.isEmpty())
        return TRUE;

    records->append({ reinterpret_cast<quint64>(window), title });
    return TRUE;
}
#endif

} // namespace

VideoSourceModel::VideoSourceModel(QObject *parent)
    : QAbstractListModel(parent)
{
    monitor_ = gst_device_monitor_new();
    gst_device_monitor_add_filter(monitor_, "Source/Video", nullptr);
    if (!gst_device_monitor_start(monitor_)) {
        gst_object_unref(monitor_);
        monitor_ = nullptr;
    }
    refresh();
}

VideoSourceModel::~VideoSourceModel()
{
    clearEntries();
    if (monitor_) {
        gst_device_monitor_stop(monitor_);
        gst_object_unref(monitor_);
    }
}

void VideoSourceModel::clearEntries()
{
    for (const Entry &entry : entries_) {
        if (entry.device)
            gst_object_unref(entry.device);
    }
    entries_.clear();
}

int VideoSourceModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

QVariant VideoSourceModel::data(const QModelIndex &index, int role) const
{
    if (index.row() < 0 || index.row() >= entries_.size())
        return {};

    const Entry &entry = entries_[index.row()];
    switch (role) {
    case NameRole:
        return entry.name;
    case KindRole:
        return entry.kind;
    default:
        return {};
    }
}

QHash<int, QByteArray> VideoSourceModel::roleNames() const
{
    return { { NameRole, QByteArrayLiteral("name") },
             { KindRole, QByteArrayLiteral("kind") } };
}

void VideoSourceModel::refresh()
{
    beginResetModel();
    clearEntries();

    if (monitor_) {
        GList *devices = gst_device_monitor_get_devices(monitor_);

        // Одну и ту же камеру GStreamer отдаёт через несколько провайдеров
        // (ksvideosrc и mfvideosrc). Оставляем по одному устройству на имя,
        // предпочитая MediaFoundation.
        QHash<QString, GstDevice *> picked;
        QHash<QString, bool> pickedIsMf;
        QVector<QString> order;

        for (GList *it = devices; it != nullptr; it = it->next) {
            auto *device = GST_DEVICE(it->data);
            gchar *displayName = gst_device_get_display_name(device);
            const QString name = QString::fromUtf8(displayName ? displayName : "Камера");
            g_free(displayName);

            GstStructure *props = gst_device_get_properties(device);
            const gchar *api = props ? gst_structure_get_string(props, "device.api") : nullptr;
            const bool isMf = api != nullptr && qstrcmp(api, "mediafoundation") == 0;
            if (props)
                gst_structure_free(props);

            if (!picked.contains(name)) {
                picked.insert(name, GST_DEVICE(gst_object_ref(device)));
                pickedIsMf.insert(name, isMf);
                order.append(name);
            } else if (isMf && !pickedIsMf.value(name)) {
                gst_object_unref(picked.value(name));
                picked.insert(name, GST_DEVICE(gst_object_ref(device)));
                pickedIsMf.insert(name, true);
            }
        }
        g_list_free_full(devices, gst_object_unref);

        for (const QString &name : order) {
            Entry entry;
            entry.name = name;
            entry.kind = QStringLiteral("камера");
            entry.device = picked.take(name);
            entries_.append(entry);
        }
    }

#ifdef Q_OS_WIN
    QVector<MonitorRecord> records;
    EnumDisplayMonitors(nullptr, nullptr, appendMonitor, reinterpret_cast<LPARAM>(&records));

    int ordinal = 0;
    for (const MonitorRecord &record : records) {
        QString label = QStringLiteral("Экран %1").arg(++ordinal);
        const auto screens = QGuiApplication::screens();
        for (QScreen *screen : screens) {
            if (screen->name() == record.deviceName) {
                label = QStringLiteral("Экран %1 (%2)").arg(ordinal).arg(screen->name());
                break;
            }
        }

        Entry entry;
        entry.kind = QStringLiteral("экран");
        entry.monitorHandle = record.handle;
        entry.name = QStringLiteral("%1 — %2×%3")
                         .arg(label)
                         .arg(record.size.width())
                         .arg(record.size.height());
        entries_.append(entry);
    }

    QVector<WindowRecord> windows;
    EnumWindows(appendWindow, reinterpret_cast<LPARAM>(&windows));
    for (const WindowRecord &record : windows) {
        Entry entry;
        entry.kind = QStringLiteral("окно");
        entry.windowHandle = record.handle;
        entry.name = record.title;
        entries_.append(entry);
    }
#endif

#ifdef GROGAR_HAVE_X11
    // X11-сессия без портала (XFCE и т.п.): экраны и окна захватываются ximagesrc.
    if (QGuiApplication::platformName() == QLatin1StringView("xcb")) {
        int ordinal = 0;
        const auto screens = QGuiApplication::screens();
        for (QScreen *screen : screens) {
            // ximagesrc работает в пикселях X-сервера, Qt отдаёт геометрию
            // в device-independent pixels — возвращаем нативный масштаб.
            const qreal dpr = screen->devicePixelRatio();
            const QRect geom(screen->geometry().topLeft() * dpr,
                             screen->geometry().size() * dpr);
            Entry entry;
            entry.kind = QStringLiteral("экран");
            entry.x11Region = geom;
            entry.name = QStringLiteral("Экран %1 (X11) — %2×%3")
                             .arg(++ordinal)
                             .arg(geom.width())
                             .arg(geom.height());
            entries_.append(entry);
        }

        const auto windows = X11Capture::windows();
        for (const X11WindowInfo &window : windows) {
            Entry entry;
            entry.kind = QStringLiteral("окно X11");
            entry.name = window.name;
            entry.x11WindowId = window.id;
            entry.x11Region = window.geometry;
            entries_.append(entry);
        }
    }
#endif

#ifdef GROGAR_HAVE_PORTAL
    if (QGuiApplication::platformName() != QLatin1StringView("xcb")) {
        Entry screenEntry;
        screenEntry.name = QStringLiteral("Экран (системный диалог)");
        screenEntry.kind = QStringLiteral("экран");
        screenEntry.portalTypes = ScreenCastPortal::Monitor;
        entries_.append(screenEntry);

        Entry windowEntry;
        windowEntry.name = QStringLiteral("Окно (системный диалог)");
        windowEntry.kind = QStringLiteral("окно");
        windowEntry.portalTypes = ScreenCastPortal::Window;
        entries_.append(windowEntry);
    }
#endif

    endResetModel();
}

QString VideoSourceModel::nameAt(int row) const
{
    if (row < 0 || row >= entries_.size())
        return {};
    return entries_[row].name;
}

quint32 VideoSourceModel::portalTypes(int row) const
{
    if (row < 0 || row >= entries_.size())
        return 0;
    return entries_[row].portalTypes;
}

quint32 VideoSourceModel::x11WindowAt(int row) const
{
    if (row < 0 || row >= entries_.size())
        return 0;
    return entries_[row].x11WindowId;
}

quint64 VideoSourceModel::windowHandleAt(int row) const
{
    if (row < 0 || row >= entries_.size())
        return 0;
    return entries_[row].windowHandle;
}

GstElement *VideoSourceModel::createElement(int row) const
{
    if (row < 0 || row >= entries_.size())
        return nullptr;

    const Entry &entry = entries_[row];
    if (entry.device)
        return gst_device_create_element(entry.device, nullptr);

    if (entry.monitorHandle != 0) {
        GstElement *source = gst_element_factory_make("d3d11screencapturesrc", nullptr);
        if (source) {
            g_object_set(source,
                         "monitor-handle", static_cast<guint64>(entry.monitorHandle),
                         "show-cursor", TRUE,
                         nullptr);
        }
        return source;
    }

#ifdef GROGAR_HAVE_X11
    if (entry.x11WindowId != 0) {
        // Окно вырезается из полного кадра через videocrop в VideoPipeline:
        // ximagesrc не пересогласовывает caps при смене региона на лету.
        return gst_element_factory_make("ximagesrc", nullptr);
    }
    if (entry.x11Region.isValid()) {
        GstElement *source = gst_element_factory_make("ximagesrc", nullptr);
        if (source) {
            const QRect &region = entry.x11Region;
            g_object_set(source,
                         "startx", region.x(),
                         "starty", region.y(),
                         "endx", region.right(),
                         "endy", region.bottom(),
                         nullptr);
        }
        return source;
    }
#endif

    return nullptr;
}
