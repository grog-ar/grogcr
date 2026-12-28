#include "X11Capture.h"

#include <QCoreApplication>

#include <cstdlib>
#include <cstring>

#include <xcb/xcb.h>

namespace {

// Короткоживущее соединение на каждый вызов: локальный сокет, дёшево.
struct Connection
{
    xcb_connection_t *conn = nullptr;
    xcb_window_t root = 0;

    Connection()
    {
        conn = xcb_connect(nullptr, nullptr);
        if (xcb_connection_has_error(conn)) {
            xcb_disconnect(conn);
            conn = nullptr;
            return;
        }
        root = xcb_setup_roots_iterator(xcb_get_setup(conn)).data->root;
    }
    ~Connection()
    {
        if (conn)
            xcb_disconnect(conn);
    }
};

xcb_atom_t internAtom(xcb_connection_t *conn, const char *name)
{
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(
        conn,
        xcb_intern_atom(conn, 0, static_cast<uint16_t>(std::strlen(name)), name),
        nullptr);
    if (!reply)
        return XCB_NONE;
    const xcb_atom_t atom = reply->atom;
    std::free(reply);
    return atom;
}

QString windowName(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t netWmName,
                   xcb_atom_t utf8String, xcb_atom_t wmName)
{
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        conn, xcb_get_property(conn, 0, window, netWmName, utf8String, 0, 1024), nullptr);
    if (reply) {
        const int length = xcb_get_property_value_length(reply);
        if (length > 0) {
            const QString name = QString::fromUtf8(
                static_cast<const char *>(xcb_get_property_value(reply)), length);
            std::free(reply);
            return name;
        }
        std::free(reply);
    }

    reply = xcb_get_property_reply(
        conn, xcb_get_property(conn, 0, window, wmName, XCB_ATOM_STRING, 0, 1024), nullptr);
    if (!reply)
        return {};
    const int length = xcb_get_property_value_length(reply);
    const QString name =
        length > 0
            ? QString::fromLatin1(static_cast<const char *>(xcb_get_property_value(reply)), length)
            : QString();
    std::free(reply);
    return name;
}

bool isCapturableType(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t wmWindowType,
                      const QVector<xcb_atom_t> &skipTypes)
{
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        conn, xcb_get_property(conn, 0, window, wmWindowType, XCB_ATOM_ATOM, 0, 32), nullptr);
    if (!reply)
        return true;
    const auto *types = static_cast<const xcb_atom_t *>(xcb_get_property_value(reply));
    const int count = xcb_get_property_value_length(reply) / static_cast<int>(sizeof(xcb_atom_t));
    bool capturable = true;
    for (int i = 0; i < count; ++i) {
        if (skipTypes.contains(types[i])) {
            capturable = false;
            break;
        }
    }
    std::free(reply);
    return capturable;
}

bool isHidden(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t netWmState,
              xcb_atom_t hiddenAtom)
{
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        conn, xcb_get_property(conn, 0, window, netWmState, XCB_ATOM_ATOM, 0, 32), nullptr);
    if (!reply)
        return false;
    const auto *states = static_cast<const xcb_atom_t *>(xcb_get_property_value(reply));
    const int count = xcb_get_property_value_length(reply) / static_cast<int>(sizeof(xcb_atom_t));
    bool hidden = false;
    for (int i = 0; i < count; ++i) {
        if (states[i] == hiddenAtom) {
            hidden = true;
            break;
        }
    }
    std::free(reply);
    return hidden;
}

bool isOwnWindow(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t netWmPid)
{
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        conn, xcb_get_property(conn, 0, window, netWmPid, XCB_ATOM_CARDINAL, 0, 1), nullptr);
    if (!reply)
        return false;
    const bool own =
        xcb_get_property_value_length(reply) >= static_cast<int>(sizeof(quint32))
        && *static_cast<const quint32 *>(xcb_get_property_value(reply))
            == static_cast<quint32>(QCoreApplication::applicationPid());
    std::free(reply);
    return own;
}

QRect geometry(xcb_connection_t *conn, xcb_window_t window, xcb_window_t root)
{
    xcb_get_geometry_reply_t *geom =
        xcb_get_geometry_reply(conn, xcb_get_geometry(conn, window), nullptr);
    if (!geom)
        return {};
    // Координаты клиентского окна относительны рамки WM — переводим в корневые.
    xcb_translate_coordinates_reply_t *pos = xcb_translate_coordinates_reply(
        conn, xcb_translate_coordinates(conn, window, root, 0, 0), nullptr);
    QRect rect;
    if (pos) {
        rect = QRect(pos->dst_x, pos->dst_y, geom->width, geom->height);
        std::free(pos);
    }
    std::free(geom);
    return rect;
}

} // namespace

QVector<X11WindowInfo> X11Capture::windows()
{
    Connection cx;
    if (!cx.conn)
        return {};

    const xcb_atom_t clientList = internAtom(cx.conn, "_NET_CLIENT_LIST");
    const xcb_atom_t netWmName = internAtom(cx.conn, "_NET_WM_NAME");
    const xcb_atom_t utf8String = internAtom(cx.conn, "UTF8_STRING");
    const xcb_atom_t wmName = internAtom(cx.conn, "WM_NAME");
    const xcb_atom_t wmWindowType = internAtom(cx.conn, "_NET_WM_WINDOW_TYPE");
    const xcb_atom_t netWmPid = internAtom(cx.conn, "_NET_WM_PID");
    const xcb_atom_t netWmState = internAtom(cx.conn, "_NET_WM_STATE");
    const xcb_atom_t hiddenAtom = internAtom(cx.conn, "_NET_WM_STATE_HIDDEN");
    const QVector<xcb_atom_t> skipTypes{
        internAtom(cx.conn, "_NET_WM_WINDOW_TYPE_DESKTOP"),
        internAtom(cx.conn, "_NET_WM_WINDOW_TYPE_DOCK"),
        internAtom(cx.conn, "_NET_WM_WINDOW_TYPE_TOOLBAR"),
        internAtom(cx.conn, "_NET_WM_WINDOW_TYPE_MENU"),
        internAtom(cx.conn, "_NET_WM_WINDOW_TYPE_SPLASH"),
    };

    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        cx.conn, xcb_get_property(cx.conn, 0, cx.root, clientList, XCB_ATOM_WINDOW, 0, 4096),
        nullptr);
    if (!reply)
        return {};

    QVector<X11WindowInfo> result;
    const auto *ids = static_cast<const xcb_window_t *>(xcb_get_property_value(reply));
    const int count = xcb_get_property_value_length(reply) / static_cast<int>(sizeof(xcb_window_t));
    for (int i = 0; i < count; ++i) {
        const xcb_window_t id = ids[i];
        if (isOwnWindow(cx.conn, id, netWmPid))
            continue;
        if (!isCapturableType(cx.conn, id, wmWindowType, skipTypes))
            continue;
        // Свёрнутое окно отдаёт устаревшую геометрию: в списке оно бесполезно.
        if (isHidden(cx.conn, id, netWmState, hiddenAtom))
            continue;
        const QString name = windowName(cx.conn, id, netWmName, utf8String, wmName);
        if (name.isEmpty())
            continue;
        const QRect rect = geometry(cx.conn, id, cx.root);
        if (rect.isEmpty())
            continue;
        result.append({ id, name, rect });
    }
    std::free(reply);
    return result;
}

QRect X11Capture::windowGeometry(quint32 id)
{
    Connection cx;
    if (!cx.conn)
        return {};
    return geometry(cx.conn, static_cast<xcb_window_t>(id), cx.root);
}
