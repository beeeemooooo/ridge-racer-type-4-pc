#ifndef RR4_PORT_WHEEL_FFB_H
#define RR4_PORT_WHEEL_FFB_H

#include <stddef.h>

#include "preferences.h"

/* The racing wheel as the port's fifth controller type (RR4_PAD_WHEEL).
 *
 * The game is presented with a neGcon (PsyzControllerKind 0x23), so it reads
 * 256-step analog steering and the analog I / II pedals. Its force feedback
 * does not come from that controller: the game composes the JogCon's dial
 * motor command (ControllerState5C.actuator44, game/system/pad.h) for a
 * player's pad every race tick regardless of the emulated type, so this
 * module taps that byte read-only each field and translates it to the
 * wheel:
 *   0x1X / 0x2X  turn right / left: a signed constant force, the game's
 *                steering resistance (it always opposes the steering input)
 *   0x3X         hold: a velocity damper, not DuckStation's bang-bang hold
 *   0x0X         stop: the force ramps to zero (a shaped release)
 *   0x8X         once at the race start: a brief torque release / kick
 *   0xCX         once at the race end: ramp down, then the damper re-arms
 * The stream changes at the original race tick (RaceSlowTick, 30 Hz NTSC /
 * 25 Hz PAL), so the pipeline smooths it — a one-pole low-pass of
 * ffb_smoothing ms and a slew limit — and the device is updated every
 * field. rumbleActive50 gates it: outside a race the wheel rests at zero.
 *
 * Input: on Windows the configured DirectInput device is read directly
 * (dinput8.dll loaded at run time, so nothing is linked and other platforms
 * build unchanged) and drives the port's frame through
 * Psyz_PadsBuildFrame / Psyz_PadsSet — the same route the SDL platform
 * layer and RR4_PAD_SCRIPT use. Elsewhere (or without a device) the SDL
 * gamepad path keeps driving the port and force feedback is off. */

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
    float force;              /* the smoothed signed force, -1..1 */
    float damper;             /* the smoothed damper coefficient, 0..1 */
    long out_force;           /* the device magnitude after the gains, 0
                                 without a device */
    int exclusive;            /* the device is acquired exclusively */
} Rr4WheelFfbState;

/* 1 when the port runs the wheel (its pad type), 0 otherwise. */
int Rr4WheelFfbSnapshot(int port, Rr4WheelFfbState *out);

/* Copies the wheel-relevant preferences (the pad types included, so a
 * headless RR4_PAD_TYPE=wheel run reaches the pipeline too) and opens /
 * closes the device the choice names. Called from Rr4PrefsApply and from
 * the diagnostics init. */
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
 * (which links the game). Ports that are not the Wheel type ignore it. */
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
