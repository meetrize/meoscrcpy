#include "device_msg.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "util/binary.h"
#include "util/log.h"

ssize_t
sc_device_msg_deserialize(const uint8_t *buf, size_t len,
                          struct sc_device_msg *msg) {
    if (!len) {
        return 0; // no message
    }

    msg->type = buf[0];
    switch (msg->type) {
        case DEVICE_MSG_TYPE_CLIPBOARD: {
            if (len < 5) {
                // at least type + empty string length
                return 0; // no complete message
            }
            size_t clipboard_len = sc_read32be(&buf[1]);
            if (clipboard_len > len - 5) {
                return 0; // no complete message
            }
            char *text = malloc(clipboard_len + 1);
            if (!text) {
                LOG_OOM();
                return -1;
            }
            if (clipboard_len) {
                memcpy(text, &buf[5], clipboard_len);
            }
            text[clipboard_len] = '\0';

            msg->clipboard.text = text;
            return 5 + clipboard_len;
        }
        case DEVICE_MSG_TYPE_ACK_CLIPBOARD: {
            if (len < 9) {
                return 0; // no complete message
            }
            uint64_t sequence = sc_read64be(&buf[1]);
            msg->ack_clipboard.sequence = sequence;
            return 9;
        }
        case DEVICE_MSG_TYPE_UHID_OUTPUT: {
            if (len < 5) {
                // at least id + size
                return 0; // not available
            }
            uint16_t id = sc_read16be(&buf[1]);
            size_t size = sc_read16be(&buf[3]);
            if (size > len - 5) {
                return 0; // not available
            }
            uint8_t *data = malloc(size);
            if (!data) {
                LOG_OOM();
                return -1;
            }
            if (size) {
                memcpy(data, &buf[5], size);
            }

            msg->uhid_output.id = id;
            msg->uhid_output.size = size;
            msg->uhid_output.data = data;

            return 5 + size;
        }
        case DEVICE_MSG_TYPE_APP_LIST: {
            if (len < 5) {
                return 0; // no complete message
            }
            size_t payload_len = sc_read32be(&buf[1]);
            if (payload_len > len - 5) {
                return 0; // no complete message
            }
            if (payload_len < 2) {
                LOGW("Invalid app list payload length: %zu", payload_len);
                return -1;
            }

            const uint8_t *p = &buf[5];
            size_t remaining = payload_len;
            uint16_t count = sc_read16be(p);
            p += 2;
            remaining -= 2;

            struct sc_device_app *apps = NULL;
            if (count) {
                apps = calloc(count, sizeof(*apps));
                if (!apps) {
                    LOG_OOM();
                    return -1;
                }
            }

            for (uint16_t i = 0; i < count; ++i) {
                if (remaining < 1 + 1 + 2) {
                    LOGW("Truncated app list entry header");
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }

                uint8_t flags = p[0];
                p += 1;
                remaining -= 1;

                uint8_t pkg_len = p[0];
                p += 1;
                remaining -= 1;
                if (pkg_len > remaining) {
                    LOGW("Truncated app list package");
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }

                char *package = malloc((size_t) pkg_len + 1);
                if (!package) {
                    LOG_OOM();
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }
                if (pkg_len) {
                    memcpy(package, p, pkg_len);
                }
                package[pkg_len] = '\0';
                p += pkg_len;
                remaining -= pkg_len;

                if (remaining < 2) {
                    free(package);
                    LOGW("Truncated app list name length");
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }
                uint16_t name_len = sc_read16be(p);
                p += 2;
                remaining -= 2;
                if (name_len > remaining) {
                    free(package);
                    LOGW("Truncated app list name");
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }

                char *name = malloc((size_t) name_len + 1);
                if (!name) {
                    free(package);
                    LOG_OOM();
                    msg->type = DEVICE_MSG_TYPE_APP_LIST;
                    msg->app_list.apps = apps;
                    msg->app_list.count = i;
                    sc_device_app_list_destroy(&msg->app_list);
                    return -1;
                }
                if (name_len) {
                    memcpy(name, p, name_len);
                }
                name[name_len] = '\0';
                p += name_len;
                remaining -= name_len;

                apps[i].package = package;
                apps[i].name = name;
                apps[i].system = !!(flags & SC_DEVICE_APP_FLAG_SYSTEM);
            }

            msg->app_list.apps = apps;
            msg->app_list.count = count;
            return 5 + (ssize_t) payload_len;
        }
        default:
            LOGW("Unknown device message type: %d", (int) msg->type);
            return -1; // error, we cannot recover
    }
}

void
sc_device_app_list_destroy(struct sc_device_app_list *list) {
    if (!list || !list->apps) {
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        free(list->apps[i].package);
        free(list->apps[i].name);
    }
    free(list->apps);
    list->apps = NULL;
    list->count = 0;
}

void
sc_device_msg_destroy(struct sc_device_msg *msg) {
    switch (msg->type) {
        case DEVICE_MSG_TYPE_CLIPBOARD:
            free(msg->clipboard.text);
            break;
        case DEVICE_MSG_TYPE_UHID_OUTPUT:
            free(msg->uhid_output.data);
            break;
        case DEVICE_MSG_TYPE_APP_LIST:
            sc_device_app_list_destroy(&msg->app_list);
            break;
        default:
            // nothing to do
            break;
    }
}
