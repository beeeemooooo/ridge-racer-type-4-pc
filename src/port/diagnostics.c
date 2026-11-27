/* Diagnostics for automated runs (use with PSYZ_HEADLESS=1
 * SDL_AUDIODRIVER=dummy). Built with -DRR4_DIAGNOSTICS=ON only (the default
 * for development builds, off for releases). The syntax of the lists is
 * parsed in diagnostics_parse.c; a malformed entry is reported on stderr and
 * skipped, and a malformed number is ignored with a message.
 *   RR4_FRAME_LIMIT=n  exit after n VSyncs
 *   RR4_CAPTURE=file   write the displayed frame as a PPM when exiting
 *   RR4_VRAM=file      write the whole VRAM as a PPM when exiting
 *   RR4_CAPTURE_AT=l   also write the displayed frame at each VSync of the
 *                      comma list l, as <RR4_CAPTURE or "capture">.<vsync>.ppm;
 *                      an entry a-b/s is every s-th VSync from a to b
 *   RR4_CAPTURE_DISPLAY=1  with PSYZ_HEADLESS=gpu, also write the last
 *                      presented 1280x720 output (window scaling, aspect,
 *                      bars) at each of those VSyncs, as
 *                      <...>.<vsync>.display.ppm
 *   RR4_GPU_DUMP_AT=l  record the GPU commands of the frame after each
 *                      VSync of the comma list l (to the next VSync) as
 *                      <RR4_GPU_DUMP or "gpudump">.<vsync>.psxgpu, a GPUDUMP
 *                      file DuckStation replays, and the VRAM after it as
 *                      <...>.<vsync>.vram (raw 1024x512 16-bit pixels).
 *                      RR4_GPU_DUMP_LEN=n records n VSyncs instead of one
 *                      (frames that take more than one field).
 *   RR4_RASTERIZER=gpu draw with PsyZ's GPU rasterizer at 1x as well; by
 *                      default 1x frames are drawn by the CPU rasterizer.
 *                      Both match the PS1 GPU pixel for pixel; at Nx the
 *                      GPU rasterizer's first pixel of every NxN block is
 *                      the 1x pixel.
 *   RR4_TRACE=n        print the mode state every n VSyncs (with
 *                      PSYZ_FRAME_LOG also "t ms", the host time of
 *                      the log's present_ms column)
 *   RR4_PAD_SCRIPT=s   test input: hold pad buttons over VSync ranges.
 *                      s is a comma list of [2:]button@vsync[+frames]
 *                      (default 4 frames), e.g. "start@400,cross@900+6,
 *                      2:cross@900+6,up@1200". A "2:" prefix presses the
 *                      button on pad 2, otherwise pad 1.
 *                      Buttons: select l3 r3 start up right down left l2 r2
 *                      l1 r1 triangle circle cross square. The controller
 *                      sends the pressed buttons at the exchange of the
 *                      blank before the range, so with one pad the receive
 *                      buffer (PadPorts[port]) shows them over the listed
 *                      VSyncs; with pads in both ports libpad stores port
 *                      1's bytes a vblank earlier (as on the console, and on
 *                      tools/port/ds_script.py). Outside the listed ranges
 *                      the real input passes through, or an idle connected
 *                      digital pad when none is present. Any script keeps
 *                      pad 1 connected; pad 2 only when some step names it.
 *                      Instead of an absolute vsync a step can be anchored
 *                      to a mode: button@mG/I:d presses d VSyncs after each
 *                      entry into ModeGroup G / ModeIndex I (while still in
 *                      it), and a %p suffix repeats the step every p VSyncs,
 *                      e.g. "circle@m1/12:60+4%154" (dialogue) or
 *                      "start@m1/22:120" (skip a replay).
 *                      Analog steps name=value@... hold a host axis for the
 *                      same ranges, as the Escape menu's controller types
 *                      read it (other times it rests): lx ly rx ry (the
 *                      DUAL SHOCK sticks, -1..1, 0 centre), steer (neGcon
 *                      twist / JogCon dial, -1..1) and i ii l (neGcon I, II,
 *                      L, 0..1), e.g. "steer=0.5@m1/53:100+200,i=1@m1/53:0+400".
 *                      Values go through PsyZ's frame builder with its
 *                      default (DuckStation) responses.
 *   RR4_PAD_TYPE=l     controller types for pad 1[,pad 2]: digital (default),
 *                      dualshock, negcon, jogcon or wheel, e.g. "negcon" or
 *                      "digital,dualshock". Wheel is the neGcon's analog
 *                      steering and pedals with the port-side force
 *                      feedback path (wheel_ffb.c); jogcon also drives a
 *                      force feedback wheel through the same path.
 *   RR4_FFB_LOG=file   with a port set to RR4_PAD_TYPE=wheel or jogcon,
 *                      one line per changed actuator byte (the race tick):
 *                      the mode anchor, the byte, the decoded command and
 *                      level, and the force / damper the pipeline would
 *                      drive. Runs without a wheel, for tuning the effect
 *                      vocabulary (directional force at speed, hold when
 *                      idle, the 0x8 race start pulse).
 *   RR4_WATCH=list     with RR4_TRACE, also print globals by name: a comma
 *                      list of name[:size] (size 1, 2 or 4 bytes, default 4,
 *                      signed), e.g. "TitleSceneStage:2,FadeCountdown:2".
 *                      RR4_WATCH and RR4_POKE find the names among the
 *                      executable's exported symbols: macOS builds export
 *                      them, Linux and Windows builds (GCC, Clang, MinGW,
 *                      MSVC) with -DRR4_EXPORT_SYMBOLS=ON, the default when
 *                      the hooks are built (otherwise no name is found).
 *                      name+offset reads a member at a byte offset (decimal
 *                      or 0x hex) into the object, e.g. "SoundState+9904".
 *                      RR4_TRACE_RAND=1 also prints the BIOS rand() state
 *                      (PS1: word at 0x80009010; seeded from VSync(1) at
 *                      race load, so poke it on the reference to compare).
 *   RR4_CARD_SLOT=list test hook: a comma list of slot:state@vsync (slot 1 or
 *                      2, state none, formatted or unformatted) that pulls
 *                      out, plugs in or unformats the memory card of that
 *                      slot at that VSync's blank (Psyz_CardSetSlotStateAtBlank; the card's
 *                      files stay in its directory), as tools/port/
 *                      ds_script.py's RR4_DS_CARD does on DuckStation.
 *   RR4_POKE=list      test hook to fast-forward game state: a comma list of
 *                      name[+offset][:size]=value@vsync (store) or
 *                      name[+offset][:size]+=value@vsync (add), applied once
 *                      at that VSync (between game frames). Names and
 *                      offsets are host symbols/layouts as in RR4_WATCH,
 *                      e.g. "PlayerCars+388+=170330@3400" adds a lap's worth
 *                      of distance to the first player car; the value may
 *                      also name a 32-bit global read when applied
 *                      ("PlayerCars+388+=TrackLength@...", or name+offset
 *                      as in "PlayerCars+388=PlayerCars+1204@..."). The name
 *                      "rand" sets the BIOS rand() state instead, e.g.
 *                      "rand=12345@m1/47:600" to align random sequences
 *                      with the reference. The vsync may
 *                      be a mode anchor mG/I:d as in RR4_PAD_SCRIPT (applied
 *                      once per entry into that mode).
 *   RR4_AUTODRIVE=1    test driver for whole races: while a race runs
 *                      (RaceState 2..3) pad 1 holds accelerate (cross) and
 *                      steers left/right towards the course centre line
 *                      from the player car's track heading and lateral
 *                      offset; with RR4_AUTODRIVE=2, in a Versus race with
 *                      a script that names pad 2, pad 2 drives the second
 *                      car the same way.
 *                      Combines with RR4_PAD_SCRIPT. With
 *                      RR4_AUTODRIVE_LOG=file it writes one line
 *                      "ModeFrame mask" per VSync it drives (pad 2's
 *                      "ModeFrame mask 2"), which
 *                      tools/port/duckstation.py replays on the reference
 *                      (same ModeFrame -> same buttons) for comparison;
 *                      RR4_AUTODRIVE=3 is the reference driver for lap
 *                      time comparisons: a DualShock (RR4_PAD_TYPE=
 *                      dualshock) on the left stick, aiming at the centre
 *                      line some nodes ahead, lifting and braking by the
 *                      course's curvature ahead; it decides once per
 *                      original tick, so it drives the same at both race
 *                      frame rates;
 *                      RR4_AUTODRIVE_REPLAY=file drives from such a log;
 *                      RR4_AUTODRIVE_HOLD=n only accelerates before
 *                      ModeFrame n (a fixed input up to the replay snapshot).
 *   RR4_AUDIO_CAPTURE=file  write the mixed audio output (44100 Hz 16-bit
 *                      stereo) as a WAV file, finished when exiting. With
 *                      PSYZ_AUDIO_CLOCK=video the samples follow the VSync
 *                      count instead of the wall clock.
 *   RR4_DRAW_DISTANCE=1 double the course view depth, as the Graphics setting
 *   RR4_RACE_FIELD_RATE=0|1 races at the original 25/30 fps or every field
 *                      (50/60 Hz), as the Graphics setting Race frame rate
 *   RR4_INTERNAL_RES=n render at n times the PlayStation resolution (1..8)
 *                      for this run, over the preferences, without the
 *                      render budget; with PSYZ_HEADLESS=gpu the captured
 *                      frames grow with it. "auto" follows the output
 *                      (PSYZ_HEADLESS_SIZE=WxH for the hidden renderer,
 *                      1280x720 by default) as the game's default does.
 *   RR4_RENDER_BUDGET=x the pixels drawn at most, as x times the output's
 *                      (the game uses 2; 0 removes the limit)
 *   RR4_GRAPHICS=l     graphics options for this run, as the Escape menu
 *                      sets them: a comma list of geometry (geometry
 *                      correction), nodither (dithering off), aa
 *                      (antialiasing), filter (texture filtering) and
 *                      wide (the
 *                      Widescreen 16:9 aspect ratio: square pixels, races
 *                      at 16:9). Headless runs turn the options not named
 *                      off; interactive runs keep them as the preferences
 *                      have them. With PSYZ_HEADLESS=gpu the captures show
 *                      them.
 * Also handled elsewhere: RR4_SETTINGS_SCRIPT (settings_overlay.h),
 * RR4_UNVERIFIED_RELEASE=1 (main.c: also run a disc of a release the game
 * has a profile for that is not verified yet, rr/release.h), and in every
 * build RR4_DISC, RR4_VIDEO, RR4_CONFIG_HOME and the PSYZ_* variables
 * (main.c). */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* RTLD_DEFAULT under -std=c11 */
#endif
/* windows.h first: PsyZ types.h defers to its byte typedef. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <psyz/audio.h>
#include <psyz/file.h>
#include <psyz/gpu.h>
#include <psyz/input.h>
#include <psyz/system.h>
#include <psyz/video.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "game/system/pad.h"
#include "rr/player_cars.h"
#include "game/data/menuvars.h"

#include <SDL3/SDL.h>

#include "diagnostics.h"
#include "rr/draw_distance.h"
#include "rr/field_rate.h"
#include "rr/track_sample_types.h"
#include "diagnostics_parse.h"
#include "wheel_ffb.h"

static void setup_card_steps(const char *list);

void Psyz_Srand(unsigned int seed);

/* VBlank field counter, read for RR4_TRACE. */

extern unsigned int FrameCounter;

static long frame_limit;
static long trace_every;
static int frame_log; /* PSYZ_FRAME_LOG is set */
static int trace_rand;

/* A whole number from the variable name, or fallback when unset or empty;
 * a malformed value is reported and gives fallback. */
static long env_long(const char *name, long fallback) {
    const char *text = getenv(name);
    long value;

    if (!text || !*text)
        return fallback;
    if (Rr4DiagParseLong(text, NULL, 10, &value))
        return value;
    fprintf(stderr, "%s: not a number: \"%s\"\n", name, text);
    return fallback;
}

/* Host paths are UTF-8 (SDL_getenv reads the UTF-16 environment on
 * Windows). */
static const char *path_env(const char *name) {
    const char *path = SDL_getenv(name);
    return path && *path ? path : NULL;
}

/* Address of a global for RR4_WATCH / RR4_POKE. The executable exports its
 * symbols on macOS; on Linux and Windows a build with RR4_EXPORT_SYMBOLS
 * (-rdynamic, --export-all-symbols, or MSVC's generated .def file) has
 * them. */
static void *find_symbol(const char *name) {
#ifdef _WIN32
    return (void *)(uintptr_t)GetProcAddress(GetModuleHandleW(NULL), name);
#else
    return dlsym(RTLD_DEFAULT, name);
#endif
}

/* ---- RR4_WATCH ---- */

#define WATCH_MAX 16
static struct {
    char name[64];
    const void *addr;
    int size;
} watches[WATCH_MAX];
static int watch_count;

static void setup_watches(const char *list) {
    static Rr4WatchSpec specs[64];
    int count = Rr4DiagParseWatch(list, specs, 64);

    for (int i = 0; i < count && watch_count < WATCH_MAX; i++) {
        const char *addr = find_symbol(specs[i].name);
        if (!addr) {
            fprintf(stderr, "RR4_WATCH: no symbol %s\n", specs[i].name);
            continue;
        }
        snprintf(watches[watch_count].name, sizeof(watches[0].name), "%s", specs[i].label);
        watches[watch_count].addr = addr + specs[i].offset;
        watches[watch_count].size = specs[i].size;
        watch_count++;
    }
}

static void print_watches(void) {
    for (int i = 0; i < watch_count; i++) {
        long v = 0;
        switch (watches[i].size) {
        case 1: v = *(const signed char *)watches[i].addr; break;
        case 2: v = *(const short *)watches[i].addr; break;
        default: v = *(const int *)watches[i].addr; break;
        }
        fprintf(stderr, " %s=%ld", watches[i].name, v);
    }
    if (trace_rand)
        fprintf(stderr, " rand=%08x", Psyz_RandState());
}

/* ---- mode anchors ---- */

/* Mode anchors for RR4_PAD_SCRIPT / RR4_POKE: "mG/I:d" counts VSyncs from
 * the latest entry into mode G/I; a plain number is an absolute VSync. */
static int anchor_mode = -1;
static long anchor_entry;

static void update_anchor(long vsync) {
    int mode = (ModeGroup << 8) | (ModeIndex & 0xFF);
    if (mode != anchor_mode) {
        anchor_mode = mode;
        anchor_entry = vsync;
    }
}

/* VSyncs on the anchor's clock, or -1 while outside the anchored mode. */
static long anchor_time(int mode, long vsync) {
    if (mode < 0)
        return vsync;
    return mode == anchor_mode ? vsync - anchor_entry : -1;
}

/* ---- RR4_POKE ---- */

#define POKE_MAX 32
static struct {
    void *addr;
    int size, add, mode;
    long value, vsync;
    const int *value_from; /* value read from this global when applied */
} pokes[POKE_MAX];
static int poke_count;

static void setup_pokes(const char *list) {
    static Rr4PokeSpec specs[POKE_MAX];
    int count = Rr4DiagParsePoke(list, specs, POKE_MAX);

    for (int i = 0; i < count; i++) {
        const Rr4PokeSpec *k = &specs[i];
        pokes[poke_count].value_from = NULL;
        if (k->from[0]) {
            const char *from = find_symbol(k->from);
            if (!from) {
                fprintf(stderr, "RR4_POKE: no symbol %s\n", k->from);
                continue;
            }
            pokes[poke_count].value_from = (const int *)(from + k->from_offset);
        }
        pokes[poke_count].value = k->value;
        pokes[poke_count].mode = k->mode;
        pokes[poke_count].vsync = k->vsync;
        pokes[poke_count].size = k->size;
        pokes[poke_count].add = k->add;
        if (!strcmp(k->name, "rand")) {
            /* The BIOS rand() state (PsyZ keeps it private): store only. */
            pokes[poke_count].addr = NULL;
            poke_count++;
            continue;
        }
        pokes[poke_count].addr = find_symbol(k->name);
        if (!pokes[poke_count].addr) {
            fprintf(stderr, "RR4_POKE: no symbol %s\n", k->name);
            continue;
        }
        pokes[poke_count].addr = (char *)pokes[poke_count].addr + k->offset;
        poke_count++;
    }
}

static void apply_pokes(long vsync) {
    for (int i = 0; i < poke_count; i++) {
        long v = pokes[i].value_from ? *pokes[i].value_from : pokes[i].value;
        if (anchor_time(pokes[i].mode, vsync) != pokes[i].vsync)
            continue;
        if (!pokes[i].addr) {
            Psyz_Srand((unsigned int)v);
            continue;
        }
        switch (pokes[i].size) {
        case 1:
            *(signed char *)pokes[i].addr = (signed char)(pokes[i].add ? *(signed char *)pokes[i].addr + v : v);
            break;
        case 2:
            *(short *)pokes[i].addr = (short)(pokes[i].add ? *(short *)pokes[i].addr + v : v);
            break;
        default:
            *(int *)pokes[i].addr = (int)(pokes[i].add ? *(int *)pokes[i].addr + v : v);
            break;
        }
    }
}

/* ---- RR4_FFB_LOG ---- */

/* One line per changed actuator byte of a port set to the Wheel type
 * (wheel_ffb.c): the stream changes at the race tick, the mode anchor
 * places the line in the game's flow, and the force / damper are what the
 * pipeline would drive (out, without a device). Works without a wheel. */
static FILE *ffb_log;
static unsigned char ffb_last[2];

static void log_ffb(long vsync) {
    static const char *const kCommands[] = {"stop", "right", "left", "hold"};

    if (!ffb_log)
        return;
    for (int port = 0; port < 2; port++) {
        Rr4WheelFfbState w;
        int command;
        if (!Rr4WheelFfbSnapshot(port, &w) || w.actuator == ffb_last[port])
            continue;
        ffb_last[port] = w.actuator;
        command = w.command >= 0 && w.command <= 3 ? w.command : 0;
        fprintf(ffb_log,
                "vsync %ld m%u/%d+%ld port %d act 0x%02x %s level %d%s force %.3f damper %.3f out %ld%s\n",
                vsync, (unsigned)(anchor_mode >> 8), anchor_mode & 0xFF,
                vsync - anchor_entry, port, w.actuator, kCommands[command], w.level,
                w.pulse == RR4_WHEEL_CMD_START  ? " start"
                : w.pulse == RR4_WHEEL_CMD_END ? " end"
                                               : "",
                w.force, w.damper, w.out_force, w.exclusive ? " exclusive" : "");
    }
}

/* ---- RR4_PAD_SCRIPT and RR4_AUTODRIVE ---- */

static Rr4PadStep pad_script[128];
static int pad_script_len;
static int pad_script_ports[2];

/* RR4_AUTODRIVE reads the first player's lateral position and heading. */
extern int RaceState;

static int autodrive;
static long autodrive_hold = -1; /* RR4_AUTODRIVE_HOLD, or -1 */
static FILE *autodrive_log;
static unsigned short *autodrive_replay; /* RR4_AUTODRIVE_REPLAY by ModeFrame */
static float *autodrive_replay_stick;    /* ... the left stick (S field, exact) */
static int autodrive_replay_state = -1;  /* -1 not read yet, 0 none, 1 loaded */

static void load_autodrive_replay(void) {
    const char *path = path_env("RR4_AUTODRIVE_REPLAY");
    FILE *in = path ? Psyz_FileOpen(path, "r") : NULL;
    int frame;
    unsigned m;

    autodrive_replay_state = 0;
    if (!in)
        return;
    autodrive_replay = calloc(65536, sizeof(*autodrive_replay));
    if (!autodrive_replay) {
        fprintf(stderr, "RR4_AUTODRIVE_REPLAY: out of memory, driving without %s\n", path);
        fclose(in);
        return;
    }
    autodrive_replay_stick = calloc(65536, sizeof(*autodrive_replay_stick));
    autodrive_replay_state = 1;
    {
        char line[128];
        while (fgets(line, sizeof(line), in)) {
            const char *stick = strstr(line, " S");
            if (sscanf(line, "%d %u", &frame, &m) != 2 || frame < 0 || frame >= 65536)
                continue;
            if (strstr(line, " 2") && !stick)
                continue; /* pad 2's lines */
            autodrive_replay[frame] = (unsigned short)m;
            if (stick && autodrive_replay_stick)
                autodrive_replay_stick[frame] = strtof(stick + 2, NULL);
        }
    }
    fclose(in);
}

static unsigned short autodrive_decide(int port);
/* RR4_AUTODRIVE=3: the reference driver's stick (-1..1), per port. */
static float autodrive_stick[2];

extern short ReverseCourse;
static int wrap12(int a) { return ((a + 0x800) & 0xFFF) - 0x800; }

/* RR4_AUTODRIVE=3: steer the left stick at the centre line's heading a
 * speed-dependent number of nodes ahead (with the lateral offset pulled
 * in), and lift / brake when the speed is over a limit set by the turn
 * ahead. Forward courses. */
static unsigned short autodrive_reference(int port) {
    const RaceVehicle *car = &PlayerCars[port];
    int node = car->trackNodeF0, n = TrackNodeCount > 0 ? TrackNodeCount : 1;
    int speed = car->input;
    int ahead = 2 + speed / 300, reach = 6 + speed / 120;
    /* a forward course runs down the node list (ConstrainCarToTrack's
     * distance), a reverse one up it */
    int dir = ReverseCourse ? 1 : -1;
    int aim = TrackNodes[((node + dir * ahead) % n + n) % n].road.heading;
    int turn = 0, error, limit;
    unsigned short mask;
    for (int k = 1; k <= reach; k++) {
        int d = wrap12(TrackNodes[((node + dir * k) % n + n) % n].road.heading -
                       TrackNodes[((node + dir * (k - 1)) % n + n) % n].road.heading);
        turn += d < 0 ? -d : d;
    }
    {
        int lateral = car->lateralOffset172 / 3;
        if (lateral > 300) lateral = 300;
        if (lateral < -300) lateral = -300;
        /* the yaw runs mirrored to the track heading (0x800 - yaw) */
        error = wrap12(0x800 - aim - lateral - (short)car->rot54);
    }
    autodrive_stick[port & 1] = error / 220.0f;
    if (autodrive_stick[port & 1] > 1.0f) autodrive_stick[port & 1] = 1.0f;
    if (autodrive_stick[port & 1] < -1.0f) autodrive_stick[port & 1] = -1.0f;
    limit = 1400 - turn * 3 / 4;
    if (limit < 420)
        limit = 420;
    mask = 0x0040; /* cross: accelerate */
    if (speed > limit + 30)
        mask = 0;
    if (speed > limit + 160)
        mask = 0x0080; /* square: brake */
    if (autodrive_log && port == 0)
        fprintf(autodrive_log, "%d %u S%a\n", ModeFrame, mask, (double)autodrive_stick[0]);
    return mask;
}

static unsigned short autodrive_mask(int port) {

    if (!autodrive || RaceState < 2 || RaceState > 3)
        return 0;
    /* RR4_AUTODRIVE=2: pad 2 drives the second player's car in a Versus
     * race too, when the script names pad 2 (its log lines carry a third
     * field). */
    if (port != 0 && (autodrive < 2 || ModeGroup != 1 || ModeIndex != 38 || !pad_script_ports[1]))
        return 0;
    /* Only in the race update modes (RaceState is stale in menus after a
     * replay): VS 1/38, GP 1/47, TA 1/53, link 1/26, Extra trial 1/82. */
    if (ModeGroup != 1 || (ModeIndex != 26 && ModeIndex != 38 && ModeIndex != 47 &&
                           ModeIndex != 53 && ModeIndex != 82))
        return 0;
    /* At field rate the driver decides once per original tick, as at the
     * original rate (rr/field_rate.h): on the field that completes tick m
     * (the state a whole tick on, as the original decides after a tick),
     * shown to the pad from tick m + 1's first field, so the input
     * reaches tick m + 2 as at the original rate. A RR4_AUTODRIVE_REPLAY
     * log the same way. */
    {
        static unsigned short held[2], pending[2];
        static float pendingStick;
        unsigned short mask;
        const float shown = autodrive_stick[0]; /* the stick the pad shows now */
        float stick = shown;
        static int decided[2] = {-1, -1};
        if (!RaceFieldRateLive && (autodrive == 3 || autodrive_replay_state > 0)) {
            /* the original rate: once per tick too (a tick may span two
             * VSyncs), so a log replays the inputs it recorded */
            if (ModeFrame == decided[port & 1])
                return held[port & 1];
            decided[port & 1] = ModeFrame;
        }
        if (RaceFieldRateLive && RaceSlowTick()) {
            held[port & 1] = pending[port & 1];
            if (port == 0)
                autodrive_stick[0] = pendingStick;
            return held[port & 1];
        }
        if (autodrive_replay_state < 0)
            load_autodrive_replay();
        if (autodrive_replay_state > 0) {
            mask = port == 0 && ModeFrame >= 0 && ModeFrame < 65536 ? autodrive_replay[ModeFrame] : 0;
            if (port == 0 && autodrive_replay_stick && ModeFrame >= 0 && ModeFrame < 65536)
                stick = autodrive_replay_stick[ModeFrame];
        } else {
            mask = autodrive == 3 ? autodrive_reference(port) : autodrive_decide(port);
            if (port == 0)
                stick = autodrive_stick[0];
        }
        if (!RaceFieldRateLive) {
            held[port & 1] = mask;
            if (port == 0)
                autodrive_stick[0] = stick;
            return mask;
        }
        /* the tick's end: kept for the next tick's first field */
        pending[port & 1] = mask;
        if (port == 0) {
            pendingStick = stick;
            autodrive_stick[0] = shown; /* until the next tick's first field */
        }
        return held[port & 1];
    }
}

static unsigned short autodrive_decide(int port) {
    short lateral, track, heading;
    int error;
    unsigned short mask;

    lateral = PlayerCars[port].lateralOffset172;
    track = (short)PlayerCars[port].trackAngle1EC;
    heading = (short)PlayerCars[port].rot54;
    error = lateral / 2;
    if (error > 400)
        error = 400;
    if (error < -400)
        error = -400;
    /* The track heading runs mirrored to the car's yaw (0x800 - yaw). */
    error = ((0x800 - track - error - heading + 0x800) & 0xFFF) - 0x800;
    mask = error > 300 || error < -300 ? 0 : 0x0040; /* cross: accelerate */
    if (error > 24)
        mask |= 0x2000; /* right */
    else if (error < -24)
        mask |= 0x8000; /* left */
    if (autodrive_hold >= 0 && ModeFrame < autodrive_hold)
        mask = 0x0040; /* straight on until that ModeFrame */
    if (autodrive_log) {
        if (port == 0)
            fprintf(autodrive_log, "%d %u\n", ModeFrame, mask);
        else
            fprintf(autodrive_log, "%d %u 2\n", ModeFrame, mask);
    }
    return mask;
}

/* A stick position -1..1 as the host's SDL axis reaches the frame. */
static unsigned char pad_stick_byte(float v) {
    int axis = (int)(v * 32767.0f);
    int u;
    if (axis < -32768)
        axis = -32768;
    if (axis > 32767)
        axis = 32767;
    u = (axis + 32768) >> 8;
    return (unsigned char)(u > 0xFF ? 0xFF : u);
}

static void apply_pad_port(int port, long vsync) {
    unsigned short mask = autodrive_mask(port);
    float axes[RR4_PAD_AXES] = {0};
    int moved = 0;
    if (autodrive == 3 && port == 0 && RaceState >= 2 && RaceState <= 3) {
        axes[RR4_PAD_AXIS_LX] = autodrive_stick[0];
        moved = 1;
    }
    for (int i = 0; i < pad_script_len; i++) {
        long t = anchor_time(pad_script[i].mode, vsync) - pad_script[i].first;
        if (pad_script[i].port != port || t < 0)
            continue;
        if (pad_script[i].period > 0)
            t %= pad_script[i].period;
        if (t < pad_script[i].count) {
            mask |= pad_script[i].mask;
            if (pad_script[i].axis != RR4_PAD_AXIS_NONE) {
                axes[pad_script[i].axis] = pad_script[i].value;
                moved = 1;
            }
        }
    }
    /* Any script keeps pad 1 connected; pad 2 only when a step names it. */
    int scripted = port == 0 ? pad_script_len > 0 : pad_script_ports[1];
    if (!mask && !moved) {
        char host[PSYZ_PAD_BUF_LEN];
        Psyz_PadsGet(port, host, sizeof(host)); /* the input sampled at this blank */
        if (!scripted || host[0] == 0)
            return;
    }
    /* A scripted run always has a controller of the port's type (RR4_PAD_TYPE,
     * a digital pad by default) in each scripted port: between presses an
     * idle controller stays connected, as on the console, instead of the
     * host's disconnected port (the game re-detects the controller type
     * after every reconnect and ignores input meanwhile). The frame also
     * goes to PsyZ so that libpad (PadGetState) sees the same controller
     * until the next VSync. */
    {
        char frame[PSYZ_PAD_BUF_LEN];
        PsyzPadInput in = {0};
        PsyzControllerKind kind = Psyz_PadsSetKind(port, 0, PSYZ_CTRL_QUERY_KIND);
        if (kind == PSYZ_CTRL_DISCONNECTED)
            kind = PSYZ_CTRL_DIGITAL_PAD;
        in.buttons = mask;
        in.left_x = pad_stick_byte(axes[RR4_PAD_AXIS_LX]);
        in.left_y = pad_stick_byte(axes[RR4_PAD_AXIS_LY]);
        in.right_x = pad_stick_byte(axes[RR4_PAD_AXIS_RX]);
        in.right_y = pad_stick_byte(axes[RR4_PAD_AXIS_RY]);
        in.steering = axes[RR4_PAD_AXIS_STEER];
        in.pedal[0] = axes[RR4_PAD_AXIS_I];
        in.pedal[1] = axes[RR4_PAD_AXIS_II];
        in.pedal[2] = axes[RR4_PAD_AXIS_L];
        if (Psyz_PadsBuildFrame(port, kind, &in, frame) != 0)
            return;
        Psyz_PadsSet(port, frame, sizeof(frame));
    }
}

/* PsyZ's input hook at each blank, before the controllers answer: a step's
 * vsync names the field whose receive buffer first shows the press with one
 * pad, as libpad stores the bytes when it next starts a transfer (port 1's
 * a field earlier when port 2 has a pad, PsyzPadsInputCb), so the
 * controller sends the next field's buttons at this blank. The vsync
 * counter of this blank is the next one Rr4DiagnosticsVSync sees. */
static long diag_vsync;

static void pads_input(void) {
    long vsync = diag_vsync + 1;
    update_anchor(vsync);
    apply_pad_port(0, vsync + 1);
    apply_pad_port(1, vsync + 1);
}

/* ---- captures ---- */

static void write_ppm(const char *path, unsigned char *rgb, int w, int h) {
    FILE *f;

    if (!rgb || w <= 0 || h <= 0)
        return;
    f = Psyz_FileOpen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        fwrite(rgb, 3, (size_t)w * (size_t)h, f);
        fclose(f);
    }
    free(rgb);
}

/* RR4_AUDIO_CAPTURE: the PCM data follows a 44-byte WAV header that
 * finish_audio_capture fills in once the length is known. */
static FILE *audio_capture;
static unsigned long audio_capture_frames;

static void capture_audio(const short *samples, int frames, void *userdata) {
    (void)userdata;
    if (audio_capture && frames > 0) {
        fwrite(samples, 4, (size_t)frames, audio_capture);
        audio_capture_frames += (unsigned long)frames;
    }
}

static void put_le(unsigned char *p, unsigned long v, int n) {
    for (int i = 0; i < n; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static void start_audio_capture(const char *path) {
    unsigned char header[44] = {0};

    audio_capture = Psyz_FileOpen(path, "wb");
    if (!audio_capture) {
        fprintf(stderr, "ridge-racer-type-4-pc: cannot write %s\n", path);
        return;
    }
    fwrite(header, 1, sizeof(header), audio_capture);
    Psyz_AudioSetCaptureCallback(capture_audio, NULL);
}

static void finish_audio_capture(void) {
    unsigned char h[44];
    unsigned long bytes;

    if (!audio_capture)
        return;
    Psyz_AudioSetCaptureCallback(NULL, NULL);
    bytes = audio_capture_frames * 4;
    memcpy(h, "RIFF", 4);
    put_le(h + 4, 36 + bytes, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4);
    put_le(h + 20, 1, 2);         /* PCM */
    put_le(h + 22, 2, 2);         /* stereo */
    put_le(h + 24, 44100, 4);
    put_le(h + 28, 44100 * 4, 4); /* bytes per second */
    put_le(h + 32, 4, 2);         /* bytes per frame */
    put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4);
    put_le(h + 40, bytes, 4);
    fseek(audio_capture, 0, SEEK_SET);
    fwrite(h, 1, sizeof(h), audio_capture);
    fclose(audio_capture);
    audio_capture = NULL;
}

/* The captures taken when the run ends. */
static void finish(void) {
    const char *path;
    unsigned char *rgb;
    int w, h;

    finish_audio_capture();

    /* the frame first, then its size: argument evaluation order is
     * unspecified (GCC on x86-64 reads w and h before the call) */
    path = path_env("RR4_CAPTURE");
    if (path) {
        rgb = Psyz_VideoAllocRenderedFrame(&w, &h);
        write_ppm(path, rgb, w, h);
    }
    path = path_env("RR4_VRAM");
    if (path) {
        rgb = Psyz_VideoAllocVramDump(&w, &h);
        write_ppm(path, rgb, w, h);
    }
}

/* RR4_CAPTURE_AT entries: VSyncs first..last, every step-th. */
static Rr4VsyncRange capture_at[64];
static int capture_at_len;
static int capture_display;
static const char *capture_base;

static void capture_at_vsync(long vsync) {
    for (int i = 0; i < capture_at_len; i++) {
        if (vsync >= capture_at[i].first && vsync <= capture_at[i].last &&
            (vsync - capture_at[i].first) % capture_at[i].step == 0) {
            char path[512];
            int w, h;
            snprintf(path, sizeof(path), "%s.%ld.ppm", capture_base, vsync);
            unsigned char *rgb = Psyz_VideoAllocRenderedFrame(&w, &h);
            write_ppm(path, rgb, w, h);
            if (capture_display) {
                snprintf(path, sizeof(path), "%s.%ld.display.ppm", capture_base, vsync);
                rgb = Psyz_VideoAllocHiddenDisplay(&w, &h);
                if (rgb)
                    write_ppm(path, rgb, w, h);
            }
        }
    }
}

static Rr4VsyncRange gpu_dump_at[64];
static int gpu_dump_at_len;
static long gpu_dump_open = -1;
static long gpu_dump_len = 1;
static const char *gpu_dump_base;

static void gpu_dump_vsync(long vsync) {
    char path[512];

    if (gpu_dump_open >= 0 && vsync - gpu_dump_open >= gpu_dump_len) {
        snprintf(path, sizeof(path), "%s.%ld.vram", gpu_dump_base, gpu_dump_open);
        Psyz_GpuDumpEnd(path);
        gpu_dump_open = -1;
    }
    for (int i = 0; i < gpu_dump_at_len; i++) {
        if (gpu_dump_at[i].first == vsync && gpu_dump_open < 0) {
            snprintf(path, sizeof(path), "%s.%ld.psxgpu", gpu_dump_base, vsync);
            if (Psyz_GpuDumpBegin(path) == 0)
                gpu_dump_open = vsync;
        }
    }
}

/* ---- run-wide overrides ---- */

static void apply_graphics(Rr4Prefs *prefs, const char *list, int interactive) {
    unsigned bits = Rr4DiagParseGraphics(list);

    if (interactive) {
        /* Named options on; the others as the preferences have them. */
        prefs->geometry_correction |= (bits & RR4_GRAPHICS_GEOMETRY) != 0;
        prefs->disable_dithering |= (bits & RR4_GRAPHICS_NODITHER) != 0;
        prefs->antialiasing |= (bits & RR4_GRAPHICS_AA) != 0;
        prefs->texture_filtering |= (bits & RR4_GRAPHICS_FILTER) != 0;
        if (bits & RR4_GRAPHICS_WIDE)
            prefs->aspect_ratio = RR4_ASPECT_WIDESCREEN;
    } else {
        prefs->geometry_correction = (bits & RR4_GRAPHICS_GEOMETRY) != 0;
        prefs->disable_dithering = (bits & RR4_GRAPHICS_NODITHER) != 0;
        prefs->antialiasing = (bits & RR4_GRAPHICS_AA) != 0;
        prefs->texture_filtering = (bits & RR4_GRAPHICS_FILTER) != 0;
        prefs->aspect_ratio = bits & RR4_GRAPHICS_WIDE ? RR4_ASPECT_WIDESCREEN : RR4_ASPECT_CLASSIC;
    }
    Psyz_VideoSetGeometryCorrection(prefs->geometry_correction);
    Psyz_VideoSetDitheringMode(prefs->disable_dithering ? PSYZ_DITHER_OFF : PSYZ_DITHER_AUTO);
    Psyz_VideoSetAntialiasing(prefs->antialiasing);
    Psyz_VideoSetModelFiltering(prefs->texture_filtering);
    Psyz_VideoSetAspectMode(prefs->aspect_ratio == RR4_ASPECT_WIDESCREEN ? PSYZ_ASPECT_SQUARE
                                                                          : PSYZ_ASPECT_DISPLAY);
    Rr4ApplyWidescreen(prefs->aspect_ratio == RR4_ASPECT_WIDESCREEN);
}

void Rr4DiagnosticsInit(Rr4Prefs *prefs, int interactive) {
    const char *text;

    text = getenv("RR4_RASTERIZER");
    if (text && !strcmp(text, "gpu"))
        Psyz_VideoSetNativeRasterizer(0);
    {
        /* The settings menu applies the preferences again (headless with
         * RR4_SETTINGS_SCRIPT too): keep this scale there. An explicit
         * scale is drawn as asked (no render budget); "auto" follows the
         * output with the game's budget. RR4_RENDER_BUDGET=x sets it. */
        const char *res = getenv("RR4_INTERNAL_RES");
        const char *budget = getenv("RR4_RENDER_BUDGET");
        long scale = 0;
        if (res && !strcmp(res, "auto")) {
            if (Psyz_VideoSetInternalResolution(PSYZ_INTERNAL_RES_AUTO) == 0)
                prefs->scale = 0;
        } else {
            scale = env_long("RR4_INTERNAL_RES", 0);
            if (scale > 0) {
                Rr4RenderBudget = 0.0f;
                if (Psyz_VideoSetInternalResolution((unsigned)scale) == 0)
                    prefs->scale = (unsigned)scale;
            }
        }
        if (budget && *budget)
            Rr4RenderBudget = strtof(budget, NULL);
        Psyz_VideoSetRenderBudget(scale > 0 && !(budget && *budget) ? 0.0f : Rr4RenderBudget);
    }
    text = getenv("RR4_GRAPHICS");
    if (text && *text)
        apply_graphics(prefs, text, interactive);
    prefs->extended_draw_distance = env_long("RR4_DRAW_DISTANCE", prefs->extended_draw_distance) != 0;
    ExtendedDrawDistance = prefs->extended_draw_distance;
    prefs->depth_buffer = env_long("RR4_DEPTH_BUFFER", prefs->depth_buffer) != 0;
    Rr4ApplyDepthBuffer(prefs->depth_buffer);
    prefs->race_field_rate = env_long("RR4_RACE_FIELD_RATE", prefs->race_field_rate) != 0;
    RaceFieldRate = prefs->race_field_rate;
    frame_limit = env_long("RR4_FRAME_LIMIT", 0);
    trace_every = env_long("RR4_TRACE", 0);
    frame_log = SDL_getenv("PSYZ_FRAME_LOG") != NULL;
    trace_rand = getenv("RR4_TRACE_RAND") != NULL;
    setup_watches(getenv("RR4_WATCH"));
    pad_script_len = Rr4DiagParsePadScript(getenv("RR4_PAD_SCRIPT"), pad_script,
                                           (int)(sizeof(pad_script) / sizeof(pad_script[0])), pad_script_ports);
    {
        int types[2];
        int ports = Rr4DiagParsePadTypes(getenv("RR4_PAD_TYPE"), types);
        for (int port = 0; port < ports; port++) {
            prefs->pad_type[port] = types[port];
            Psyz_PadsSetKind(port, 0, Rr4PadTypeKind(types[port]));
        }
        if (ports > 0)
            Rr4WheelFfbApply(prefs); /* the wheel port learns its type */
    }
    if (path_env("RR4_FFB_LOG")) {
        ffb_log = Psyz_FileOpen(path_env("RR4_FFB_LOG"), "w");
        if (!ffb_log)
            fprintf(stderr, "RR4_FFB_LOG: cannot write %s\n", path_env("RR4_FFB_LOG"));
        memset(ffb_last, 0xFF, sizeof(ffb_last));
    }
    if (pad_script_len > 0 || env_long("RR4_AUTODRIVE", 0) != 0)
        Psyz_SetPadsInputCb(pads_input);
    setup_pokes(getenv("RR4_POKE"));
    setup_card_steps(getenv("RR4_CARD_SLOT"));
    if (path_env("RR4_AUDIO_CAPTURE"))
        start_audio_capture(path_env("RR4_AUDIO_CAPTURE"));
    autodrive = (int)env_long("RR4_AUTODRIVE", 0);
    autodrive_hold = env_long("RR4_AUTODRIVE_HOLD", -1);
    if (autodrive && path_env("RR4_AUTODRIVE_LOG"))
        autodrive_log = Psyz_FileOpen(path_env("RR4_AUTODRIVE_LOG"), "w");
    gpu_dump_at_len = Rr4DiagParseRanges(getenv("RR4_GPU_DUMP_AT"), 0, gpu_dump_at, 64, "RR4_GPU_DUMP_AT");
    gpu_dump_len = env_long("RR4_GPU_DUMP_LEN", 1);
    gpu_dump_base = path_env("RR4_GPU_DUMP") ? path_env("RR4_GPU_DUMP") : "gpudump";
    capture_at_len = Rr4DiagParseRanges(getenv("RR4_CAPTURE_AT"), 1, capture_at, 64, "RR4_CAPTURE_AT");
    capture_base = path_env("RR4_CAPTURE") ? path_env("RR4_CAPTURE") : "capture";
    capture_display = getenv("RR4_CAPTURE_DISPLAY") && *getenv("RR4_CAPTURE_DISPLAY") == '1';
}

/* RR4_CARD_SLOT steps. */
enum { CARD_STEP_MAX = 16 };
static struct {
    int port, state;
    long vsync;
} card_steps[CARD_STEP_MAX];
static int card_step_count;

static void setup_card_steps(const char *list) {
    while (list && *list && card_step_count < CARD_STEP_MAX) {
        int slot = 0;
        char state[16] = {0};
        long vsync = 0;
        if (sscanf(list, "%d:%15[a-z]@%ld", &slot, state, &vsync) == 3 && (slot == 1 || slot == 2)) {
            int st = !strcmp(state, "none")          ? PSYZ_CARD_NONE
                     : !strcmp(state, "unformatted") ? PSYZ_CARD_UNFORMATTED
                     : !strcmp(state, "formatted")   ? PSYZ_CARD_FORMATTED
                                                     : -1;
            if (st >= 0) {
                card_steps[card_step_count].port = slot - 1;
                card_steps[card_step_count].state = st;
                card_steps[card_step_count].vsync = vsync;
                card_step_count++;
            } else {
                fprintf(stderr, "ridge-racer-type-4-pc: RR4_CARD_SLOT: unknown state %s\n", state);
            }
        } else {
            fprintf(stderr, "ridge-racer-type-4-pc: RR4_CARD_SLOT: cannot parse %s\n", list);
        }
        list = strchr(list, ',');
        if (list)
            list++;
    }
}

/* A step at vsync v takes effect at that field's blank, before the card
 * driver's work there, as DuckStation's card verb between fields: it is
 * queued after the field before (or applied at once before the first). */
static void apply_card_steps(long vsync) {
    for (int i = 0; i < card_step_count; i++) {
        if (card_steps[i].vsync == vsync + 1)
            Psyz_CardSetSlotStateAtBlank(card_steps[i].port, card_steps[i].state);
        else if (card_steps[i].vsync <= vsync && vsync == 1)
            Psyz_CardSetSlotState(card_steps[i].port, card_steps[i].state);
    }
}

int Rr4DiagnosticsVSync(long vsync, int quitting) {
    capture_at_vsync(vsync);
    gpu_dump_vsync(vsync);
    diag_vsync = vsync;
    update_anchor(vsync);
    apply_pokes(vsync);
    apply_card_steps(vsync);
    log_ffb(vsync);
    if (trace_every > 0 && vsync % trace_every == 0) {
        fprintf(stderr, "vsync %ld frame %u mode %u/%d sub %u", vsync,
                FrameCounter, ModeGroup, ModeIndex, SubmodeState);
        print_watches();
        /* host time on the clock of PSYZ_FRAME_LOG's present_ms */
        if (frame_log)
            fprintf(stderr, " t %.3f",
                    (double)SDL_GetPerformanceCounter() * 1000.0 /
                        (double)SDL_GetPerformanceFrequency());
        fputc('\n', stderr);
    }
    if ((frame_limit > 0 && vsync >= frame_limit) || quitting) {
        finish();
        return 1;
    }
    return 0;
}
