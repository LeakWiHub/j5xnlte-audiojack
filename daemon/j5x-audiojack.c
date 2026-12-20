/* SPDX-License-Identifier: Apache-2.0
 * j5x-audiojack: follows the headset jack input device and switches the msm8916 codec between the speaker path and the
 * headphone path. Android only selects the device; the AIDL example audio HAL writes PCM and never touches the mixer.
 * Control names and values are the ones seen with tinymix on the j5xnlte (see README). Raw ALSA control ioctls, no tinymix. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include <sound/asound.h>

#define TAG "j5x-audiojack"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)

#define CTL "/dev/snd/controlC0"

/* ------------------------------------------------------------------ mixer */
static int mix_fd = -1;
static struct snd_ctl_elem_id *ids;
static unsigned nids;

static int mixer_open(void)
{
    struct snd_ctl_elem_list l;
    if (mix_fd >= 0) return 0;
    mix_fd = open(CTL, O_RDWR | O_CLOEXEC);
    if (mix_fd < 0) return -1;
    memset(&l, 0, sizeof(l));
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) < 0 || l.count == 0) goto fail;
    ids = calloc(l.count, sizeof(*ids));
    if (!ids) goto fail;
    l.space = l.count;
    l.pids = ids;
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) < 0) goto fail;
    nids = l.used < l.count ? l.used : l.count;
    return 0;
fail:
    free(ids); ids = NULL; nids = 0;
    close(mix_fd); mix_fd = -1;
    return -1;
}

static unsigned find_id(const char *name)
{
    unsigned i;
    for (i = 0; i < nids; i++)
        if (strncmp((const char *)ids[i].name, name, sizeof(ids[i].name)) == 0) return ids[i].numid;
    return 0;
}

static int mix_set(const char *name, const char *val)
{
    unsigned id = find_id(name), c;
    struct snd_ctl_elem_info info;
    struct snd_ctl_elem_value v;
    if (!id) { LOGW("MISSING control: %s", name); return -1; }
    memset(&info, 0, sizeof(info));
    info.id.numid = id;
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) { LOGW("INFO %s: %s", name, strerror(errno)); return -1; }
    memset(&v, 0, sizeof(v));
    v.id.numid = id;
    switch (info.type) {
    case SNDRV_CTL_ELEM_TYPE_BOOLEAN:
    case SNDRV_CTL_ELEM_TYPE_INTEGER: {
        long x = strtol(val, NULL, 0);
        for (c = 0; c < info.count && c < 128; c++) v.value.integer.value[c] = x;
        break;
    }
    case SNDRV_CTL_ELEM_TYPE_ENUMERATED: {
        int item = -1;
        unsigned i;
        for (i = 0; i < info.value.enumerated.items; i++) {
            struct snd_ctl_elem_info t;
            memset(&t, 0, sizeof(t));
            t.id.numid = id;
            t.value.enumerated.item = i;
            if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_INFO, &t) < 0) continue;
            if (strcmp(val, t.value.enumerated.name) == 0) { item = (int)i; break; }
        }
        if (item < 0) { LOGW("FAILED: %s has no item '%s'", name, val); return -1; }
        for (c = 0; c < info.count && c < 128; c++) v.value.enumerated.item[c] = item;
        break;
    }
    default: LOGW("FAILED: %s: unsupported control type %d", name, (int)info.type); return -1;
    }
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) < 0) { LOGW("FAILED: %s = %s: %s", name, val, strerror(errno)); return -1; }
    return 0;
}

/* returns 1 when the control currently has this value, 0 when it differs, -1 when missing/unreadable */
static int mix_is(const char *name, const char *val)
{
    unsigned id = find_id(name);
    struct snd_ctl_elem_info info;
    struct snd_ctl_elem_value v;
    if (!id) return -1;
    memset(&info, 0, sizeof(info));
    info.id.numid = id;
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) return -1;
    memset(&v, 0, sizeof(v));
    v.id.numid = id;
    if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) < 0) return -1;
    switch (info.type) {
    case SNDRV_CTL_ELEM_TYPE_BOOLEAN:
    case SNDRV_CTL_ELEM_TYPE_INTEGER:
        return v.value.integer.value[0] == strtol(val, NULL, 0);
    case SNDRV_CTL_ELEM_TYPE_ENUMERATED: {
        struct snd_ctl_elem_info t;
        memset(&t, 0, sizeof(t));
        t.id.numid = id;
        t.value.enumerated.item = v.value.enumerated.item[0];
        if (ioctl(mix_fd, SNDRV_CTL_IOCTL_ELEM_INFO, &t) < 0) return -1;
        return strcmp(val, t.value.enumerated.name) == 0;
    }
    default: return -1;
    }
}

/* ------------------------------------------------------------------ routes */
struct kv { const char *name, *val; };

/* Speaker: what j5x-audio-routing.sh leaves behind (RX1+RX2 summed into RX3), amp first, then drop the headphone path. */
static const struct kv R_SPK[] = {
    {"SPK DAC Switch", "1"}, {"HPHL", "ZERO"}, {"HPHR", "ZERO"}, {"RDAC2 MUX", "RX1"}, {"RX2 MIX1 INP1", "ZERO"},
    {"EAR_S", "ZERO"},   /* the modem HAL turns the earpiece on for a call and does not turn it off again */
};
/* Headphones: RX1 -> HPHL, RX2 -> RDAC2 -> HPHR, speaker amp off. Verified by ear on the device with these exact tinymix
 * writes (user report); the daemon itself is not verified yet. */
static const struct kv R_HP[] = {
    {"RX2 MIX1 INP1", "RX2"}, {"RDAC2 MUX", "RX2"}, {"HPHL", "Switch"}, {"HPHR", "Switch"}, {"SPK DAC Switch", "0"},
    {"EAR_S", "ZERO"},
};
#define NR_SPK ((int)(sizeof(R_SPK) / sizeof(R_SPK[0])))
#define NR_HP  ((int)(sizeof(R_HP) / sizeof(R_HP[0])))

static int route_apply(const struct kv *t, int n)
{
    int i, e = 0;
    for (i = 0; i < n; i++) e |= mix_set(t[i].name, t[i].val);
    return e;
}

/* only the controls that decide where the sound comes out; the rest is not worth fighting over */
static int route_ok(int headphones)
{
    const struct kv *t = headphones ? R_HP : R_SPK;
    int i, key[4];
    key[0] = headphones ? 4 : 0;   /* SPK DAC Switch */
    key[1] = headphones ? 2 : 1;   /* HPHL */
    key[2] = headphones ? 3 : 2;   /* HPHR */
    key[3] = 5;                    /* EAR_S (last entry of both tables) */
    for (i = 0; i < 4; i++)
        if (mix_is(t[key[i]].name, t[key[i]].val) == 0) return 0;
    return 1;
}

static int cur = -1;
static int target = -1;   /* what we want; applied when no call is running */
static void apply(int headphones)
{
    int rc;
    if (mixer_open() != 0) { LOGW("mixer not available yet"); return; }
    rc = headphones ? route_apply(R_HP, NR_HP) : route_apply(R_SPK, NR_SPK);
    LOGI("jack %s -> %s path, rc=%d", headphones ? "in" : "out", headphones ? "headphone" : "speaker", rc);
    cur = headphones;
}

/* ------------------------------------------------------------------ selected output
 * The AIDL example HAL logs the device every output stream is connected to:
 *   AHAL_Module: updateStreamsConnectedState: The stream on port config id 7 has been connected to: [AudioDevice{type: ... OUT_SPEAKER ...
 * Android can send media to the speaker while a headphone jack is plugged (output switcher), so the jack alone is not enough.
 * Only lines logged by the audio HAL process itself count (other apps may log the same tag). */
static int parse_stream_dev(const char *line)
{
    if (!strstr(line, "has been connected to:")) return -1;
    if (strstr(line, "OUT_SPEAKER")) return 0;
    if (strstr(line, "OUT_HEADPHONE") || strstr(line, "OUT_HEADSET")) return 1;
    return -1;
}

static int line_pid(const char *line)   /* logcat -v brief: "D/AHAL_Module(  589): text" */
{
    const char *p = strchr(line, '(');
    return p ? atoi(p + 1) : -1;
}

static int hal_pid(void)
{
    char v[PROP_VALUE_MAX];
    v[0] = 0;
    __system_property_get("init.svc_debug_pid.vendor.audio-hal-aidl", v);
    return v[0] ? atoi(v) : -1;
}

/* The live `logcat` pipe is not used: measured on the device, the reader acted on every HAL line only when the next one
 * arrived (one event late), so the codec path always followed the previous choice. Instead, while a jack is plugged in, the
 * newest "connected to" line is asked for with a non-blocking dump (`logcat -d`), and a line counts only when its timestamp
 * is new. `since` limits the dump to what is newer than the last line seen, so it stays cheap. */
#define LC_CMD_ALL   "exec /system/bin/logcat -d -e 'has been connected to' -v time AHAL_Module:D '*:S' 2>/dev/null"
#define TS_LEN       18   /* "12-20 08:49:23.298" */

static char since[TS_LEN + 1];
static char seen_ts[TS_LEN + 1];

static void since_now(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(since, sizeof(since), "%02d-%02d %02d:%02d:%02d.000", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

/* newest line of the audio HAL process; returns 1 and fills ts/dev, 0 when there is none */
static int stream_poll(char *ts, int *dev)
{
    char cmd[256], line[1024];
    int found = 0, hp = hal_pid();
    FILE *p;
    if (since[0])
        snprintf(cmd, sizeof(cmd), "exec /system/bin/logcat -d -t '%s' -e 'has been connected to' -v time AHAL_Module:D '*:S' 2>/dev/null", since);
    else
        snprintf(cmd, sizeof(cmd), "%s", LC_CMD_ALL);
    p = popen(cmd, "r");
    if (!p) return 0;
    while (fgets(line, sizeof(line), p)) {
        int d = parse_stream_dev(line);
        if (d < 0 || strlen(line) <= TS_LEN || line_pid(line) != hp) continue;
        memcpy(ts, line, TS_LEN);
        ts[TS_LEN] = 0;
        *dev = d;
        found = 1;
    }
    pclose(p);
    if (!found && !since[0]) since_now();   /* nothing yet: later polls only look at new lines */
    return found;
}

/* ------------------------------------------------------------------ restart watchdog
 * Measured on the device (strace of the audio HAL): after a seek the HAL stops writing for ~0.3 s, the PCM underruns
 * (WRITEI_FRAMES = -EPIPE), the HAL calls SNDRV_PCM_IOCTL_PREPARE and keeps writing, the PCM stays open. Sometimes the sound is
 * hoarse from then on, until the PCM is closed (pause, standby). Toggling "PRI_MI2S_RX Audio Mixer MultiMedia1" 0 -> 1 while it
 * was hoarse made it clean again (user test; the RX2 MIX1 toggle did not). This is a workaround, not a fix of the cause.
 * A restart is seen as: same owner pid, PCM never reported closed, but trigger_time changed. */
#define PCM_STATUS "/proc/asound/card0/pcm0p/sub0/status"
#define RESET_CTL  "PRI_MI2S_RX Audio Mixer MultiMedia1"

struct pst { int closed; int running; int pid; char trig[40]; };
struct trk { int have; int pid; char trig[40]; };

static void parse_pst(const char *buf, struct pst *s)
{
    const char *p;
    memset(s, 0, sizeof(*s));
    if (strncmp(buf, "closed", 6) == 0) { s->closed = 1; return; }
    p = strstr(buf, "state:");
    if (p) { p += 6; while (*p == ' ') p++; s->running = strncmp(p, "RUNNING", 7) == 0; }
    p = strstr(buf, "owner_pid");
    if (p && (p = strchr(p, ':'))) s->pid = atoi(p + 1);
    p = strstr(buf, "trigger_time");
    if (p && (p = strchr(p, ':'))) {
        size_t i = 0;
        p++;
        while (*p == ' ') p++;
        while (*p && *p != '\n' && i < sizeof(s->trig) - 1) s->trig[i++] = *p++;
        s->trig[i] = 0;
    }
}

/* returns 1 when a restart of an already running, still open PCM is detected */
static int trk_step(struct trk *t, const struct pst *s)
{
    int restart = 0;
    if (s->closed) { t->have = 0; return 0; }
    if (!s->running || s->pid <= 0 || !s->trig[0]) return 0;   /* XRUN / PREPARED: keep what we know */
    if (t->have && t->pid == s->pid && strcmp(t->trig, s->trig) != 0) restart = 1;
    t->have = 1;
    t->pid = s->pid;
    snprintf(t->trig, sizeof(t->trig), "%s", s->trig);
    return restart;
}

static int pcm_status(struct pst *s)
{
    char buf[1024];
    ssize_t n;
    int fd = open(PCM_STATUS, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    parse_pst(buf, s);
    return 0;
}

static int prop_int(const char *name, int def, int lo, int hi)
{
    char v[PROP_VALUE_MAX];
    int x;
    v[0] = 0;
    __system_property_get(name, v);
    if (!v[0]) return def;
    x = atoi(v);
    return x < lo || x > hi ? def : x;
}

static struct trk trk_state;

static void restart_check(void)
{
    struct pst s;
    if (pcm_status(&s) != 0) return;
    if (!trk_step(&trk_state, &s)) return;
    if (!prop_int("vendor.j5x.audiojack.xrunfix", 1, 0, 1)) return;
    if (mixer_open() != 0) return;
    LOGI("PCM restarted without close (xrun recovery), resetting %s", RESET_CTL);
    mix_set(RESET_CTL, "0");
    usleep(prop_int("vendor.j5x.audiojack.reset_ms", 500, 100, 2000) * 1000);
    mix_set(RESET_CTL, "1");
    if (pcm_status(&s) == 0) { trk_state.have = 0; trk_step(&trk_state, &s); }   /* new baseline */
}

/* ------------------------------------------------------------------ conflicts with the modem HAL
 * The modem HAL (voice_audio.cc) owns the codec during a call: it opens the CS-Voice path, sets SPK DAC / HPHL / HPHR / RX mutes
 * itself, and when the call ends it runs j5x-audio-routing.sh, which turns the speaker amp on and does not touch HPHL/HPHR.
 * So: (1) while "PRI_MI2S_RX Voice Mixer CS-Voice" is on we write nothing, (2) once a second, outside calls, the deciding
 * controls are read back and the wanted route is re-applied if something else changed them (e.g. after a call). */
#define VOICE_CTL "PRI_MI2S_RX Voice Mixer CS-Voice"

static int in_call(void)
{
    return mix_fd >= 0 && mix_is(VOICE_CTL, "1") == 1;
}

static long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int was_call;
static long next_check;

static void enforce_tick(void)
{
    long now = mono_ms();
    int call;
    if (cur < 0 || mix_fd < 0) return;
    call = in_call();
    if (call) { was_call = 1; return; }
    if (was_call) { was_call = 0; next_check = now + 2000; return; }   /* let the modem HAL finish its restore script */
    if (now < next_check) return;
    next_check = now + 1000;
    if (target >= 0 && target != cur) { LOGI("applying postponed %s path", target ? "headphone" : "speaker"); apply(target); return; }
    if (!route_ok(cur)) {
        LOGI("codec route changed by someone else, re-applying %s path", cur ? "headphone" : "speaker");
        route_apply(cur ? R_HP : R_SPK, cur ? NR_HP : NR_SPK);
    }
}

/* ------------------------------------------------------------------ input */
static int open_jack(void)
{
    char p[96], name[96];
    int i;
    for (i = 0; i < 32; i++) {
        FILE *f;
        snprintf(p, sizeof(p), "/sys/class/input/event%d/device/name", i);
        f = fopen(p, "r");
        if (!f) continue;
        name[0] = 0;
        if (!fgets(name, sizeof(name), f)) name[0] = 0;
        fclose(f);
        if (strstr(name, "Headset Jack")) {
            snprintf(p, sizeof(p), "/dev/input/event%d", i);
            return open(p, O_RDONLY | O_CLOEXEC);
        }
    }
    return -1;
}

static int jack_state(int fd)
{
    unsigned long sw[(SW_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))];
    memset(sw, 0, sizeof(sw));
    if (ioctl(fd, EVIOCGSW(sizeof(sw)), sw) < 0) return -1;
    return (sw[SW_HEADPHONE_INSERT / (8 * sizeof(long))] >> (SW_HEADPHONE_INSERT % (8 * sizeof(long)))) & 1;
}

/* what we want: headphone path only if the jack is in AND Android did not route the stream to the speaker */
static void reconcile(int jack, int stream_dev)
{
    int want = jack == 1 && stream_dev != 0;
    target = want;
    if (want == cur) return;
    if (mixer_open() == 0 && in_call()) { LOGI("call in progress, route change to %s postponed", want ? "headphones" : "speaker"); return; }
    LOGI("reconcile: jack=%d stream_dev=%d -> %s (was %s)", jack, stream_dev,
         want ? "headphones" : "speaker", cur < 0 ? "unset" : cur ? "headphones" : "speaker");
    apply(want);
}

int main(void)
{
    int fd = -1, i;
    int jack = -1, stream_dev = -1;
    long next_stream = 0;
    char v[PROP_VALUE_MAX];

    signal(SIGPIPE, SIG_IGN);
    /* boot: let j5x-audio-routing.sh finish first, it writes the speaker path */
    for (i = 0; i < 60; i++) {
        v[0] = 0;
        __system_property_get("init.svc.j5x-audio-routing", v);
        if (strcmp(v, "running") != 0 && access(CTL, F_OK) == 0) break;
        sleep(1);
    }
    for (;;) {
        struct pollfd pf;
        struct input_event ev[16];
        int st;
        ssize_t n;
        if (fd < 0) {
            fd = open_jack();
            if (fd < 0) { sleep(2); continue; }
            jack = jack_state(fd);
            LOGI("jack device opened, state %d", jack);
            reconcile(jack, stream_dev);
        }
        pf.fd = fd; pf.events = POLLIN;
        if (poll(&pf, 1, 100) < 0 && errno != EINTR) { close(fd); fd = -1; continue; }
        if (cur < 0 && jack >= 0) reconcile(jack, stream_dev);   /* mixer was not ready earlier */
        if (!in_call()) restart_check();
        enforce_tick();
        if (jack == 1 && mono_ms() >= next_stream) {
            char ts[TS_LEN + 1];
            int d = -1;
            next_stream = mono_ms() + 500;
            if (stream_poll(ts, &d) && strcmp(ts, seen_ts) != 0) {
                memcpy(seen_ts, ts, sizeof(seen_ts));
                snprintf(since, sizeof(since), "%s", ts);
                LOGI("audio HAL line %s: output stream -> %s", ts, d ? "headphones" : "speaker");
                stream_dev = d;
                reconcile(jack, stream_dev);
            }
        }
        if (pf.revents & POLLIN) {
            n = read(fd, ev, sizeof(ev));
            if (n <= 0) { close(fd); fd = -1; continue; }
            for (i = 0; i < (int)(n / sizeof(ev[0])); i++)
                if (ev[i].type == EV_SW && ev[i].code == SW_HEADPHONE_INSERT) {
                    usleep(150000);   /* debounce: plugs bounce, take the settled state */
                    st = jack_state(fd);
                    if (st >= 0 && st != jack) {
                        jack = st;
                        stream_dev = -1;   /* Android re-routes on plug/unplug; wait for a line newer than seen_ts */
                        reconcile(jack, stream_dev);
                    }
                }
        }
    }
}
