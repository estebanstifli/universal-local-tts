// Linux: keys and clicks typed on the X server through the XTEST extension, for the tests that
// need the keyboard and the mouse to be used for real.

#include <QThread>

#include <cstdlib>
#include <cstring>

#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>
#include <xcb/xtest.h>

#include "support.h"

namespace desktoptest {

namespace {

struct Connection {
    Connection() : x(xcb_connect(nullptr, nullptr)) {
        if (x && xcb_connection_has_error(x)) {
            xcb_disconnect(x);
            x = nullptr;
        }
        if (x) root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
    }
    ~Connection() {
        if (x) xcb_disconnect(x);
    }
    bool fake(uint8_t type, uint8_t detail, int16_t at_x = 0, int16_t at_y = 0) {
        const xcb_void_cookie_t cookie = xcb_test_fake_input_checked(x, type, detail, XCB_CURRENT_TIME, root, at_x, at_y, 0);
        xcb_generic_error_t * const error = xcb_request_check(x, cookie);
        free(error);
        return error == nullptr;
    }
    xcb_connection_t * x;
    xcb_window_t root = 0;
};

}  // namespace

bool type_keys(const std::vector<quint32> & keysyms) {
    Connection connection;
    if (!connection.x) return false;
    xcb_key_symbols_t * const symbols = xcb_key_symbols_alloc(connection.x);
    std::vector<xcb_keycode_t> keycodes;
    for (const quint32 keysym : keysyms) {
        xcb_keycode_t * const found = xcb_key_symbols_get_keycode(symbols, keysym);
        if (found && found[0] != XCB_NO_SYMBOL) keycodes.push_back(found[0]);
        free(found);
    }
    xcb_key_symbols_free(symbols);
    if (keycodes.size() != keysyms.size()) return false;

    bool sent = true;
    for (const xcb_keycode_t keycode : keycodes) sent = connection.fake(XCB_KEY_PRESS, keycode) && sent;
    QThread::msleep(30);
    for (auto it = keycodes.rbegin(); it != keycodes.rend(); ++it) sent = connection.fake(XCB_KEY_RELEASE, *it) && sent;
    xcb_flush(connection.x);
    return sent;
}

void ask_to_close(quintptr window) {
    Connection connection;
    if (!connection.x) return;
    const auto atom = [&](const char * name) {
        xcb_intern_atom_reply_t * const reply =
            xcb_intern_atom_reply(connection.x, xcb_intern_atom(connection.x, 0, static_cast<uint16_t>(std::strlen(name)), name), nullptr);
        const xcb_atom_t value = reply ? reply->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
        free(reply);
        return value;
    };
    // What a pager or a task bar sends to the window manager for "close this window"; the window
    // manager then asks the window, as it does when its close button is pressed.
    xcb_client_message_event_t message{};
    message.response_type = XCB_CLIENT_MESSAGE;
    message.format = 32;
    message.window = static_cast<xcb_window_t>(window);
    message.type = atom("_NET_CLOSE_WINDOW");
    message.data.data32[0] = XCB_CURRENT_TIME;
    message.data.data32[1] = 2;  // the request comes from a pager
    xcb_send_event(connection.x, 0, connection.root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   reinterpret_cast<const char *>(&message));
    xcb_flush(connection.x);
    // The request is on its way before the connection is closed.
    free(xcb_get_input_focus_reply(connection.x, xcb_get_input_focus(connection.x), nullptr));
}

bool click_at(const QPoint & position) {
    Connection connection;
    if (!connection.x) return false;
    bool sent = connection.fake(XCB_MOTION_NOTIFY, 0, static_cast<int16_t>(position.x()), static_cast<int16_t>(position.y()));
    sent = connection.fake(XCB_BUTTON_PRESS, 1) && sent;
    QThread::msleep(30);
    sent = connection.fake(XCB_BUTTON_RELEASE, 1) && sent;
    xcb_flush(connection.x);
    return sent;
}

}  // namespace desktoptest
