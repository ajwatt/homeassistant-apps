#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <linux/cec.h>
#include <linux/cec-funcs.h>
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

static int open_connected_adapter(const char *path)
{
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;

    __u16 address;
    if (ioctl(fd, CEC_ADAP_G_PHYS_ADDR, &address) == 0 && address != CEC_PHYS_ADDR_INVALID)
        return fd;

    close(fd);
    errno = ENOLINK;
    return -1;
}

static bool transmit_message(int fd, struct cec_msg *message, const char *description)
{
    if (ioctl(fd, CEC_TRANSMIT, message) < 0) {
        perror(description);
        return false;
    }
    if (message->tx_status && !(message->tx_status & CEC_TX_STATUS_OK)) {
        fprintf(stderr, "%s failed (transmit status 0x%02x).\n",
                description, (unsigned int)message->tx_status);
        return false;
    }
    return true;
}

static bool report_active_source(int fd, __u8 logical_address)
{
    __u16 physical_address;
    if (ioctl(fd, CEC_ADAP_G_PHYS_ADDR, &physical_address) < 0 ||
        physical_address == CEC_PHYS_ADDR_INVALID)
        return false;

    struct cec_msg response;
    cec_msg_init(&response, logical_address, CEC_LOG_ADDR_BROADCAST);
    cec_msg_active_source(&response, physical_address);
    return transmit_message(fd, &response, "HDMI-CEC active source announcement");
}

static bool report_menu_status(int fd, __u8 source, __u8 destination, bool menu_active)
{
    struct cec_msg response;
    cec_msg_init(&response, source, destination);
    cec_msg_menu_status(&response, menu_active ? CEC_OP_MENU_STATE_ACTIVATED : CEC_OP_MENU_STATE_DEACTIVATED);
    return transmit_message(fd, &response, "HDMI-CEC menu status");
}

static int receive_buttons(int fd, struct wl_display *display,
                           struct org_kde_kwin_fake_input *input, __u8 logical_address, bool debug)
{
    uint32_t held_key = KEY_RESERVED;
    bool active_source = true;
    bool menu_active = true;
    bool received_button = false;
    bool forwarded_button = false;
    struct pollfd peers[] = {
        { .fd = fd, .events = POLLIN },
        { .fd = wl_display_get_fd(display), .events = POLLIN },
    };

    while (!stopping) {
        // Release the key if the TV does not send a release message.
        int ready = poll(peers, 2, held_key == KEY_RESERVED ? 1000 : 550);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (peers[1].revents && wl_display_dispatch(display) < 0)
            return -1;
        if (peers[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            errno = EIO;
            return -1;
        }

        uint32_t key = KEY_RESERVED;
        if (ready != 0) {
            if (!(peers[0].revents & POLLIN))
                continue;
            struct cec_msg message = {0};
            if (ioctl(fd, CEC_RECEIVE, &message) < 0) {
                if (errno == EAGAIN || errno == EINTR)
                    continue;
                return -1;
            }
            if (!(message.rx_status & CEC_RX_STATUS_OK) || message.len < 2)
                continue;
            __u8 initiator = cec_msg_initiator(&message);
            __u8 destination = cec_msg_destination(&message);
            if (debug) {
                fprintf(stderr, "HDMI-CEC RX %x -> %x opcode 0x%02x.\n",
                        (unsigned int)initiator, (unsigned int)destination,
                        (unsigned int)message.msg[1]);
            }

            switch (message.msg[1]) {
            case CEC_MSG_SET_STREAM_PATH: {
                __u16 address;
                active_source = message.len >= 4 &&
                    ioctl(fd, CEC_ADAP_G_PHYS_ADDR, &address) == 0 &&
                    address != CEC_PHYS_ADDR_INVALID &&
                    address == (message.msg[2] << 8 | message.msg[3]);
                if (active_source) {
                    menu_active = true;
                    if (report_active_source(fd, logical_address))
                        report_menu_status(fd, logical_address, CEC_LOG_ADDR_TV, menu_active);
                }
                continue;
            }
            case CEC_MSG_ACTIVE_SOURCE:
            case CEC_MSG_STANDBY:
                active_source = false;
                continue;
            case CEC_MSG_REQUEST_ACTIVE_SOURCE:
                if (active_source)
                    report_active_source(fd, logical_address);
                continue;
            case CEC_MSG_MENU_REQUEST:
                if (destination != logical_address || initiator == CEC_LOG_ADDR_UNREGISTERED ||
                    message.len < 3 || message.msg[2] > CEC_OP_MENU_REQUEST_QUERY)
                    continue;
                if (message.msg[2] != CEC_OP_MENU_REQUEST_QUERY)
                    menu_active = message.msg[2] == CEC_OP_MENU_REQUEST_ACTIVATE;
                report_menu_status(fd, destination, initiator, menu_active && active_source);
                continue;
            case CEC_MSG_GIVE_DEVICE_POWER_STATUS: {
                if (destination != logical_address || initiator == CEC_LOG_ADDR_UNREGISTERED)
                    continue;
                struct cec_msg response;
                cec_msg_init(&response, destination, initiator);
                cec_msg_report_power_status(&response, CEC_OP_POWER_STATUS_ON);
                transmit_message(fd, &response, "HDMI-CEC playback power status");
                continue;
            }
            case CEC_MSG_USER_CONTROL_PRESSED:
                if (message.len < 3)
                    continue;
                key = remote_key(message.msg[2]);
                if (!received_button) {
                    fprintf(stderr, "Received HDMI-CEC button 0x%02x from device %u%s.\n",
                            (unsigned int)message.msg[2], (unsigned int)initiator,
                            key == KEY_RESERVED ? " (no Bigscreen mapping)" : "");
                    received_button = true;
                }
                if (key == KEY_RESERVED)
                    continue;
                active_source = true;
                break;
            case CEC_MSG_USER_CONTROL_RELEASED:
                break;
            default:
                continue;
            }
        }

        if (key == held_key)
            continue;
        if (held_key != KEY_RESERVED)
            org_kde_kwin_fake_input_keyboard_key(input, held_key, WL_KEYBOARD_KEY_STATE_RELEASED);
        if (key != KEY_RESERVED)
            org_kde_kwin_fake_input_keyboard_key(input, key, WL_KEYBOARD_KEY_STATE_PRESSED);
        held_key = key;
        if (wl_display_flush(display) < 0)
            return -1;
        if (key != KEY_RESERVED && !forwarded_button) {
            fprintf(stderr, "Sent the first HDMI-CEC key to KWin.\n");
            forwarded_button = true;
        }
    }
    return 0;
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

    bool automatic = strcmp(argv[1], "auto") == 0;
    const char *path = strcmp(argv[1], "cec1") == 0 ? "/dev/cec1" : "/dev/cec0";
    int fd = open_connected_adapter(path);
    if (fd < 0 && automatic) {
        path = "/dev/cec1";
        fd = open_connected_adapter(path);
    }
    if (fd < 0) {
        fprintf(stderr, "CEC adapter %s is unavailable: %s. Select the Pi's input on the TV and restart the app.\n",
                argv[1], strerror(errno));
        wl_display_disconnect(display);
        return 1;
    }

    const __u32 mode = CEC_MODE_INITIATOR | CEC_MODE_FOLLOWER;
    struct cec_log_addrs addresses = {0};
    bool registered_here = false;
    int result = 1;
    if (ioctl(fd, CEC_S_MODE, &mode) < 0 || ioctl(fd, CEC_ADAP_G_LOG_ADDRS, &addresses) < 0) {
        perror("Set up HDMI-CEC adapter");
        goto done;
    }
    if (!addresses.num_log_addrs) {
        addresses.num_log_addrs = 1;
        addresses.cec_version = CEC_OP_CEC_VERSION_1_4;
        addresses.vendor_id = CEC_VENDOR_ID_NONE;
        addresses.primary_device_type[0] = CEC_OP_PRIM_DEVTYPE_PLAYBACK;
        addresses.log_addr_type[0] = CEC_LOG_ADDR_TYPE_PLAYBACK;
        addresses.all_device_types[0] = CEC_OP_ALL_DEVTYPE_PLAYBACK;
        snprintf(addresses.osd_name, sizeof(addresses.osd_name), "Bigscreen");
        if (ioctl(fd, CEC_ADAP_S_LOG_ADDRS, &addresses) < 0) {
            perror("Register Bigscreen as an HDMI-CEC playback device");
            goto done;
        }
    } else if (strcmp(addresses.osd_name, "Bigscreen") != 0 ||
               addresses.log_addr_type[0] != CEC_LOG_ADDR_TYPE_PLAYBACK) {
        fprintf(stderr, "%s is already configured by another CEC client.\n", path);
        goto done;
    }
    registered_here = true;

    // Finish claiming an address and announce the source before polling for buttons.
    if (ioctl(fd, CEC_ADAP_G_LOG_ADDRS, &addresses) < 0) {
        perror("Read Bigscreen HDMI-CEC logical address");
        goto done;
    }
    if (!addresses.log_addr_mask || addresses.log_addr[0] >= CEC_LOG_ADDR_UNREGISTERED) {
        fprintf(stderr, "%s did not claim an HDMI-CEC playback address.\n", path);
        goto done;
    }
    __u8 logical_address = addresses.log_addr[0];
    if (report_active_source(fd, logical_address)) {
        fprintf(stderr, "Announced Bigscreen as the active HDMI-CEC source on %s (logical address %u).\n",
                path, (unsigned int)logical_address);
        if (report_menu_status(fd, logical_address, CEC_LOG_ADDR_TV, true))
            fprintf(stderr, "TV acknowledged the HDMI-CEC menu activation message.\n");
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("Set HDMI-CEC adapter to nonblocking mode");
        goto done;
    }

    fprintf(stderr, "Listening for HDMI-CEC remote buttons on %s.\n", path);
    const char *debug = getenv("CEC_DEBUG");
    result = receive_buttons(fd, display, input, logical_address, debug && strcmp(debug, "1") == 0) < 0 ? 1 : 0;
    if (result && !stopping)
        perror("Listen for HDMI-CEC buttons");

done:
    if (registered_here) {
        memset(&addresses, 0, sizeof(addresses));
        if (ioctl(fd, CEC_ADAP_S_LOG_ADDRS, &addresses) < 0)
            perror("Release Bigscreen HDMI-CEC address");
    }
    close(fd);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return result;
}
