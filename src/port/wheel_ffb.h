#ifndef RR4_PORT_WHEEL_FFB_H
#define RR4_PORT_WHEEL_FFB_H

#include <stddef.h>

#include "preferences.h"

/* The racing wheel as a port-side force feedback path for two pad types.
 *
 * RR4_PAD_WHEEL presents the neGcon (PsyzControllerKind 0x23): 256-step
 * analog steering and the analog I / II pedals. RR4_PAD_JOGCON presents
 * the game's own JogCon (0xE3): the dial from the steering axis, digital
 * throttle from the bound buttons as on the real controller.
 *
 * Both drive their force feedback from the same tap, not from the pad: the
 * game composes the JogCon dial motor command (ControllerState5C.actuator44,
 * game/system/pad.h) for a player's pad every race tick whatever the
 * emulated type — with a JogCon pad it is exactly the byte the game sends
 * the motor over the serial line — so this module reads it read-only each
 * field and translates it to the wheel:
 *   0x1X / 0x2X  turn right / left: a signed constant force, the game's
 *                steering resistance (it always opposes the steering input)
 *   0x3X         hold: a velocity damper, not DuckStation's bang-bang hold
 *   0x0X         stop: the force releases at once (the stream went silent)
 *   0x8X         once at the race start: a brief torque release / kick
 *   0xCX         an actuator-alignment pulse: ramp down, damper re-arms
 * The stream changes at the original race tick (RaceSlowTick, 30 Hz NTSC /
 * 25 Hz PAL), so the pipeline smooths it — the force's magnitude through
 * a one-pole low-pass of ffb_smoothing ms with a generous slew cap, its
 * sign applied at once, the hold's damper leading in about a field — and
 * the device is updated every field. rumbleActive50 gates it: outside a
 * race the wheel rests at zero. With a JogCon pad the game also gates the
 * direction by its own dial range (Options.wheel[i].range01): holds
 * beyond the calibrated arc, directional force inside it — the decoder
 * reads neither the dial nor its range and both streams decode correctly.
 *
 * Input: on Windows the configured DirectInput device is read directly
 * (dinput8.dll loaded at run time, so nothing is linked and other platforms
 * build unchanged) and drives the port's frame through
 * Psyz_PadsBuildFrame / Psyz_PadsSet — the same route the SDL platform
 * layer and RR4_PAD_SCRIPT use: neGcon frames for the Wheel, JogCon
 * frames for the JogCon. Elsewhere (or without a device) the SDL gamepad
 * path keeps driving the port and force feedback is off. The game's own
 * vibration option (Options.wheel[i].rumble02) scales the tapped level on
 * top of the strength setting below. */

/* The command nibble the game composed (src/main/system/pad3.c composes it
 * from the direction / level the race sets, src/main/car/carparam.c). */
enum {
    RR4_WHEEL_CMD_STOP = 0,
    RR4_WHEEL_CMD_RIGHT = 1,
    RR4_WHEEL_CMD_LEFT = 2,
    RR4_WHEEL_CMD_HOLD = 3,
    RR4_WHEEL_CMD_START = 8, /* drop revolutions (PadRumbleStart) */
    RR4_WHEEL_CMD_END = 12,  /* new hold position (PadRumbleStop) */
};

/* The last decoded tap of one wheel port, for the settings status and
 * RR4_FFB_LOG (diagnostics.c). */
typedef struct Rr4WheelFfbState {
    unsigned char actuator;   /* the tapped actuator44 */
    int rumble_active;        /* rumbleActive50 */
    int command;              /* RR4_WHEEL_CMD_STOP / RIGHT / LEFT / HOLD of
                                 the direction bits */
    int pulse;                /* 0, or RR4_WHEEL_CMD_START / END while the
                                 one-tick gate is up */
    int level;                /* the strength nibble, 0..15 */
    float force;              /* the effective signed force: the sign is
                                 immediate, the magnitude smoothed */
    float damper;             /* the smoothed damper coefficient, 0..1 */
    long out_force;           /* the device magnitude after the gains, 0
                                 without a device */
    int exclusive;            /* the device is acquired exclusively */
} Rr4WheelFfbState;

/* 1 when the port runs the wheel (its pad type is Wheel or JogCon). */
int Rr4WheelFfbSnapshot(int port, Rr4WheelFfbState *out);

/* Copies the wheel-relevant preferences (the pad types included, so a
 * headless RR4_PAD_TYPE=wheel or =jogcon run reaches the pipeline too) and
 * opens / closes the device the choice names. Called from Rr4PrefsApply
 * and from the diagnostics init. */
void Rr4WheelFfbApply(const Rr4Prefs *prefs);

/* Installs the per-blank input hook of an interactive run: it chains
 * whatever Psyz_SetPadsInputCb hook is already there (the diagnostics
 * script input) and then, when a device is open, replaces the wheel port's
 * frame with the device's own read. */
void Rr4WheelFfbInstall(void);

/* The field rate for the pipeline's filters (59.82 NTSC / 49.75 PAL),
 * chosen once at startup. */
void Rr4WheelFfbSetFieldRate(double fields_per_second);

/* One field of the tap: the game bytes of a player pad, read by the host
 * (which links the game). Ports whose type is not the Wheel or the JogCon
 * ignore it. */
void Rr4WheelFfbField(int port, unsigned char actuator, int rumble_active);

/* While the settings panel runs no field is driven: this polls the device
 * (so axis / button capture works) and keeps the wheel at zero force.
 * Pause ramps the forces down and resets the pipeline; unpause resumes. */
void Rr4WheelFfbPause(int paused);
void Rr4WheelFfbIdlePoll(void);

/* The devices to list in the settings: their names, and the instance GUID
 * strings the preferences save. Returns the count. */
int Rr4WheelFfbDevices(char names[][48], char ids[][48], int max);

/* The device's state for the settings status row. */
void Rr4WheelFfbStatus(char brief[48], char status[192]);

/* Capture (the settings panel asks each present): the axis that moved or
 * the button that was pressed since the capture started. Returns 1 when one
 * was seen; the caller ends the capture. */
int Rr4WheelFfbCaptureAxis(int *axis);
int Rr4WheelFfbCaptureButton(int *button);
/* Begin watching for the next axis / button press. */
void Rr4WheelFfbCaptureStart(void);

/* Names for the mapping rows, never NULL. */
const char *Rr4WheelFfbAxisName(int axis);
const char *Rr4WheelFfbButtonName(int button);

#endif
