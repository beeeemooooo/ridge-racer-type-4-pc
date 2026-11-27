#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* fileno under -std=c11 */
#endif
/* The platform's I/O headers before PsyZ's, whose libapi names (open,
 * close, ...) are macros. */
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "preferences.h"
#include "link.h"
#include "wheel_ffb.h"

#include <SDL3/SDL.h>
#include <psyz.h>
#include <psyz/audio.h>
#include <psyz/gpu.h>
#include <psyz/input.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/video.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_log.h"
#include "rr/draw_distance.h"
#include "rr/depth_buffer.h"
#include "rr/field_rate.h"

int ExtendedDrawDistance;
int DepthBuffer;
s32 RaceFieldRate = 1;

#define PREFS_FILE "ridge-racer-type-4.toml"
#define PREFS_APP "Ridge Racer Type 4"

static const char *const kButtonKeys[RR4_PREFS_BUTTONS] = {
    "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square",
    "select", "l3", "r3", "start", "up", "right", "down", "left"};
static const char *const kButtonLabels[RR4_PREFS_BUTTONS] = {
    "L2", "R2", "L1", "R1", "Triangle", "Circle", "Cross", "Square",
    "Select", "L3", "R3", "Start", "Up", "Right", "Down", "Left"};

const char *Rr4PrefsButtonKey(int button) {
    return button >= 0 && button < RR4_PREFS_BUTTONS ? kButtonKeys[button] : "";
}

const char *Rr4PrefsButtonLabel(int button) {
    return button >= 0 && button < RR4_PREFS_BUTTONS ? kButtonLabels[button] : "";
}

static const char *const kAxisKeys[RR4_AXES] = {"steering", "throttle", "brake"};

/* ---- controller types ---- */

static const struct {
    const char *key, *label;
    int kind;
} kPadTypes[RR4_PAD_TYPES] = {
    {"digital", "Digital pad", PSYZ_CTRL_DIGITAL_PAD},
    {"dualshock", "DualShock", PSYZ_CTRL_ANALOG_PAD},
    {"negcon", "neGcon", PSYZ_CTRL_NEGCON},
    {"jogcon", "JogCon", PSYZ_CTRL_JOGCON},
    {"wheel", "Wheel", PSYZ_CTRL_NEGCON},
};

static int ValidPadType(int type) { return type >= 0 && type < RR4_PAD_TYPES ? type : RR4_PAD_DIGITAL; }
int Rr4PadTypeKind(int type) { return kPadTypes[ValidPadType(type)].kind; }
const char *Rr4PadTypeKey(int type) { return kPadTypes[ValidPadType(type)].key; }
const char *Rr4PadTypeLabel(int type) { return kPadTypes[ValidPadType(type)].label; }

int Rr4PadTypeFromKind(int kind) {
    for (int i = 0; i < RR4_PAD_TYPES; i++)
        if (kPadTypes[i].kind == kind)
            return i;
    return RR4_PAD_DIGITAL;
}

/* ---- defaults ---- */

/* Supersampling past twice the window's pixels costs GPU time for little
 * gain (a 16x antialiased 8x picture on a 1080p window drew 19.7 million
 * pixels a frame for 2.1 million shown). */
float Rr4RenderBudget = 2.0f;

static Rr4Prefs s_defaults;
static int s_defaults_ready;

void Rr4PrefsCaptureDefaults(void) {
    if (s_defaults_ready)
        return;
    memset(&s_defaults, 0, sizeof(s_defaults));
    s_defaults.scale = 0; /* auto: the window's resolution */
    s_defaults.vsync = RR4_VSYNC_AUTO;
    s_defaults.volume = 100;
    s_defaults.force_feedback = 1;
    s_defaults.race_field_rate = 1;
    /* 60 Hz: the PAL disc at the NTSC release's timing and car data. */
    s_defaults.video_timing = RR4_VIDEO_NTSC;
    s_defaults.link_port = RR4_LINK_DEFAULT_PORT;
    /* The wheel: the game's strength 15 was tuned for the JogCon's small
     * geared motor, so a fraction of the effect's nominal maximum is the
     * safe starting point for a wheel base (wheel_ffb.h). The smoothing
     * filters the force's magnitude only — the sign flips at once — so 30
     * ms keeps the quantisation and jitter out without delaying a return
     * to the centre. */
    s_defaults.wheel_ffb_strength = 25;
    s_defaults.wheel_ffb_smoothing = 30;
    s_defaults.wheel_road_texture = 1;
    s_defaults.wheel_hold_strength = 50;
    s_defaults.wheel_soft_lock = 60;
    s_defaults.wheel_rotation = 270;
    s_defaults.wheel_axis[0] = 0;
    s_defaults.wheel_axis[1] = 1;
    s_defaults.wheel_axis[2] = 2;
    /* The usual DirectInput layout: the face buttons 0..3, the shoulders
     * 4..7, 8 / 9 select / start, and the first hat's four directions. */
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++)
        s_defaults.wheel_buttons[i] = -1;
    s_defaults.wheel_buttons[0] = 6;  /* L2 */
    s_defaults.wheel_buttons[1] = 7;  /* R2 */
    s_defaults.wheel_buttons[2] = 4;  /* L1 */
    s_defaults.wheel_buttons[3] = 5;  /* R1 */
    s_defaults.wheel_buttons[4] = 3;  /* Triangle */
    s_defaults.wheel_buttons[5] = 2;  /* Circle */
    s_defaults.wheel_buttons[6] = 0;  /* Cross */
    s_defaults.wheel_buttons[7] = 1;  /* Square */
    s_defaults.wheel_buttons[8] = 8;  /* Select */
    s_defaults.wheel_buttons[11] = 9; /* Start */
    s_defaults.wheel_buttons[12] = 128; /* Up: hat 1 */
    s_defaults.wheel_buttons[13] = 129; /* Right */
    s_defaults.wheel_buttons[14] = 130; /* Down */
    s_defaults.wheel_buttons[15] = 131; /* Left */
    for (int i = 0; i < RR4_AXES; i++) {
        s_defaults.axes[i].saturation = 1.0f;
        s_defaults.axes[i].scaling = 1.0f;
    }
    /* A stick's short throw for the neGcon's twist, as in the Rage Racer port. */
    s_defaults.axes[RR4_AXIS_STEERING].linearity = 0.5f;
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++) {
        s_defaults.keys[i] = Psyz_GetKeyboardBinding_SDL3((unsigned)i);
        s_defaults.buttons[i] = Psyz_GetGamepadBinding_SDL3((unsigned)i);
    }
    s_defaults_ready = 1;
}

const Rr4Prefs *Rr4PrefsDefaults(void) {
    Rr4PrefsCaptureDefaults();
    return &s_defaults;
}

/* ---- TOML subset: tables, integers, booleans, single-line strings ---- */

static char *Trim(char *s) {
    char *end;

    while (isspace((unsigned char)*s))
        ++s;
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        --end;
    *end = '\0';
    return s;
}

static int ParseString(const char *text, char *out, size_t size) {
    char quote = *text++;
    size_t n = 0;

    if (quote != '"' && quote != '\'')
        return 0;
    while (*text && *text != quote) {
        unsigned char c = (unsigned char)*text++;
        if (c < 32)
            return 0;
        if (quote == '"' && c == '\\') {
            c = (unsigned char)*text++;
            if (c == 'n')
                c = '\n';
            else if (c == 'r')
                c = '\r';
            else if (c == 't')
                c = '\t';
            else if (c != '"' && c != '\\')
                return 0;
        }
        if (n + 1 >= size)
            return 0;
        out[n++] = (char)c;
    }
    if (*text++ != quote)
        return 0;
    while (isspace((unsigned char)*text))
        ++text;
    if (*text && *text != '#')
        return 0;
    out[n] = '\0';
    return 1;
}

static int ParseInt(char *value, int *out) {
    char *end = NULL;
    long parsed;

    if (!strncmp(value, "true", 4) &&
        (!value[4] || isspace((unsigned char)value[4]) || value[4] == '#')) {
        *out = 1;
        return 1;
    }
    if (!strncmp(value, "false", 5) &&
        (!value[5] || isspace((unsigned char)value[5]) || value[5] == '#')) {
        *out = 0;
        return 1;
    }
    errno = 0;
    parsed = strtol(value, &end, 10);
    end = Trim(end);
    if (errno || end == value || (*end && *end != '#') || parsed < 0 || parsed > INT_MAX)
        return 0;
    *out = (int)parsed;
    return 1;
}

static int ParseFloat(char *value, float *out, float low, float high) {
    char *end = NULL;
    float parsed;

    errno = 0;
    parsed = strtof(value, &end);
    end = Trim(end);
    if (errno || end == value || (*end && *end != '#') || !(parsed >= low && parsed <= high))
        return 0;
    *out = parsed;
    return 1;
}

static int ParseFlag(char *value, int *out) {
    int v;
    if (!ParseInt(value, &v) || v > 1)
        return 0;
    *out = v;
    return 1;
}

/* An index that may be -1 (unbound): strtol, with ParseValue's trailing
 * rules. */
static int ParseIndex(char *value, int low, int high, int *out) {
    char *end = NULL;
    long parsed;

    errno = 0;
    parsed = strtol(value, &end, 10);
    end = Trim(end);
    if (errno || end == value || (*end && *end != '#') || parsed < low || parsed > high)
        return 0;
    *out = (int)parsed;
    return 1;
}

static int ParseValue(Rr4Prefs *p, const char *section, const char *key, char *value) {
    int v = 0;

    if (!strcmp(section, "disc")) {
        if (!strcmp(key, "image"))
            return ParseString(value, p->disc, sizeof(p->disc));
        return 1;
    }
    if (!strcmp(section, "graphics") && !strcmp(key, "vsync")) {
        char mode[16];
        if (!ParseString(value, mode, sizeof(mode)))
            return 0;
        if (!strcmp(mode, "auto"))
            p->vsync = RR4_VSYNC_AUTO;
        else if (!strcmp(mode, "on"))
            p->vsync = RR4_VSYNC_ON;
        else if (!strcmp(mode, "off"))
            p->vsync = RR4_VSYNC_OFF;
        else
            return 0;
        return 1;
    }
    if (!strcmp(section, "graphics")) {
        if (!strcmp(key, "internal_resolution")) {
            char mode[8];
            if (*value == '"' || *value == '\'') {
                if (!ParseString(value, mode, sizeof(mode)) || strcmp(mode, "auto"))
                    return 0;
                p->scale = 0; /* auto */
                return 1;
            }
            if (!ParseInt(value, &v) || v < 0 || v > PSYZ_INTERNAL_RES_MAX)
                return 0;
            if (v > 1 && (v & 1))
                ++v; /* odd scales are not offered */
            p->scale = (unsigned)v;
            return 1;
        }
        if (!strcmp(key, "fullscreen"))
            return ParseFlag(value, &p->fullscreen);
        if (!strcmp(key, "fullscreen_field_rate"))
            return ParseFlag(value, &p->fullscreen_field_rate);
        /* video_timing (0.3 and before) was written as "pal" by every file,
         * the default then, so it does not tell a choice: it is dropped and
         * those files take the 60 Hz default. game_timing replaces it. */
        if (!strcmp(key, "video_timing"))
            return 1;
        if (!strcmp(key, "game_timing")) {
            char mode[16];
            if (!ParseString(value, mode, sizeof(mode)))
                return 0;
            if (!strcmp(mode, "pal"))
                p->video_timing = RR4_VIDEO_PAL;
            else if (!strcmp(mode, "ntsc"))
                p->video_timing = RR4_VIDEO_NTSC;
            else
                return 0;
            return 1;
        }
        if (!strcmp(key, "aspect_ratio")) {
            char mode[16];
            if (!ParseString(value, mode, sizeof(mode)))
                return 0;
            p->aspect_ratio = !strcmp(mode, "widescreen") ? RR4_ASPECT_WIDESCREEN : RR4_ASPECT_CLASSIC;
            return 1;
        }
        /* Earlier files: square_pixels alone is no longer offered (classic);
         * widescreen = true was 16:9. */
        if (!strcmp(key, "square_pixels"))
            return 1;
        if (!strcmp(key, "disable_dithering"))
            return ParseFlag(value, &p->disable_dithering);
        if (!strcmp(key, "antialiasing"))
            return ParseFlag(value, &p->antialiasing);
        if (!strcmp(key, "texture_filtering"))
            return ParseFlag(value, &p->texture_filtering);
        if (!strcmp(key, "geometry_correction"))
            return ParseFlag(value, &p->geometry_correction);
        if (!strcmp(key, "extended_draw_distance"))
            return ParseFlag(value, &p->extended_draw_distance);
        if (!strcmp(key, "race_field_rate"))
            return ParseFlag(value, &p->race_field_rate);
        if (!strcmp(key, "depth_buffer"))
            return ParseFlag(value, &p->depth_buffer);
        /* The removed frame interpolation (0.3 and before): its keys are
         * accepted and dropped, so older files keep their other settings. */
        if (!strcmp(key, "frame_interpolation") || !strcmp(key, "frame_rate"))
            return 1;
        if (!strcmp(key, "widescreen")) {
            if (!ParseFlag(value, &v))
                return 0;
            p->aspect_ratio = v ? RR4_ASPECT_WIDESCREEN : RR4_ASPECT_CLASSIC;
            return 1;
        }
        return 1;
    }
    if (!strcmp(section, "audio")) {
        if (!strcmp(key, "volume")) {
            if (!ParseInt(value, &v) || v > 100)
                return 0;
            p->volume = (unsigned)v;
            return 1;
        }
        if (!strcmp(key, "mute"))
            return ParseFlag(value, &p->mute);
        return 1;
    }
    if (!strcmp(section, "input")) {
        if (!strcmp(key, "controller_1") || !strcmp(key, "controller_2")) {
            char name[16];
            if (!ParseString(value, name, sizeof(name)))
                return 0;
            for (int i = 0; i < RR4_PAD_TYPES; i++) {
                if (!strcmp(name, kPadTypes[i].key)) {
                    p->pad_type[key[11] - '1'] = i;
                    return 1;
                }
            }
            return 0;
        }
        if (!strcmp(key, "force_feedback"))
            return ParseFlag(value, &p->force_feedback);
        for (int i = 0; i < RR4_AXES; i++) {
            size_t n = strlen(kAxisKeys[i]);
            Rr4AxisPref *a = &p->axes[i];
            if (strncmp(key, kAxisKeys[i], n) || key[n] != '_')
                continue;
            /* DuckStation's ranges for the neGcon axis modifiers. */
            if (!strcmp(key + n + 1, "deadzone"))
                return ParseFloat(value, &a->deadzone, 0.0f, 0.99f);
            if (!strcmp(key + n + 1, "saturation"))
                return ParseFloat(value, &a->saturation, 0.01f, 1.0f);
            if (!strcmp(key + n + 1, "linearity"))
                return ParseFloat(value, &a->linearity, -2.0f, 2.0f);
            if (!strcmp(key + n + 1, "scaling"))
                return ParseFloat(value, &a->scaling, 0.01f, 10.0f);
        }
        return 1;
    }
    if (!strcmp(section, "wheel")) {
        if (!strcmp(key, "device"))
            return ParseString(value, p->wheel_device, sizeof(p->wheel_device));
        if (!strcmp(key, "ffb_strength")) {
            if (!ParseInt(value, &v) || v > 100)
                return 0;
            p->wheel_ffb_strength = v;
            return 1;
        }
        if (!strcmp(key, "ffb_smoothing")) {
            if (!ParseInt(value, &v) || v > 200)
                return 0;
            p->wheel_ffb_smoothing = v;
            return 1;
        }
        if (!strcmp(key, "ffb_invert"))
            return ParseFlag(value, &p->wheel_ffb_invert);
        if (!strcmp(key, "road_texture"))
            return ParseFlag(value, &p->wheel_road_texture);
        if (!strcmp(key, "hold_strength")) {
            if (!ParseInt(value, &v) || v > 100)
                return 0;
            p->wheel_hold_strength = v;
            return 1;
        }
        if (!strcmp(key, "soft_lock")) {
            if (!ParseInt(value, &v) || v > 100)
                return 0;
            p->wheel_soft_lock = v;
            return 1;
        }
        if (!strcmp(key, "rotation")) {
            if (!ParseInt(value, &v) || v < 270 || v > 1080)
                return 0;
            p->wheel_rotation = v;
            return 1;
        }
        for (int i = 0; i < RR4_WHEEL_AXES; i++) {
            static const char *const kWheelAxes[RR4_WHEEL_AXES] = {
                "steering_axis", "throttle_axis", "brake_axis"};
            if (!strcmp(key, kWheelAxes[i]))
                return ParseIndex(value, -1, 63, &p->wheel_axis[i]);
        }
        if (!strncmp(key, "button_", 7)) {
            for (int i = 0; i < RR4_PREFS_BUTTONS; i++) {
                if (!strcmp(key + 7, kButtonKeys[i]))
                    return ParseIndex(value, -1, 255, &p->wheel_buttons[i]);
            }
            return 0;
        }
        return 1;
    }
    if (!strcmp(section, "link")) {
        if (!strcmp(key, "mode")) {
            static const char *const modes[] = {"off", "host", "join"};
            char mode[16];
            if (!ParseString(value, mode, sizeof(mode)))
                return 0;
            for (int i = 0; i < 3; i++) {
                if (!strcmp(mode, modes[i])) {
                    p->link_mode = i;
                    return 1;
                }
            }
            return 0;
        }
        if (!strcmp(key, "port")) {
            if (!ParseInt(value, &v) || v < 1 || v > 65535)
                return 0;
            p->link_port = (unsigned)v;
            return 1;
        }
        if (!strcmp(key, "address"))
            return ParseString(value, p->link_address, sizeof(p->link_address));
        return 1;
    }
    if (!strcmp(section, "keyboard") || !strcmp(section, "controller")) {
        int keyboard = !strcmp(section, "keyboard");
        for (int i = 0; i < RR4_PREFS_BUTTONS; i++) {
            if (strcmp(key, kButtonKeys[i]))
                continue;
            if (!ParseInt(value, &v))
                return 0;
            if (keyboard) {
                if (v <= SDL_SCANCODE_UNKNOWN || v >= SDL_SCANCODE_COUNT ||
                    v == SDL_SCANCODE_ESCAPE)
                    return 0;
                p->keys[i] = v;
            } else {
                if (v > SDL_GAMEPAD_BUTTON_COUNT + 1)
                    return 0;
                p->buttons[i] = v;
            }
            return 1;
        }
        return 1;
    }
    return 1; /* unknown sections stay harmless */
}

/* One line into line (without its end). Returns 0 at the end of the file,
 * 1 for a line, 2 for a line longer than the buffer: its rest is skipped. */
static int ReadLine(FILE *file, char *line, size_t size) {
    size_t n;
    int c;

    if (!fgets(line, (int)size, file))
        return 0;
    n = strlen(line);
    if (n && line[n - 1] == '\n')
        return 1;
    if (n + 1 < size)
        return 1; /* the last line, without an end */
    while ((c = fgetc(file)) != EOF && c != '\n')
        ;
    return 2;
}

int Rr4PrefsLoadFile(Rr4Prefs *prefs, const char *path) {
    FILE *file = Psyz_FileOpen(path, "r");
    static char line[RR4_PREFS_PATH_MAX + 256];
    char section[64] = "";
    unsigned number = 0;
    int got;

    if (!file)
        return 0;
    while ((got = ReadLine(file, line, sizeof(line))) != 0) {
        char *s = line, *eq;
        ++number;
        /* Windows editors start UTF-8 files with a byte order mark. */
        if (number == 1 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
            (unsigned char)s[2] == 0xBF)
            s += 3;
        if (got == 2) {
            Rr4Log("%s:%u: invalid preference (line too long)\n", path, number);
            continue;
        }
        s = Trim(s);
        if (!*s || *s == '#')
            continue;
        if (*s == '[') {
            char *end = strchr(s, ']');
            if (!end || (size_t)(end - s - 1) >= sizeof(section)) {
                Rr4Log("%s:%u: invalid preference\n", path, number);
                continue;
            }
            *end = '\0';
            snprintf(section, sizeof(section), "%s", Trim(s + 1));
            continue;
        }
        eq = strchr(s, '=');
        if (!eq) {
            Rr4Log("%s:%u: invalid preference\n", path, number);
            continue;
        }
        *eq = '\0';
        if (!ParseValue(prefs, section, Trim(s), Trim(eq + 1)))
            Rr4Log("%s:%u: invalid preference\n", path, number);
    }
    fclose(file);
    return 1;
}

static void WriteString(FILE *file, const char *value) {
    fputc('"', file);
    for (const unsigned char *s = (const unsigned char *)value; *s; ++s) {
        if (*s == '\\' || *s == '"')
            fputc('\\', file);
        if (*s == '\n')
            fputs("\\n", file);
        else if (*s == '\r')
            fputs("\\r", file);
        else if (*s == '\t')
            fputs("\\t", file);
        else
            fputc(*s, file);
    }
    fputc('"', file);
}

static const char *Bool(int v) { return v ? "true" : "false"; }

static const char *ScaleText(unsigned scale, char *text, size_t size) {
    if (!scale)
        return "\"auto\"";
    snprintf(text, size, "%u", scale);
    return text;
}

int Rr4PrefsSaveFile(const Rr4Prefs *p, const char *path) {
    static const char *const kVsync[] = {"auto", "on", "off"};
    char temporary[RR4_PREFS_PATH_MAX + 8], scale_text[16];
    FILE *file;
    int failed;

    if (!path || !*path)
        return 0;
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = Psyz_FileOpen(temporary, "w");
    if (!file)
        return 0;
    fprintf(file,
            "# Ridge Racer Type 4 preferences (Escape opens the settings menu)\n"
            "[graphics]\n"
            "internal_resolution = %s\n"
            "fullscreen = %s\n"
            "fullscreen_field_rate = %s\n"
            "vsync = \"%s\"\n"
            "game_timing = \"%s\"\n"
            "aspect_ratio = \"%s\"\n"
            "disable_dithering = %s\n"
            "antialiasing = %s\n"
            "texture_filtering = %s\n"
            "geometry_correction = %s\n"
            "extended_draw_distance = %s\n"
            "race_field_rate = %s\n"
            "depth_buffer = %s\n\n"
            "[audio]\n"
            "volume = %u\n"
            "mute = %s\n\n"
            "# controller_1 / controller_2: digital, dualshock, negcon, jogcon or\n"
            "# wheel (a racing wheel: neGcon steering and pedals, force feedback\n"
            "# from the game's JogCon motor).\n"
            "# The axes shape the left stick (neGcon twist, JogCon dial) and the\n"
            "# right / left trigger (neGcon I / II) as DuckStation's modifiers.\n"
            "[input]\n"
            "controller_1 = \"%s\"\n"
            "controller_2 = \"%s\"\n"
            "force_feedback = %s\n",
            ScaleText(p->scale, scale_text, sizeof(scale_text)), Bool(p->fullscreen), Bool(p->fullscreen_field_rate),
            kVsync[p->vsync >= 0 && p->vsync <= 2 ? p->vsync : 0],
            p->video_timing == RR4_VIDEO_NTSC ? "ntsc" : "pal",
            p->aspect_ratio == RR4_ASPECT_WIDESCREEN ? "widescreen" : "classic",
            Bool(p->disable_dithering),
            Bool(p->antialiasing), Bool(p->texture_filtering),
            Bool(p->geometry_correction), Bool(p->extended_draw_distance),
            Bool(p->race_field_rate), Bool(p->depth_buffer), p->volume, Bool(p->mute), Rr4PadTypeKey(p->pad_type[0]), Rr4PadTypeKey(p->pad_type[1]),
            Bool(p->force_feedback));
    for (int i = 0; i < RR4_AXES; i++)
        fprintf(file, "%s_deadzone = %g\n%s_saturation = %g\n%s_linearity = %g\n%s_scaling = %g\n",
                kAxisKeys[i], p->axes[i].deadzone, kAxisKeys[i], p->axes[i].saturation, kAxisKeys[i],
                p->axes[i].linearity, kAxisKeys[i], p->axes[i].scaling);
    /* The FFB wheel of a port set to "wheel" (wheel_ffb.h): the force
     * pipeline's tuning and the device mapping. */
    fputs("\n[wheel]\n"
          "# device: the instance GUID of the force feedback wheel, or \"\" for\n"
          "# the first one found. The axes are the device's axis indices, the\n"
          "# buttons its button indices (128..131 are the first hat's directions,\n"
          "# -1 unbound).\n"
          "device = ", file);
    WriteString(file, p->wheel_device);
    fprintf(file,
            "\nffb_strength = %d\n"
            "ffb_smoothing = %d\n"
            "ffb_invert = %s\n"
            "road_texture = %s\n"
            "hold_strength = %d\n"
            "soft_lock = %d\n"
            "rotation = %d\n"
            "steering_axis = %d\n"
            "throttle_axis = %d\n"
            "brake_axis = %d\n",
            p->wheel_ffb_strength, p->wheel_ffb_smoothing, Bool(p->wheel_ffb_invert),
            Bool(p->wheel_road_texture), p->wheel_hold_strength, p->wheel_soft_lock,
            p->wheel_rotation, p->wheel_axis[0], p->wheel_axis[1], p->wheel_axis[2]);
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++)
        fprintf(file, "button_%s = %d\n", kButtonKeys[i], p->wheel_buttons[i]);
    fprintf(file, "\n# Link cable over the network: mode off, host (wait on port) or join\n"
                  "# (connect to address:port)\n[link]\nmode = \"%s\"\nport = %u\naddress = ",
            p->link_mode == RR4_LINK_HOST ? "host" : p->link_mode == RR4_LINK_JOIN ? "join" : "off",
            p->link_port);
    WriteString(file, p->link_address);
    fputs("\n\n[disc]\nimage = ", file);
    WriteString(file, p->disc);
    fputs("\n\n# SDL scancodes\n[keyboard]\n", file);
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++)
        fprintf(file, "%s = %d\n", kButtonKeys[i], p->keys[i]);
    fprintf(file, "\n# SDL gamepad buttons; %d and %d are the left and right trigger\n"
                  "[controller]\n",
            SDL_GAMEPAD_BUTTON_COUNT, SDL_GAMEPAD_BUTTON_COUNT + 1);
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++)
        fprintf(file, "%s = %d\n", kButtonKeys[i], p->buttons[i]);
    /* On the disk before the rename replaces the old file: a crash or a
     * power cut leaves the old preferences or the new ones, never an empty
     * file. */
    failed = ferror(file) || fflush(file) != 0;
#ifdef _WIN32
    if (!failed && _commit(_fileno(file)) != 0)
        failed = 1;
#else
    if (!failed && fsync(fileno(file)) != 0)
        failed = 1;
#endif
    if (fclose(file))
        failed = 1;
    if (failed || !SDL_RenamePath(temporary, path)) {
        SDL_RemovePath(temporary);
        return 0;
    }
    return 1;
}

/* ---- locations ---- */

static char s_path[RR4_PREFS_PATH_MAX];

const char *Rr4PrefsPath(void) { return s_path; }

static int Exists(const char *path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

/* A portable file next to the executable (or in the working directory)
 * keeps the preferences there. */
static int PortableDirectory(const char *base, char *out, size_t size) {
    char path[RR4_PREFS_PATH_MAX];

    if (base) {
        snprintf(path, sizeof(path), "%s" PREFS_FILE, base);
        if (Exists(path)) {
            snprintf(out, size, "%s", base);
            return 1;
        }
#ifdef __APPLE__
        if (strstr(base, ".app/Contents/Resources/")) {
            snprintf(path, sizeof(path), "%s../../../" PREFS_FILE, base);
            if (Exists(path)) {
                snprintf(out, size, "%s../../../", base);
                return 1;
            }
        }
#endif
    }
    if (Exists(PREFS_FILE)) {
        char *cwd = SDL_GetCurrentDirectory();
        if (cwd) {
            size_t n = strlen(cwd);
            while (n > 1 && (cwd[n - 1] == '/' || cwd[n - 1] == '\\'))
                cwd[--n] = '\0';
            snprintf(out, size, "%s/", cwd);
            SDL_free(cwd);
            return 1;
        }
    }
    return 0;
}

static int MakeDirectory(const char *directory) {
    if (SDL_CreateDirectory(directory))
        return 1;
    Rr4Log("ridge-racer-type-4-pc: cannot create %s: %s\n", directory, SDL_GetError());
    return 0;
}

int Rr4PrefsResolve(void) {
    const char *base = SDL_GetBasePath();
    const char *override = SDL_getenv("RR4_CONFIG_HOME");
    char directory[RR4_PREFS_PATH_MAX];

    s_path[0] = '\0';
    if (override && *override) {
        if (!MakeDirectory(override))
            return 0;
        snprintf(s_path, sizeof(s_path), "%s/" PREFS_FILE, override);
        return 1;
    }
    if (PortableDirectory(base, directory, sizeof(directory))) {
        snprintf(s_path, sizeof(s_path), "%s" PREFS_FILE, directory);
        return 1;
    }
#if defined(__linux__) && !defined(__ANDROID__)
    {
        const char *root = SDL_getenv("XDG_CONFIG_HOME");
        if (root && *root) {
            snprintf(directory, sizeof(directory), "%s/ridge-racer-type-4", root);
        } else {
            root = SDL_getenv("HOME");
            if (!root || !*root)
                return 0;
            snprintf(directory, sizeof(directory), "%s/.config/ridge-racer-type-4", root);
        }
        if (!MakeDirectory(directory))
            return 0;
        snprintf(s_path, sizeof(s_path), "%s/" PREFS_FILE, directory);
        return 1;
    }
#else
    {
        char *pref = SDL_GetPrefPath("", PREFS_APP); /* created if missing */
        if (!pref) {
            Rr4Log("ridge-racer-type-4-pc: no user preferences directory: %s\n", SDL_GetError());
            return 0;
        }
        snprintf(s_path, sizeof(s_path), "%s" PREFS_FILE, pref);
        SDL_free(pref);
        return 1;
    }
#endif
}

int Rr4PrefsLoad(Rr4Prefs *prefs) {
    *prefs = *Rr4PrefsDefaults();
    if (!Rr4PrefsResolve())
        return 0;
    Rr4PrefsLoadFile(prefs, s_path);
    return 1;
}

int Rr4PrefsDirectory(char *out, size_t size) {
    const char *slash = strrchr(s_path, '/'), *backslash = strrchr(s_path, '\\');

    if (backslash && (!slash || backslash > slash))
        slash = backslash;
    if (!s_path[0] || !slash || (size_t)(slash - s_path + 1) >= size) {
        if (size)
            out[0] = '\0';
        return 0;
    }
    memcpy(out, s_path, (size_t)(slash - s_path + 1));
    out[slash - s_path + 1] = '\0';
    return 1;
}

int Rr4PrefsSave(const Rr4Prefs *prefs) { return Rr4PrefsSaveFile(prefs, s_path); }

/* ---- applying ---- */

void Rr4ApplyWidescreen(int enabled) {
    /* The squeeze fits the display mode, so the buffer holds exactly the
     * 16:9 view at square pixels (rr/widescreen.h). Frames shown without it
     * (menus, 2D screens, movies) keep the display aspect, presented exactly
     * as in Classic 4:3 with bars at the sides. Switched on: the buffers
     * drawn so far (RR4's display buffers start at rows 0 and 256,
     * system/frmenv.c) are shown as drawn, 4:3, until the game marks its
     * next frames (camera/viewcam.c WideCommitFrame). Without widescreen
     * support everything stays Classic. */
    Psyz_VideoSetWidescreenSqueeze(0.0f);
    Psyz_VideoSetWidescreenNativeAspect(PSYZ_ASPECT_DISPLAY);
    if (enabled && !Psyz_VideoGetWidescreen() && Psyz_VideoSetWidescreen(1) == 0) {
        Psyz_VideoSetWidescreenNative(0);
        Psyz_VideoSetWidescreenNative(256);
    } else if (!enabled) {
        Psyz_VideoSetWidescreen(0);
    }
    Psyz_VideoSetAspectMode(Psyz_VideoGetWidescreen() ? PSYZ_ASPECT_SQUARE : PSYZ_ASPECT_DISPLAY);
}

void Rr4ApplyDepthBuffer(int enabled) {
    /* The game marks its views only while the renderer can draw them. */
    DepthBuffer = enabled && Psyz_VideoSetDepthBuffer(1) == 0 && Psyz_VideoDepthBufferActive();
    if (!DepthBuffer)
        Psyz_VideoSetDepthBuffer(0);
}

void Rr4PrefsApply(const Rr4Prefs *p, int window_ready) {
    static const PsyzVsyncMode kVsync[] = {PSYZ_VSYNC_AUTO, PSYZ_VSYNC_ON, PSYZ_VSYNC_OFF};

    ExtendedDrawDistance = p->extended_draw_distance != 0;
    RaceFieldRate = p->race_field_rate != 0;
    Psyz_VideoSetRenderBudget(Rr4RenderBudget);
    Psyz_VideoSetInternalResolution(p->scale <= PSYZ_INTERNAL_RES_MAX ? p->scale : PSYZ_INTERNAL_RES_AUTO);
    Psyz_VideoSetDitheringMode(p->disable_dithering ? PSYZ_DITHER_OFF : PSYZ_DITHER_AUTO);
    Psyz_VideoSetAntialiasing(p->antialiasing != 0);
    Psyz_VideoSetModelFiltering(p->texture_filtering != 0);
    Psyz_VideoSetGeometryCorrection(p->geometry_correction != 0);
    Rr4ApplyDepthBuffer(p->depth_buffer != 0);
    Rr4ApplyWidescreen(p->aspect_ratio == RR4_ASPECT_WIDESCREEN);
    if (Psyz_VideoGetVsyncMode() != kVsync[p->vsync >= 0 && p->vsync <= 2 ? p->vsync : 0])
        Psyz_VideoSetVsyncMode(kVsync[p->vsync >= 0 && p->vsync <= 2 ? p->vsync : 0]);
    Psyz_AudioSetOutputVolume(p->mute ? 0 : (p->volume <= 100 ? p->volume : 100));
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++) {
        Psyz_SetKeyboardBinding_SDL3((unsigned)i, (SDL_Scancode)p->keys[i]);
        Psyz_SetGamepadBinding_SDL3((unsigned)i, p->buttons[i]);
    }
    for (int port = 0; port < 2; port++)
        if (Psyz_PadsSetKind(port, 0, PSYZ_CTRL_QUERY_KIND) != Rr4PadTypeKind(p->pad_type[port]))
            Psyz_PadsSetKind(port, 0, (PsyzControllerKind)Rr4PadTypeKind(p->pad_type[port]));
    for (int i = 0; i < RR4_AXES; i++) {
        /* The game reads 0x6A above the calibrated rest as fully pressed
         * (system/pad.c), so the triggers' full travel reports that. */
        PsyzAxisResponse r = {p->axes[i].deadzone, p->axes[i].saturation, p->axes[i].linearity,
                              p->axes[i].scaling, 0x6A};
        Psyz_PadsSetAxisResponse((PsyzPadAxis)(PSYZ_PAD_AXIS_STEERING + i), &r);
    }
    {
        /* neGcon L only follows L1's binding: fully pressed. */
        PsyzAxisResponse l = {0.0f, 1.0f, 0.0f, 1.0f, 0x6A};
        Psyz_PadsSetAxisResponse(PSYZ_PAD_AXIS_L, &l);
    }
    Psyz_SetRumble_SDL3(p->force_feedback ? 100 : 0);
    Psyz_VideoSetFullscreenFieldRate(p->fullscreen_field_rate != 0);
    if (window_ready)
        Psyz_SetFullscreen_SDL3(p->fullscreen != 0);
    Rr4LinkApply(p);
    /* The wheel's device, gains and mapping (a port set to the Wheel type;
     * its input and force run from the same preferences, wheel_ffb.h). */
    Rr4WheelFfbApply(p);
}

/* ---- names ---- */

const char *Rr4PrefsKeyName(int scancode) {
    /* Bindings are physical scancodes: label them with the key of the active
     * layout. The bundled font is Latin-only, so other names fall back to
     * the US legend, which those keyboards also print. */
    SDL_Keycode keycode;
    const char *name = NULL;

    if (scancode <= SDL_SCANCODE_UNKNOWN || scancode >= SDL_SCANCODE_COUNT)
        return "Unbound";
    keycode = SDL_GetKeyFromScancode((SDL_Scancode)scancode, SDL_KMOD_NONE, false);
    if (keycode != SDLK_UNKNOWN)
        name = SDL_GetKeyName(keycode);
    for (const char *c = name; c && *c; c++) {
        if ((unsigned char)*c >= 0x80) {
            name = NULL;
            break;
        }
    }
    if (!name || !*name)
        name = SDL_GetScancodeName((SDL_Scancode)scancode);
    return name && *name ? name : "Unbound";
}

const char *Rr4PrefsGamepadName(int binding) {
    static const char *const kNames[] = {
        "A / Cross", "B / Circle", "X / Square", "Y / Triangle", "Back / Select",
        "Guide", "Start", "Left stick", "Right stick", "Left shoulder",
        "Right shoulder", "D-pad up", "D-pad down", "D-pad left", "D-pad right"};

    if (binding == SDL_GAMEPAD_BUTTON_COUNT)
        return "Left trigger";
    if (binding == SDL_GAMEPAD_BUTTON_COUNT + 1)
        return "Right trigger";
    if (binding >= 0 && binding < (int)(sizeof(kNames) / sizeof(kNames[0])))
        return kNames[binding];
    if (binding >= 0 && binding < SDL_GAMEPAD_BUTTON_COUNT) {
        const char *name = SDL_GetGamepadStringForButton((SDL_GamepadButton)binding);
        if (name && *name)
            return name;
    }
    return "Unbound";
}
