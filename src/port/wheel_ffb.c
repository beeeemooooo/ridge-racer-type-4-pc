/* The racing wheel: the force feedback and device input of the port-side
 * Wheel type and of the game's own JogCon type (wheel_ffb.h).
 *
 * The pipeline below is platform neutral and always runs for a port set to
 * one of those types: without a device it still decodes the game's stream, so
 * RR4_FFB_LOG (diagnostics.c) can inspect the effect vocabulary headlessly.
 * The DirectInput backend is Windows-only and loaded at run time; other
 * platforms keep the SDL gamepad input and no force. */

#ifdef _WIN32
/* windows.h first (PsyZ types.h defers to its byte typedef), then the
 * DirectInput headers: PsyZ's libapi names (open, close, ...) are macros
 * the Windows interface headers must not see. initguid.h defines the GUID
 * constants (GUID_ConstantForce, GUID_Damper, IID_IDirectInput8A) in this
 * unit, so nothing is linked and the other platforms build unchanged. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#include <initguid.h>
#include <dinput.h>
#endif
#include <psyz.h>
#include <psyz/input.h>
#include <psyz/overlay_sdl3.h>

#include <SDL3/SDL.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_log.h"
#include "wheel_ffb.h"

/* ---- the applied preferences ---- */

static struct {
    int pad_type[2]; /* Rr4PadType */
    char device[RR4_WHEEL_DEVICE_MAX];
    int strength;  /* % of the ceiling below */
    int smoothing; /* ms of low-pass, 0 = the raw 30 Hz steps */
    int invert, texture, hold, soft_lock, rotation;
    int axis[RR4_WHEEL_AXES];
    int buttons[RR4_PREFS_BUTTONS];
    double dt; /* one field */
    int paused;
} s_cfg = {{RR4_PAD_DIGITAL, RR4_PAD_DIGITAL}, "", 25, 30, 0, 1, 50, 60, 270,
           {0, 1, 2}, {0}, 1.0 / 59.82, 0};

/* The pad types that drive the wheel device: the port-side Wheel (a neGcon
 * presentation with analog pedals) and the game's own JogCon type (the
 * dial, digital throttle as on the real controller). Both read the same
 * actuator44 tap — with a JogCon pad that byte is exactly what the game
 * sends the dial motor over the serial line (PadPollPort hands
 * &actuator44 to PadSetAct) — so one pipeline serves both. */
static int wheel_pad(int type) {
    return type == RR4_PAD_WHEEL || type == RR4_PAD_JOGCON;
}

/* The port the device drives: the first one set to a wheel pad type. A
 * second such port keeps the SDL gamepad path. */
static int s_device_port = -1;
static int s_installed;
static PsyzPadsInputCb s_prev_cb;
static Uint64 s_next_open; /* SDL_GetTicks of the next open retry */

/* Automated runs (PSYZ_HEADLESS) never open or drive the device: the
 * pipeline still decodes the game's stream (for RR4_FFB_LOG), but nothing
 * is acquired — a headless run must not move a real wheel. */
static int headless_run(void) {
    const char *headless = SDL_getenv("PSYZ_HEADLESS");

    return headless && *headless;
}

/* The status line of the settings page (the backend writes it). */
static char s_status_brief[48], s_status_text[192];

static void set_status(const char *brief, const char *text) {
    if (strcmp(s_status_brief, brief) || strcmp(s_status_text, text))
        Rr4Log("wheel: %s\n", text);
    snprintf(s_status_brief, sizeof(s_status_brief), "%s", brief);
    snprintf(s_status_text, sizeof(s_status_text), "%s", text);
}

/* ---- the force pipeline ---- */

/* The effect ceilings, fractions of DirectInput's nominal maximum
 * (DI_FFNOMINALMAX): the game's strength 15 was tuned for the JogCon's
 * small geared motor, so 100% of the strength setting still stays a margin
 * below the driver's full torque (a direct drive base can hurt). The
 * damper keeps a lower ceiling: its coefficient is heavy at full scale. */
#define FFB_FORCE_CEILING 0.80f
#define FFB_DAMPER_CEILING 0.35f

/* The pipeline splits the force into its sign and its magnitude. The sign
 * is the game's genuine command — a direction flip as the steering unwinds
 * — and is applied at once; the magnitude, where the 16-level quantisation
 * and the level-12 rand jitter live, goes through the low-pass. Filtering
 * the signed value instead put the flip behind the filter too: the old
 * direction's force persisted while the wheel crossed the centre (an
 * overshoot), and the hold arrived late (a slow return). */
enum {
    WHEEL_CLASS_OFF = 0,   /* no force commanded: the stream rests */
    WHEEL_CLASS_FORCE = 1, /* 0x1X / 0x2X: a directional push */
    WHEEL_CLASS_HOLD = 2,  /* 0x3X: the dial parks */
};

typedef struct WheelPipe {
    unsigned char actuator; /* the tapped actuator44 */
    int rumble;             /* rumbleActive50 */
    int command;            /* RR4_WHEEL_CMD_* of the direction bits */
    int pulse;              /* 0, or the one-tick start / end gate */
    int level;              /* the strength nibble, 0..15 */
    int force_class;        /* WHEEL_CLASS_* of the last field */
    int sign;               /* the applied force sign, -1..1, unfiltered */
    float magnitude;        /* the smoothed force magnitude, 0..1 */
    float damper;           /* the damper coefficient, 0..1, leads up */
    float kick;             /* the race-start envelope, 1..0 */
    float end_hold;         /* the race-end damper re-arm envelope */
    long out;               /* the device magnitude last applied */
} WheelPipe;

static WheelPipe s_pipe[2];

/* Capture results, filled by the backend's poll while the settings page
 * waits for an axis or a button. */
static struct {
    int armed; /* take the baseline at the next poll */
    int watching;
    int moved, pressed;
} s_capture;

/* One step of the game's stream: actuator44 (game/system/pad.h) holds the
 * JogCon's motor command in bits 4..5 and the actuator gates in bits 6..7,
 * so a pulse can ride on a held direction (0x8F is "drop revolutions" over
 * a hold at full strength at the race start). The strength nibble is
 * already scaled by the game's own vibration option (Options.wheel[i].rumble02).
 * With a JogCon pad the game also gates the direction by its dial range
 * (position4C against PadRangeLimits, pad3.c): inside the calibrated arc
 * the stream is directional, at and beyond it 0x3X — decoded as the hold it
 * is either way. The Wheel (neGcon) path never writes position4C, so its
 * stream is directional everywhere; the pipeline reads neither and both
 * decode correctly. */
static void decode(unsigned char a, int *command, int *pulse, int *level) {
    *level = a & 0x0F;
    switch (a & 0x30) {
    case 0x10: *command = RR4_WHEEL_CMD_RIGHT; break;
    case 0x20: *command = RR4_WHEEL_CMD_LEFT; break;
    case 0x30: *command = RR4_WHEEL_CMD_HOLD; break;
    default: *command = RR4_WHEEL_CMD_STOP; break;
    }
    *pulse = 0;
    if ((a & 0xC0) == 0xC0)
        *pulse = RR4_WHEEL_CMD_END;
    else if (a & 0x80)
        *pulse = RR4_WHEEL_CMD_START;
}

/* The magnitude's one-pole low-pass with a generous slew cap: the game's
 * stream steps at the original race tick (30 Hz NTSC / 25 Hz PAL,
 * RaceSlowTick), the wheel is driven every field. Smoothing 0 keeps the raw
 * steps; the cap lets the full range pass in about two fields, so the
 * filter is never what delays a release or a new command (the sign is not
 * in this path at all). */
static float approach_magnitude(float current, float target, float tau_s, float dt) {
    float next, d;

    if (tau_s > 0.0001f) {
        next = current + (target - current) * (1.0f - (float)exp(-dt / (double)tau_s));
        d = next - current;
        if (d > 0.5f)
            d = 0.5f;
        if (d < -0.5f)
            d = -0.5f;
        return current + d;
    }
    return target;
}

/* The damper leads: it settles a release in about a field (15 ms up), so
 * the crossfade from the decaying constant force never dips the total
 * resistance toward zero while the wheel still carries momentum; letting
 * it go takes the smoothing's time constant. */
static float approach_damper(float current, float target, float tau_down, float dt) {
    float tau_s = target > current ? 0.015f : tau_down;

    if (tau_s > 0.0001f)
        return current + (target - current) * (1.0f - (float)exp(-dt / (double)tau_s));
    return target;
}

static float clampf(float v, float low, float high) {
    return v < low ? low : v > high ? high : v;
}

/* The soft lock past the game's steering arc: with more than 270 degrees
 * of wheel travel the game is at full lock at |phys| = 270 / rotation, and
 * the opposing force ramps with the overshoot beyond it. */
static float soft_lock_force(float phys) {
    float edge, over;

    if (s_cfg.rotation <= 270 || phys == 0.0f)
        return 0.0f;
    edge = 270.0f / (float)s_cfg.rotation;
    over = (fabsf(phys) - edge) / (1.0f - edge);
    if (over <= 0.0f)
        return 0.0f;
    if (over > 1.0f)
        over = 1.0f;
    over = over * over * (3.0f - 2.0f * over);
    return -over * (phys > 0.0f ? 1.0f : -1.0f);
}

/* ---- backend (Windows DirectInput; stubs for the other platforms) ---- */

static int backend_enumerate(char names[][48], char ids[][48], int max);
static int backend_open(const char *id);
static void backend_close(void);
static int backend_open_ok(void);
static int backend_exclusive(void);
static int backend_damper_ok(void);
static int backend_poll(void);
static void backend_effects(long magnitude, long coefficient);
static const char *backend_axis_name(int axis);
static float backend_axis_value(int axis);
static int backend_button_down(int button);
static const char *backend_device_brief(void);
static void backend_capture_start(void);
static void backend_capture_scan(void);

#ifdef _WIN32

#define WHEEL_AXES_MAX 64
#define WHEEL_POVS_MAX 8
#define WHEEL_BUTTONS_MAX 128
/* the polled state: axes as LONGs, the hats after them, then button bytes */
#define STATE_LONGS (WHEEL_AXES_MAX + WHEEL_POVS_MAX + WHEEL_BUTTONS_MAX / 4)
#define STATE_POV(i) (WHEEL_AXES_MAX + (i))
#define STATE_BTN(b) (WHEEL_AXES_MAX + WHEEL_POVS_MAX + ((b) >> 2))

static struct {
    HMODULE dll;
    HRESULT(WINAPI *create)(HINSTANCE, DWORD, REFIID, LPVOID, LPUNKNOWN);
    LPDIRECTINPUT8A di;
    LPDIRECTINPUTDEVICE8A dev;
    LPDIRECTINPUTEFFECT constant, damper;
    char name[48];
    GUID instance;
    char id[64]; /* the instance GUID string that was opened */
    int acquired, exclusive, has_ffb, has_damper;
    int axes, povs;
    LONG axis_min[WHEEL_AXES_MAX], axis_max[WHEEL_AXES_MAX];
    char axis_name[WHEEL_AXES_MAX][32];
    DIOBJECTDATAFORMAT object[WHEEL_AXES_MAX + WHEEL_POVS_MAX + WHEEL_BUTTONS_MAX];
    int object_count;
    DIDATAFORMAT format;
    LONG state[STATE_LONGS];
    LONG prev_state[STATE_LONGS];
    DICONSTANTFORCE cf;
    DICONDITION cond;
    LONG effect_axis, effect_dir;
    long sent_magnitude, sent_coefficient;
} s_dev;

static int dinput_load(void) {
    if (s_dev.di)
        return 1;
    if (!s_dev.dll) {
        s_dev.dll = LoadLibraryA("dinput8.dll");
        if (!s_dev.dll)
            return 0;
        s_dev.create = (HRESULT(WINAPI *)(HINSTANCE, DWORD, REFIID, LPVOID, LPUNKNOWN))(
            (void *)(uintptr_t)GetProcAddress(s_dev.dll, "DirectInput8Create"));
        if (!s_dev.create) {
            FreeLibrary(s_dev.dll);
            s_dev.dll = NULL;
            return 0;
        }
    }
    if (FAILED(s_dev.create(GetModuleHandleW(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8A,
                            (LPVOID *)&s_dev.di, NULL))) {
        s_dev.di = NULL;
        return 0;
    }
    return 1;
}

static void guid_string(const GUID *guid, char *out, size_t size) {
    snprintf(out, size, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             (unsigned long)guid->Data1, guid->Data2, guid->Data3, guid->Data4[0],
             guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4], guid->Data4[5],
             guid->Data4[6], guid->Data4[7]);
}

static BOOL CALLBACK EnumDevicesCb(const DIDEVICEINSTANCEA *inst, void *ctx) {
    struct {
        char(*names)[48];
        char(*ids)[48];
        int max, count;
    } *list = ctx;

    if (list->count < list->max) {
        snprintf(list->names[list->count], 48, "%.47s", inst->tszProductName);
        guid_string(&inst->guidInstance, list->ids[list->count], 48);
        list->count++;
    }
    return DIENUM_CONTINUE;
}

static int backend_enumerate(char names[][48], char ids[][48], int max) {
    struct {
        char(*names)[48];
        char(*ids)[48];
        int max, count;
    } list = {names, ids, max, 0};

    if (!dinput_load())
        return 0;
    if (FAILED(s_dev.di->lpVtbl->EnumDevices(s_dev.di, DI8DEVCLASS_GAMECTRL, EnumDevicesCb, &list,
                                          DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK)))
        return 0;
    return list.count;
}

/* The private pass that finds the device the identity names: "" takes the
 * first force feedback controller. */
static BOOL CALLBACK FindDeviceCb(const DIDEVICEINSTANCEA *inst, void *ctx) {
    struct {
        const char *id;
        int found;
    } *find = ctx;
    char id[64];

    guid_string(&inst->guidInstance, id, sizeof(id));
    if (find->id[0] && strcmp(find->id, id) != 0)
        return DIENUM_CONTINUE;
    find->found = 1;
    s_dev.instance = inst->guidInstance;
    snprintf(s_dev.name, sizeof(s_dev.name), "%.47s", inst->tszProductName);
    return DIENUM_STOP;
}

static BOOL CALLBACK CountEffectsCb(const DIEFFECTINFOA *info, void *ctx) {
    (void)info;
    *(int *)ctx = 1;
    return DIENUM_CONTINUE;
}

static BOOL CALLBACK EnumObjectsCb(const DIDEVICEOBJECTINSTANCEA *obj, void *ctx) {
    (void)ctx;
    if (s_dev.object_count >= (int)(sizeof(s_dev.object) / sizeof(s_dev.object[0])))
        return DIENUM_STOP;
    {
        DIOBJECTDATAFORMAT *o = &s_dev.object[s_dev.object_count];

        o->pguid = NULL;
        o->dwFlags = 0;
        if (obj->dwType & DIDFT_AXIS) {
            if (s_dev.axes >= WHEEL_AXES_MAX)
                return DIENUM_CONTINUE;
            o->dwOfs = (DWORD)(s_dev.axes * 4);
            o->dwType = obj->dwType;
            snprintf(s_dev.axis_name[s_dev.axes], sizeof(s_dev.axis_name[0]), "%.31s",
                     obj->tszName);
            s_dev.axes++;
        } else if (obj->dwType & DIDFT_POV) {
            if (s_dev.povs >= WHEEL_POVS_MAX)
                return DIENUM_CONTINUE;
            o->dwOfs = (DWORD)(STATE_POV(s_dev.povs) * 4);
            o->dwType = obj->dwType;
            s_dev.povs++;
        } else if (obj->dwType & DIDFT_BUTTON) {
            int index = (int)((obj->dwType >> 8) & 0xFF);
            if (index >= WHEEL_BUTTONS_MAX)
                return DIENUM_CONTINUE;
            o->dwOfs = (DWORD)(STATE_BTN(index) * 4 + (index & 3));
            o->dwType = obj->dwType;
        } else {
            return DIENUM_CONTINUE;
        }
        s_dev.object_count++;
    }
    return DIENUM_CONTINUE;
}

static HWND game_hwnd(void) {
    SDL_Window *window = Psyz_GetWindow_SDL3();

    if (!window)
        return NULL;
    return (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                         SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
}

static int create_constant_effect(void) {
    DIEFFECT effect;

    memset(&effect, 0, sizeof(effect));
    memset(&s_dev.cf, 0, sizeof(s_dev.cf));
    s_dev.effect_dir = 1;
    effect.dwSize = sizeof(effect);
    effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    effect.dwDuration = INFINITE;
    effect.dwGain = DI_FFNOMINALMAX;
    effect.dwTriggerButton = DIEB_NOTRIGGER;
    effect.cAxes = 1;
    effect.rgdwAxes = (DWORD *)&s_dev.effect_axis;
    effect.rglDirection = &s_dev.effect_dir;
    effect.cbTypeSpecificParams = sizeof(s_dev.cf);
    effect.lpvTypeSpecificParams = &s_dev.cf;
    if (FAILED(s_dev.dev->lpVtbl->CreateEffect(s_dev.dev, &GUID_ConstantForce, &effect,
                                                 &s_dev.constant, NULL)))
        return 0;
    s_dev.constant->lpVtbl->Start(s_dev.constant, 1, 0);
    return 1;
}

static int create_damper_effect(void) {
    DIEFFECT effect;

    memset(&effect, 0, sizeof(effect));
    memset(&s_dev.cond, 0, sizeof(s_dev.cond));
    s_dev.cond.dwNegativeSaturation = DI_FFNOMINALMAX;
    s_dev.cond.dwPositiveSaturation = DI_FFNOMINALMAX;
    effect.dwSize = sizeof(effect);
    effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    effect.dwDuration = INFINITE;
    effect.dwGain = DI_FFNOMINALMAX;
    effect.dwTriggerButton = DIEB_NOTRIGGER;
    effect.cAxes = 1;
    effect.rgdwAxes = (DWORD *)&s_dev.effect_axis;
    effect.rglDirection = &s_dev.effect_dir;
    effect.cbTypeSpecificParams = sizeof(s_dev.cond);
    effect.lpvTypeSpecificParams = &s_dev.cond;
    if (FAILED(s_dev.dev->lpVtbl->CreateEffect(s_dev.dev, &GUID_Damper, &effect, &s_dev.damper,
                                                 NULL)))
        return 0;
    s_dev.damper->lpVtbl->Start(s_dev.damper, 1, 0);
    return 1;
}

static void backend_close(void) {
    if (s_dev.constant) {
        s_dev.constant->lpVtbl->Stop(s_dev.constant);
        s_dev.constant->lpVtbl->Release(s_dev.constant);
        s_dev.constant = NULL;
    }
    if (s_dev.damper) {
        s_dev.damper->lpVtbl->Stop(s_dev.damper);
        s_dev.damper->lpVtbl->Release(s_dev.damper);
        s_dev.damper = NULL;
    }
    if (s_dev.dev) {
        s_dev.dev->lpVtbl->Unacquire(s_dev.dev);
        s_dev.dev->lpVtbl->Release(s_dev.dev);
        s_dev.dev = NULL;
    }
    s_dev.acquired = s_dev.exclusive = s_dev.has_ffb = s_dev.has_damper = 0;
    s_dev.sent_magnitude = s_dev.sent_coefficient = -1;
    s_dev.name[0] = '\0';
    s_dev.id[0] = '\0';
    s_dev.axes = s_dev.povs = s_dev.object_count = 0;
}

/* Opens the device the identity names. The status line reports how it
 * ended: exclusive with force, shared without force, or not found. */
static int backend_open(const char *id) {
    struct {
        const char *id;
        int found;
    } find = {id && *id ? id : "", 0};
    DIDEVCAPS caps;
    int constant_support = 0;
    HWND hwnd;

    backend_close();
    if (!dinput_load()) {
        set_status("No DirectInput", "DirectInput (dinput8.dll) is unavailable.");
        return 0;
    }
    if (FAILED(s_dev.di->lpVtbl->EnumDevices(s_dev.di, DI8DEVCLASS_GAMECTRL, FindDeviceCb, &find,
                                          DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK)) ||
        !find.found) {
        set_status("Not found", "No force feedback wheel is attached.");
        return 0;
    }
    guid_string(&s_dev.instance, s_dev.id, sizeof(s_dev.id));
    if (FAILED(s_dev.di->lpVtbl->CreateDevice(s_dev.di, &s_dev.instance, &s_dev.dev, NULL))) {
        s_dev.dev = NULL;
        set_status("Error", "The wheel cannot be opened.");
        return 0;
    }
    memset(&s_dev.format, 0, sizeof(s_dev.format));
    s_dev.format.dwSize = sizeof(s_dev.format);
    s_dev.format.dwObjSize = sizeof(DIOBJECTDATAFORMAT);
    s_dev.format.dwFlags = DIDF_ABSAXIS;
    s_dev.format.dwDataSize = (DWORD)(STATE_LONGS * 4);
    s_dev.format.rgodf = s_dev.object;
    if (FAILED(s_dev.dev->lpVtbl->EnumObjects(
                   s_dev.dev, EnumObjectsCb, NULL, DIDFT_AXIS | DIDFT_BUTTON | DIDFT_POV)) ||
        s_dev.axes == 0) {
        set_status("Error", "The wheel reports no axes.");
        backend_close();
        return 0;
    }
    s_dev.format.dwNumObjs = (DWORD)s_dev.object_count;
    if (FAILED(s_dev.dev->lpVtbl->SetDataFormat(s_dev.dev, &s_dev.format))) {
        set_status("Error", "The wheel's data format cannot be set.");
        backend_close();
        return 0;
    }
    for (int i = 0; i < s_dev.axes; i++) {
        DIPROPRANGE range;
        memset(&range, 0, sizeof(range));
        range.diph.dwSize = sizeof(range);
        range.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        range.diph.dwObj = s_dev.object[i].dwOfs;
        range.diph.dwHow = DIPH_BYOFFSET;
        if (SUCCEEDED(s_dev.dev->lpVtbl->GetProperty(s_dev.dev, DIPROP_RANGE, &range.diph))) {
            s_dev.axis_min[i] = range.lMin;
            s_dev.axis_max[i] = range.lMax;
        } else {
            s_dev.axis_min[i] = 0;
            s_dev.axis_max[i] = 65535;
        }
    }
    memset(&caps, 0, sizeof(caps));
    caps.dwSize = sizeof(caps);
    s_dev.dev->lpVtbl->GetCapabilities(s_dev.dev, &caps);
    if (!(caps.dwFlags & DIDC_FORCEFEEDBACK)) {
        set_status("No FFB", "The device reports no force feedback.");
        backend_close();
        return 0;
    }
    s_dev.dev->lpVtbl->EnumEffects(s_dev.dev, CountEffectsCb, &constant_support,
                                     DIEFT_CONSTANTFORCE);
    if (!constant_support) {
        set_status("No FFB", "The wheel reports no constant force effect.");
        backend_close();
        return 0;
    }
    hwnd = game_hwnd();
    if (!hwnd) {
        /* the game window is not up yet (the first apply runs before the
         * video starts): the field tick retries the open */
        set_status("Waiting", "The game window is not open yet; the wheel is retried.");
        backend_close();
        return 0;
    }
    if (FAILED(s_dev.dev->lpVtbl->SetCooperativeLevel(s_dev.dev, hwnd,
                                                         DISCL_EXCLUSIVE | DISCL_BACKGROUND)) ||
        FAILED(s_dev.dev->lpVtbl->Acquire(s_dev.dev))) {
        /* Force feedback needs the exclusive level; when another
         * application holds the wheel, read it shared and say so. */
        s_dev.dev->lpVtbl->Unacquire(s_dev.dev);
        if (FAILED(s_dev.dev->lpVtbl->SetCooperativeLevel(
                s_dev.dev, hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND)) ||
            FAILED(s_dev.dev->lpVtbl->Acquire(s_dev.dev))) {
            set_status("Busy", "Another application has the wheel.");
            backend_close();
            return 0;
        }
        s_dev.exclusive = 0;
    } else {
        s_dev.exclusive = 1;
    }
    s_dev.acquired = 1;
    s_dev.has_ffb = create_constant_effect() ? 1 : 0;
    s_dev.has_damper = s_dev.has_ffb ? create_damper_effect() : 0;
    if (s_dev.has_ffb) {
        set_status(s_dev.name, "Connected: force feedback active.");
        if (!s_dev.has_damper)
            set_status(s_dev.name,
                       "Connected: force feedback active. This wheel has no damper effect; "
                       "hold is a centering force.");
    } else if (s_dev.exclusive) {
        set_status("No FFB", "The wheel's constant force effect cannot be created.");
    } else {
        set_status("Busy", "Another application has the wheel; steering works, force does not.");
    }
    s_dev.sent_magnitude = s_dev.sent_coefficient = -1;
    return 1;
}

static int backend_open_ok(void) { return s_dev.acquired; }
static int backend_exclusive(void) { return s_dev.exclusive; }
static int backend_damper_ok(void) { return s_dev.has_damper; }
static const char *backend_device_brief(void) { return s_dev.name; }

static int backend_poll(void) {
    HRESULT hr;

    if (!s_dev.dev)
        return 0;
    s_dev.dev->lpVtbl->Poll(s_dev.dev);
    memcpy(s_dev.prev_state, s_dev.state, sizeof(s_dev.state));
    hr = s_dev.dev->lpVtbl->GetDeviceState(s_dev.dev, sizeof(s_dev.state), s_dev.state);
    if ((hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) &&
        SUCCEEDED(s_dev.dev->lpVtbl->Acquire(s_dev.dev)))
        hr = s_dev.dev->lpVtbl->GetDeviceState(s_dev.dev, sizeof(s_dev.state), s_dev.state);
    return SUCCEEDED(hr);
}

/* The steering axis of the effects: the configured axis, else the first. */
static LONG effect_axis_offset(void) {
    int axis = s_cfg.axis[0] >= 0 && s_cfg.axis[0] < s_dev.axes ? s_cfg.axis[0] : 0;

    return (LONG)(axis * 4);
}

/* One INFINITE effect each, kept playing, its magnitude updated per field
 * (SetParameters while playing, as DuckStation updates its effects). */
static void backend_effects(long magnitude, long coefficient) {
    if (!s_dev.has_ffb)
        return;
    if (magnitude > 10000)
        magnitude = 10000;
    if (magnitude < -10000)
        magnitude = -10000;
    if (coefficient > 10000)
        coefficient = 10000;
    if (coefficient < -10000)
        coefficient = -10000;
    if (magnitude != s_dev.sent_magnitude) {
        DIEFFECT effect;
        s_dev.effect_axis = effect_axis_offset();
        s_dev.cf.lMagnitude = magnitude;
        memset(&effect, 0, sizeof(effect));
        effect.dwSize = sizeof(effect);
        effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
        effect.cAxes = 1;
        effect.rgdwAxes = (DWORD *)&s_dev.effect_axis;
        effect.rglDirection = &s_dev.effect_dir;
        effect.cbTypeSpecificParams = sizeof(s_dev.cf);
        effect.lpvTypeSpecificParams = &s_dev.cf;
        s_dev.constant->lpVtbl->SetParameters(s_dev.constant, &effect,
                                          DIEP_DIRECTION | DIEP_TYPESPECIFICPARAMS);
        s_dev.sent_magnitude = magnitude;
    }
    if (s_dev.has_damper && coefficient != s_dev.sent_coefficient) {
        DIEFFECT effect;
        s_dev.effect_axis = effect_axis_offset();
        /* positive coefficients resist the motion in both directions */
        s_dev.cond.lNegativeCoefficient = coefficient;
        s_dev.cond.lPositiveCoefficient = coefficient;
        memset(&effect, 0, sizeof(effect));
        effect.dwSize = sizeof(effect);
        effect.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
        effect.cAxes = 1;
        effect.rgdwAxes = (DWORD *)&s_dev.effect_axis;
        effect.rglDirection = &s_dev.effect_dir;
        effect.cbTypeSpecificParams = sizeof(s_dev.cond);
        effect.lpvTypeSpecificParams = &s_dev.cond;
        s_dev.damper->lpVtbl->SetParameters(s_dev.damper, &effect,
                                          DIEP_DIRECTION | DIEP_TYPESPECIFICPARAMS);
        s_dev.sent_coefficient = coefficient;
    }
}

static const char *backend_axis_name(int axis) {
    static char fallback[32];

    if (axis >= 0 && axis < s_dev.axes && s_dev.axis_name[axis][0])
        return s_dev.axis_name[axis];
    snprintf(fallback, sizeof(fallback), "Axis %d", axis);
    return fallback;
}

static float axis_normalized(int axis, const LONG *state) {
    LONG v;
    float lo, hi;

    if (axis < 0 || axis >= s_dev.axes || axis >= WHEEL_AXES_MAX)
        return 0.0f;
    v = state[axis];
    lo = (float)s_dev.axis_min[axis];
    hi = (float)s_dev.axis_max[axis];
    if (hi <= lo)
        return 0.0f;
    return clampf(((float)v - lo) / (hi - lo) * 2.0f - 1.0f, -1.0f, 1.0f);
}

static float backend_axis_value(int axis) {
    if (!s_dev.acquired)
        return 0.0f;
    return axis_normalized(axis, s_dev.state);
}

/* Buttons 0..127 are the device's own; 128.. the hats' four directions. */
static int button_state(int button, const LONG *state) {
    if (button >= 0 && button < WHEEL_BUTTONS_MAX)
        return ((state[STATE_BTN(button)] >> ((button & 3) * 8)) & 0xFF) != 0;
    if (button >= 128 && button < 128 + WHEEL_POVS_MAX * 4) {
        int hat = (button - 128) / 4, want = (button - 128) % 4;
        DWORD pov = (DWORD)state[STATE_POV(hat)];
        if (pov == 0xFFFF)
            return 0; /* neutral */
        return pov / 4500 == (DWORD)want;
    }
    return 0;
}

static int backend_button_down(int button) {
    if (!s_dev.acquired)
        return 0;
    return button_state(button, s_dev.state);
}

static void backend_capture_start(void) {
    s_capture.armed = 1;
    s_capture.watching = 1;
    s_capture.moved = -1;
    s_capture.pressed = -1;
}

static void backend_capture_scan(void) {
    if (!s_capture.watching)
        return;
    if (s_capture.armed) {
        s_capture.armed = 0; /* the state now is the baseline */
        return;
    }
    for (int i = 0; i < s_dev.axes; i++) {
        float d = axis_normalized(i, s_dev.state) - axis_normalized(i, s_dev.prev_state);
        if (fabsf(d) > 0.30f && s_capture.moved < 0)
            s_capture.moved = i;
    }
    for (int b = 0; b < 128 + WHEEL_POVS_MAX * 4; b++) {
        if (button_state(b, s_dev.state) && !button_state(b, s_dev.prev_state)) {
            s_capture.pressed = b;
            break;
        }
    }
}

#else /* ! _WIN32: no DirectInput; the SDL gamepad path keeps the input */

static int backend_enumerate(char names[][48], char ids[][48], int max) {
    (void)names;
    (void)ids;
    (void)max;
    return 0;
}
static int backend_open(const char *id) {
    (void)id;
    return 0;
}
static void backend_close(void) {}
static int backend_open_ok(void) { return 0; }
static int backend_exclusive(void) { return 0; }
static int backend_damper_ok(void) { return 0; }
static int backend_poll(void) { return 0; }
static void backend_effects(long magnitude, long coefficient) {
    (void)magnitude;
    (void)coefficient;
}
static const char *backend_axis_name(int axis) {
    static char name[32];
    snprintf(name, sizeof(name), "Axis %d", axis);
    return name;
}
static float backend_axis_value(int axis) {
    (void)axis;
    return 0.0f;
}
static int backend_button_down(int button) {
    (void)button;
    return 0;
}
static const char *backend_device_brief(void) { return ""; }
static void backend_capture_start(void) {
    s_capture.armed = 1;
    s_capture.watching = 1;
    s_capture.moved = -1;
    s_capture.pressed = -1;
}
static void backend_capture_scan(void) {}

#endif

/* ---- the pipeline's public side ---- */

void Rr4WheelFfbSetFieldRate(double fields_per_second) {
    if (fields_per_second > 0.0)
        s_cfg.dt = 1.0 / fields_per_second;
}

void Rr4WheelFfbApply(const Rr4Prefs *p) {
    char previous[RR4_WHEEL_DEVICE_MAX];

    memcpy(s_cfg.pad_type, p->pad_type, sizeof(s_cfg.pad_type));
    snprintf(previous, sizeof(previous), "%s", s_cfg.device);
    snprintf(s_cfg.device, sizeof(s_cfg.device), "%s", p->wheel_device);
    s_cfg.strength = p->wheel_ffb_strength;
    s_cfg.smoothing = p->wheel_ffb_smoothing;
    s_cfg.invert = p->wheel_ffb_invert != 0;
    s_cfg.texture = p->wheel_road_texture != 0;
    s_cfg.hold = p->wheel_hold_strength;
    s_cfg.soft_lock = p->wheel_soft_lock;
    s_cfg.rotation = p->wheel_rotation;
    memcpy(s_cfg.axis, p->wheel_axis, sizeof(s_cfg.axis));
    memcpy(s_cfg.buttons, p->wheel_buttons, sizeof(s_cfg.buttons));

    s_device_port = -1;
    for (int port = 0; port < 2; port++)
        if (wheel_pad(p->pad_type[port]) && s_device_port < 0)
            s_device_port = port;
    if (s_device_port < 0) {
        backend_close();
        set_status("Off", "No port is set to the Wheel or JogCon controller type.");
        return;
    }
    if (headless_run()) {
        backend_close();
        set_status("Headless", "A headless run decodes the game's force stream but drives no device.");
        return;
    }
    if (strcmp(previous, s_cfg.device) != 0 || !backend_open_ok()) {
        s_next_open = 0; /* try at once */
        backend_open(s_cfg.device);
    }
}

/* A failed open is retried at the field tick, throttled: the wheel can be
 * plugged in (or freed by another application) at any time. Never in a
 * headless run (the stream is decoded, no device is driven). */
static void throttled_open(void) {
    Uint64 now = SDL_GetTicks();

    if (headless_run())
        return;
    if (now < s_next_open)
        return;
    s_next_open = now + 3000;
    backend_open(s_cfg.device);
}

/* The steering the game sees: full lock inside the arc the rotation
 * setting draws, clamped past it (the soft lock takes over there). */
static float game_steering(float phys) {
    float scale = s_cfg.rotation > 270 ? (float)s_cfg.rotation / 270.0f : 1.0f;

    return clampf(phys * scale, -1.0f, 1.0f);
}

static float pedal_value(int axis) {
    if (axis < 0)
        return 0.0f; /* unbound rests released */
    return clampf((backend_axis_value(axis) + 1.0f) * 0.5f, 0.0f, 1.0f);
}

/* The device drives the wheel port's frame itself (the SDL platform layer
 * samples its own gamepads before this hook runs; Psyz_PadsSet after it is
 * what the controllers send at this blank, as RR4_PAD_SCRIPT does). The
 * frame follows the pad type: the neGcon's analog steering and pedals for
 * the Wheel, the JogCon's dial for the JogCon — the dial takes the same
 * rotation mapping and soft lock, and its throttle stays digital as on
 * the real controller (the game reads it from the bound buttons). */
static void wheel_input_frame(int port) {
    PsyzPadInput in;
    char frame[PSYZ_PAD_BUF_LEN];
    PsyzControllerKind kind =
        s_cfg.pad_type[port] == RR4_PAD_WHEEL ? PSYZ_CTRL_NEGCON : PSYZ_CTRL_JOGCON;

    memset(&in, 0, sizeof(in));
    in.left_x = in.left_y = in.right_x = in.right_y = 0x80;
    in.steering = game_steering(backend_axis_value(s_cfg.axis[0]));
    if (kind == PSYZ_CTRL_NEGCON) {
        in.pedal[0] = pedal_value(s_cfg.axis[1]);
        in.pedal[1] = pedal_value(s_cfg.axis[2]);
    }
    for (int i = 0; i < RR4_PREFS_BUTTONS; i++) {
        int b = s_cfg.buttons[i];
        if (b >= 0 && backend_button_down(b))
            in.buttons |= 1u << i;
    }
    if (Psyz_PadsBuildFrame(port, kind, &in, frame) == 0)
        Psyz_PadsSet(port, frame, (int)sizeof(frame));
}

static void wheel_pads_input(void) {
    if (s_prev_cb)
        s_prev_cb();
    if (s_device_port < 0 || s_cfg.paused)
        return;
    if (!backend_open_ok()) {
        throttled_open();
        return;
    }
    if (backend_poll()) {
        backend_capture_scan();
        wheel_input_frame(s_device_port);
    }
}

void Rr4WheelFfbInstall(void) {
    if (s_installed)
        return;
    s_installed = 1;
    s_prev_cb = Psyz_SetPadsInputCb(wheel_pads_input);
}

/* What the device is driven with this field. The kick is added after the
 * filter (it is an envelope already); the damper-less hold is a centering
 * force; the soft lock opposes the overshoot past the game's arc. */
static void apply_device(WheelPipe *w, float phys, float kick) {
    float out, strength = s_cfg.strength / 100.0f, hold = s_cfg.hold / 100.0f;
    long magnitude, coefficient;

    out = (w->sign * w->magnitude + kick) * strength +
          soft_lock_force(phys) * (s_cfg.soft_lock / 100.0f);
    if (!backend_damper_ok() && w->damper > 0.001f)
        out += -phys * 0.3f * hold * w->damper;
    if (s_cfg.invert)
        out = -out;
    out = clampf(out, -FFB_FORCE_CEILING, FFB_FORCE_CEILING);
    magnitude = (long)(out * 10000.0f);
    coefficient = (long)(w->damper * hold * FFB_DAMPER_CEILING * 10000.0f);
    backend_effects(magnitude, coefficient);
    w->out = magnitude;
}

void Rr4WheelFfbField(int port, unsigned char actuator, int rumble_active) {
    WheelPipe *w;
    float level, t_mag, t_damper, tau, kick;
    int klass, sign;

    if (port < 0 || port > 1 || !wheel_pad(s_cfg.pad_type[port]))
        return;
    w = &s_pipe[port];
    w->actuator = actuator;
    w->rumble = rumble_active != 0;
    decode(actuator, &w->command, &w->pulse, &w->level);

    /* the one-tick envelopes decay at the field rate */
    w->kick *= (float)exp(-s_cfg.dt / 0.050);
    w->end_hold *= (float)exp(-s_cfg.dt / 0.300);
    if (w->rumble && w->pulse == RR4_WHEEL_CMD_START)
        w->kick = 1.0f;
    if (w->rumble && w->pulse == RR4_WHEEL_CMD_END)
        w->end_hold = 1.0f;

    level = w->level / 15.0f;
    klass = !w->rumble || w->command == RR4_WHEEL_CMD_STOP ? WHEEL_CLASS_OFF
           : w->command == RR4_WHEEL_CMD_HOLD              ? WHEEL_CLASS_HOLD
                                                          : WHEEL_CLASS_FORCE;
    sign = klass == WHEEL_CLASS_FORCE ? (w->command == RR4_WHEEL_CMD_RIGHT ? 1 : -1) : 0;

    /* a direction reversal keeps only what the new level asks: the flip
     * itself is immediate — the sign is never filtered — and this trims a
     * stronger residue of the old direction so the new force is exact */
    if (klass == WHEEL_CLASS_FORCE && w->force_class == WHEEL_CLASS_FORCE && sign != w->sign &&
        w->magnitude > level)
        w->magnitude = level;
    /* a class change snaps the state to what the new command asks instead
     * of gliding through the residue of the old one: silence at once */
    if (klass != w->force_class) {
        if (klass == WHEEL_CLASS_OFF)
            w->magnitude = 0.0f;
        w->force_class = klass;
    }
    w->sign = sign;

    /* the game's steering resistance always opposes the input; the JogCon
     * commands turn the dial, the wheel's force comes from the same
     * direction the motor pushed it */
    t_mag = klass == WHEEL_CLASS_FORCE ? level : 0.0f;
    t_damper = klass == WHEEL_CLASS_HOLD ? level : 0.0f;
    if (w->rumble) {
        /* the race end re-arms the damper while the game's stream has
         * already gone silent (the dial parks where it stopped) */
        if (w->end_hold * 0.5f > t_damper)
            t_damper = w->end_hold * 0.5f;
        /* the race start: the resistance drops for the kick */
        if (w->kick > 0.0f)
            t_damper *= 1.0f - w->kick;
    }
    if (s_cfg.paused) {
        t_mag = 0.0f;
        t_damper = 0.0f;
    }
    /* the game's intentional jitter (level 12 and up subtracts a rand per
     * tick, carparam.c) rides on the magnitude: filtering it harder when
     * the road texture setting is off */
    tau = (float)s_cfg.smoothing * (s_cfg.texture ? 1.0f : 3.0f) / 1000.0f;
    w->magnitude = approach_magnitude(w->magnitude, t_mag, tau, (float)s_cfg.dt);
    w->damper = approach_damper(w->damper, t_damper, tau, (float)s_cfg.dt);
    kick = w->rumble && w->kick > 0.001f ? 0.4f * w->kick : 0.0f;

    if (s_device_port == port && backend_open_ok()) {
        apply_device(w, backend_axis_value(s_cfg.axis[0]), kick);
    } else {
        /* no device (another platform, headless): what would be driven */
        float out = (w->sign * w->magnitude + kick) * (s_cfg.strength / 100.0f);
        if (s_cfg.invert)
            out = -out;
        w->out = (long)(clampf(out, -FFB_FORCE_CEILING, FFB_FORCE_CEILING) * 10000.0f);
        if (s_device_port == port)
            throttled_open();
    }
}

void Rr4WheelFfbPause(int paused) {
    s_cfg.paused = paused != 0;
    if (paused) {
        for (int port = 0; port < 2; port++) {
            WheelPipe *w = &s_pipe[port];
            w->sign = 0;
            w->magnitude = w->damper = w->kick = w->end_hold = 0.0f;
            w->force_class = WHEEL_CLASS_OFF;
            w->out = 0;
        }
        backend_effects(0, 0);
    }
}

/* The settings panel runs no fields: poll for the capture and keep the
 * wheel at rest while it is open. */
void Rr4WheelFfbIdlePoll(void) {
    if (s_device_port < 0)
        return;
    if (!backend_open_ok()) {
        throttled_open();
        return;
    }
    if (backend_poll()) {
        backend_capture_scan();
        backend_effects(0, 0);
    }
}

int Rr4WheelFfbSnapshot(int port, Rr4WheelFfbState *out) {
    if (port < 0 || port > 1 || !wheel_pad(s_cfg.pad_type[port]))
        return 0;
    out->actuator = s_pipe[port].actuator;
    out->rumble_active = s_pipe[port].rumble;
    out->command = s_pipe[port].command;
    out->pulse = s_pipe[port].pulse;
    out->level = s_pipe[port].level;
    /* the effective signed force: the sign is immediate, the magnitude
     * smoothed (the log shows the crisp flips) */
    out->force = (float)s_pipe[port].sign * s_pipe[port].magnitude;
    out->damper = s_pipe[port].damper;
    out->out_force = s_pipe[port].out;
    out->exclusive = s_device_port == port && backend_open_ok() && backend_exclusive();
    return 1;
}

int Rr4WheelFfbDevices(char names[][48], char ids[][48], int max) {
    return backend_enumerate(names, ids, max);
}

void Rr4WheelFfbStatus(char brief[48], char status[192]) {
    if (s_device_port < 0) {
        snprintf(brief, 48, "Off");
        snprintf(status, 192, "No port is set to the Wheel or JogCon controller type.");
        return;
    }
#ifndef _WIN32
    snprintf(brief, 48, "No FFB");
    snprintf(status, 192,
             "This platform has no DirectInput force feedback; the wheel steers through the "
             "SDL gamepad path.");
#else
    if (backend_open_ok()) {
        snprintf(brief, 48, "%.47s", s_status_brief[0] ? s_status_brief : backend_device_brief());
        snprintf(status, 192, "%.191s", s_status_text);
    } else {
        snprintf(brief, 48, "%.47s", s_status_brief[0] ? s_status_brief : "Not found");
        snprintf(status, 192, "%.191s",
                 s_status_text[0] ? s_status_text
                                  : "No force feedback wheel is attached. Plug it in; the "
                                    "connection is retried while the game runs.");
    }
#endif
}

const char *Rr4WheelFfbAxisName(int axis) { return backend_axis_name(axis); }

const char *Rr4WheelFfbButtonName(int button) {
    static char name[32];
    static const char *const kHatDirs[4] = {"up", "right", "down", "left"};

    if (button < 0)
        return "Unbound";
    if (button < 128) {
        snprintf(name, sizeof(name), "Button %d", button);
        return name;
    }
    snprintf(name, sizeof(name), "Hat %d %s", (button - 128) / 4 + 1,
             kHatDirs[(button - 128) % 4]);
    return name;
}

int Rr4WheelFfbCaptureAxis(int *axis) {
    if (s_capture.moved < 0)
        return 0;
    *axis = s_capture.moved;
    s_capture.moved = -1;
    s_capture.watching = 0;
    return 1;
}

int Rr4WheelFfbCaptureButton(int *button) {
    if (s_capture.pressed < 0)
        return 0;
    *button = s_capture.pressed;
    s_capture.pressed = -1;
    s_capture.watching = 0;
    return 1;
}

void Rr4WheelFfbCaptureStart(void) { backend_capture_start(); }
