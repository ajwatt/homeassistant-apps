#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/cec.h>
#include <libcec/cecc.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <wayland-client.h>

#include "fake-input-client.h"

static volatile sig_atomic_t stopping;

static void stop(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void bind_input(void *data, struct wl_registry *registry, uint32_t name,
                       const char *interface, uint32_t version)
{
    struct org_kde_kwin_fake_input **input = data;
    if (version >= 4 && strcmp(interface, org_kde_kwin_fake_input_interface.name) == 0) {
        *input = wl_registry_bind(registry, name, &org_kde_kwin_fake_input_interface, 4);
    }
}

static void remove_global(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {bind_input, remove_global};

static uint32_t remote_key(unsigned char button)
{
    switch (button) {
    case CEC_OP_UI_CMD_UP: return KEY_UP;
    case CEC_OP_UI_CMD_DOWN: return KEY_DOWN;
    case CEC_OP_UI_CMD_LEFT: return KEY_LEFT;
    case CEC_OP_UI_CMD_RIGHT: return KEY_RIGHT;
    case CEC_OP_UI_CMD_SELECT: return KEY_ENTER;
    case CEC_OP_UI_CMD_BACK: return KEY_ESC;
    case CEC_OP_UI_CMD_DEVICE_ROOT_MENU:
    case CEC_OP_UI_CMD_CONTENTS_MENU: return KEY_LEFTMETA;
    default: return KEY_RESERVED;
    }
}

static int connected_address(const char *path, __u16 *address)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;

    int result = ioctl(fd, CEC_ADAP_G_PHYS_ADDR, address);
    struct cec_log_addrs addresses;
    if (result == 0 && *address != CEC_PHYS_ADDR_INVALID)
        result = ioctl(fd, CEC_ADAP_G_LOG_ADDRS, &addresses);
    else if (result == 0) {
        errno = ENOLINK;
        result = -1;
    }
    if (result == 0 && addresses.num_log_addrs &&
        strncmp(addresses.osd_name, "Bigscreen", sizeof(addresses.osd_name)) != 0) {
        errno = EBUSY;
        result = -1;
    }
    int saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return result;
}

struct bridge_callbacks {
    int key_pipe;
    bool debug;
    bool received_key;
    bool ok_hold_navigation;
};

static void log_cec(void *data, const cec_log_message *message)
{
    const struct bridge_callbacks *callbacks = data;
    if (message->level <= CEC_LOG_WARNING ||
        (callbacks->debug && message->level == CEC_LOG_NOTICE))
        fprintf(stderr, "libCEC: %s\n", message->message);
}

static void log_command(void *data, const cec_command *command)
{
    const struct bridge_callbacks *callbacks = data;
    if (callbacks->debug && command->opcode_set) {
        fprintf(stderr, "HDMI-CEC RX %x -> %x opcode 0x%02x.\n",
                (unsigned int)command->initiator, (unsigned int)command->destination,
                (unsigned int)command->opcode);
    }
}

static void queue_key(void *data, const cec_keypress *keypress)
{
    struct bridge_callbacks *callbacks = data;
    uint32_t key = remote_key(keypress->keycode);
    if (callbacks->debug || !callbacks->received_key) {
        fprintf(stderr, "Received HDMI-CEC button 0x%02x, duration %u ms%s.\n",
                (unsigned int)keypress->keycode, (unsigned int)keypress->duration,
                key == KEY_RESERVED ? " (no Bigscreen mapping)" : "");
        callbacks->received_key = true;
    }
    if (key == KEY_RESERVED)
        return;

    if (callbacks->ok_hold_navigation && keypress->keycode == CEC_USER_CONTROL_CODE_SELECT) {
        // Wait for release so a hold never also selects the focused item.
        if (keypress->duration == 0)
            return;

        cec_user_control_code action = CEC_USER_CONTROL_CODE_SELECT;
        if (keypress->duration >= 1500)
            action = CEC_USER_CONTROL_CODE_ROOT_MENU;
        else if (keypress->duration >= 700)
            action = CEC_USER_CONTROL_CODE_EXIT;
        const cec_keypress tap[] = {
            { .keycode = action, .duration = 0 },
            { .keycode = action, .duration = keypress->duration },
        };
        if (write(callbacks->key_pipe, tap, sizeof(tap)) < 0)
            perror("Queue HDMI-CEC navigation key");
        return;
    }
    if (write(callbacks->key_pipe, keypress, sizeof(*keypress)) < 0)
        perror("Queue HDMI-CEC key");
}

static int receive_buttons(int key_pipe, struct wl_display *display,
                           struct org_kde_kwin_fake_input *input)
{
    // libCEC reports press with duration zero and release with elapsed time.
    uint32_t held_key = KEY_RESERVED;
    bool forwarded_button = false;
    struct pollfd peers[] = {
        { .fd = key_pipe, .events = POLLIN },
        { .fd = wl_display_get_fd(display), .events = POLLIN },
    };

    while (!stopping) {
        int ready = poll(peers, 2, held_key == KEY_RESERVED ? 1000 : 2000);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (peers[1].revents && wl_display_dispatch(display) < 0)
            return -1;

        uint32_t next_key = KEY_RESERVED;
        if (ready != 0) {
            if (!(peers[0].revents & POLLIN))
                continue;
            cec_keypress keypress;
            if (read(key_pipe, &keypress, sizeof(keypress)) != sizeof(keypress))
                return -1;
            uint32_t key = remote_key(keypress.keycode);
            if (keypress.duration == 0)
                next_key = key;
            else if (key != held_key)
                continue;
        }

        if (next_key == held_key)
            continue;
        if (held_key != KEY_RESERVED)
            org_kde_kwin_fake_input_keyboard_key(input, held_key, WL_KEYBOARD_KEY_STATE_RELEASED);
        if (next_key != KEY_RESERVED)
            org_kde_kwin_fake_input_keyboard_key(input, next_key, WL_KEYBOARD_KEY_STATE_PRESSED);
        held_key = next_key;
        if (wl_display_flush(display) < 0)
            return -1;
        if (held_key != KEY_RESERVED && !forwarded_button) {
            fprintf(stderr, "Sent the first HDMI-CEC key to KWin.\n");
            forwarded_button = true;
        }
    }
    return 0;
}

static int listen_for_cec(const char *device, struct wl_display *display,
                          struct org_kde_kwin_fake_input *input)
{
    bool automatic = strcmp(device, "auto") == 0;
    const char *path = strcmp(device, "cec1") == 0 ? "/dev/cec1" : "/dev/cec0";
    __u16 physical_address;
    int result = connected_address(path, &physical_address);
    if (result < 0 && automatic && errno != EBUSY) {
        path = "/dev/cec1";
        result = connected_address(path, &physical_address);
    }
    if (result < 0) {
        fprintf(stderr, "HDMI-CEC adapter %s is unavailable: %s.\n", path, strerror(errno));
        return -1;
    }

    int key_pipe[2];
    if (pipe2(key_pipe, O_CLOEXEC | O_NONBLOCK) < 0) {
        perror("Create HDMI-CEC key queue");
        return -1;
    }
    const char *debug = getenv("CEC_DEBUG");
    const char *ok_hold_navigation = getenv("CEC_OK_HOLD_NAVIGATION");
    struct bridge_callbacks callback_data = {
        .key_pipe = key_pipe[1],
        .debug = debug && strcmp(debug, "1") == 0,
        .ok_hold_navigation = ok_hold_navigation && strcmp(ok_hold_navigation, "1") == 0,
    };
    ICECCallbacks callbacks = {
        .logMessage = log_cec,
        .keyPress = queue_key,
        .commandReceived = log_command,
    };
    libcec_configuration config;
    libcec_clear_configuration(&config);
    snprintf(config.strDeviceName, sizeof(config.strDeviceName), "Bigscreen");
    config.deviceTypes.types[0] = CEC_DEVICE_TYPE_PLAYBACK_DEVICE;
    config.iPhysicalAddress = physical_address;
    config.bActivateSource = 1;
    config.bPowerOffOnStandby = 0;
    memset(&config.powerOffDevices, 0, sizeof(config.powerOffDevices));
    config.powerOffDevices.primary = CECDEVICE_UNKNOWN;
    config.callbackParam = &callback_data;
    config.callbacks = &callbacks;

    libcec_connection_t connection = libcec_initialise(&config);
    result = -1;
    if (!connection) {
        fprintf(stderr, "Could not initialize libCEC.\n");
    } else {
        if (libcec_open(connection, path, 5000)) {
            uint32_t vendor = libcec_get_device_vendor_id(connection, CECDEVICE_TV);
            fprintf(stderr, "Listening for HDMI-CEC remote buttons on %s via libCEC (TV vendor 0x%06x).\n",
                    path, (unsigned int)vendor);
            result = receive_buttons(key_pipe[0], display, input);
            if (result < 0 && !stopping)
                perror("Forward HDMI-CEC buttons");
            libcec_close(connection);
        } else {
            fprintf(stderr, "libCEC could not open %s as a playback device.\n", path);
        }
        libcec_destroy(connection);
    }
    close(key_pipe[1]);
    close(key_pipe[0]);
    return result;
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "auto") && strcmp(argv[1], "cec0") &&
                     strcmp(argv[1], "cec1"))) {
        fprintf(stderr, "Usage: cec-bridge auto|cec0|cec1\n");
        return 1;
    }
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    struct wl_display *display = wl_display_connect(NULL);
    if (!display) {
        perror("Connect to KWin");
        return 1;
    }

    struct org_kde_kwin_fake_input *input = NULL;
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &input);
    if (wl_display_roundtrip(display) < 0) {
        perror("Read KWin's Wayland interfaces");
        wl_display_disconnect(display);
        return 1;
    }
    if (!input) {
        fprintf(stderr, "KWin did not expose org_kde_kwin_fake_input version 4 or newer to the CEC bridge.\n");
        wl_display_disconnect(display);
        return 1;
    }
    org_kde_kwin_fake_input_authenticate(input, "Plasma Bigscreen HDMI-CEC", "TV remote");
    if (wl_display_roundtrip(display) < 0) {
        perror("Initialize KWin remote input");
        wl_display_disconnect(display);
        return 1;
    }

    int result = listen_for_cec(argv[1], display, input);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return result < 0 && !stopping ? 1 : 0;
}
