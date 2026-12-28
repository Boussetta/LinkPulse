#include "linkpulse/config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Establishes the safe baseline used before file or command-line overrides. */
void lp_config_defaults(lp_config_t *config)
{
    if (config == NULL) {
        return;
    }
    config->mode = LP_IFACE_SELECT_AUTO;
    config->iface_name[0] = '\0';
    config->include_virtual = false;
    config->use_bits = false;
    config->interval_ms = 1000;
    config->packet_capture = false;
    config->device_notifications = true;
}

bool lp_config_parse_interval(const char *text, unsigned *out_ms)
{
    /* strtoul accepts leading whitespace and a sign, and wraps "-1" to
       ULONG_MAX, so only plain digit strings reach it. */
    if (text == NULL || out_ms == NULL || text[0] < '0' || text[0] > '9') {
        return false;
    }
    char *end = NULL;
    errno = 0;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (errno == ERANGE || *end != '\0' || parsed < LP_CONFIG_INTERVAL_MIN_MS ||
        parsed > LP_CONFIG_INTERVAL_MAX_MS) {
        return false;
    }
    *out_ms = (unsigned)parsed;
    return true;
}

/* Converts the enum used in memory to the stable config-file spelling. */
static const char *mode_name(lp_iface_select_mode_t mode)
{
    switch (mode) {
    case LP_IFACE_SELECT_MANUAL:
        return "manual";
    case LP_IFACE_SELECT_ALL:
        return "all";
    case LP_IFACE_SELECT_AUTO:
    default:
        return "auto";
    }
}

/* Removes whitespace at both ends of a mutable config token. */
static void trim(char *s)
{
    char *start = s;
    while (*start == ' ' || *start == '\t') {
        ++start;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    size_t len = strlen(s);
    while (len > 0 &&
           (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

/* Applies one already-buffered config line, ignoring unsupported input. */
static void apply_line(lp_config_t *config, char *line)
{
    trim(line);
    if (line[0] == '\0' || line[0] == '#' || line[0] == ';') {
        return;
    }

    char *eq = strchr(line, '=');
    if (eq == NULL) {
        return;
    }
    *eq = '\0';
    char *key = line;
    char *value = eq + 1;
    trim(key);
    trim(value);

    if (strcmp(key, "mode") == 0) {
        if (strcmp(value, "manual") == 0) {
            config->mode = LP_IFACE_SELECT_MANUAL;
        } else if (strcmp(value, "all") == 0) {
            config->mode = LP_IFACE_SELECT_ALL;
        } else if (strcmp(value, "auto") == 0) {
            config->mode = LP_IFACE_SELECT_AUTO;
        }
    } else if (strcmp(key, "iface") == 0) {
        snprintf(config->iface_name, sizeof(config->iface_name), "%s", value);
    } else if (strcmp(key, "include_virtual") == 0) {
        if (strcmp(value, "1") == 0) {
            config->include_virtual = true;
        } else if (strcmp(value, "0") == 0) {
            config->include_virtual = false;
        }
    } else if (strcmp(key, "use_bits") == 0) {
        if (strcmp(value, "1") == 0) {
            config->use_bits = true;
        } else if (strcmp(value, "0") == 0) {
            config->use_bits = false;
        }
    } else if (strcmp(key, "packet_capture") == 0) {
        if (strcmp(value, "1") == 0) {
            config->packet_capture = true;
        } else if (strcmp(value, "0") == 0) {
            config->packet_capture = false;
        }
    } else if (strcmp(key, "device_notifications") == 0) {
        if (strcmp(value, "1") == 0) {
            config->device_notifications = true;
        } else if (strcmp(value, "0") == 0) {
            config->device_notifications = false;
        }
    } else if (strcmp(key, "interval_ms") == 0) {
        (void)lp_config_parse_interval(value, &config->interval_ms);
    }
}

/* Splits an in-memory config document into bounded lines for apply_line. */
void lp_config_parse(lp_config_t *config, const char *text)
{
    if (config == NULL || text == NULL) {
        return;
    }

    /* Editors such as Notepad may prepend a UTF-8 BOM, which would otherwise
       become part of the first key. */
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF) {
        text += 3;
    }

    char line[512];
    size_t line_len = 0;
    for (const char *p = text;; ++p) {
        const char c = *p;
        if (c == '\n' || c == '\0') {
            line[line_len] = '\0';
            apply_line(config, line);
            line_len = 0;
            if (c == '\0') {
                break;
            }
        } else if (line_len + 1 < sizeof(line)) {
            line[line_len++] = c;
        }
    }
}

/* Writes the canonical config representation without exceeding the caller buffer. */
size_t lp_config_serialize(const lp_config_t *config, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    if (config == NULL) {
        out[0] = '\0';
        return 0;
    }

    const int written =
        snprintf(out, cap,
                 "mode=%s\n"
                 "iface=%s\n"
                 "include_virtual=%d\n"
                 "use_bits=%d\n"
                 "interval_ms=%u\n"
                 "packet_capture=%d\n"
                 "device_notifications=%d\n",
                 mode_name(config->mode), config->iface_name, config->include_virtual ? 1 : 0,
                 config->use_bits ? 1 : 0, config->interval_ms, config->packet_capture ? 1 : 0,
                 config->device_notifications ? 1 : 0);

    if (written < 0) {
        out[0] = '\0';
        return 0;
    }
    return ((size_t)written < cap) ? (size_t)written : cap - 1;
}
