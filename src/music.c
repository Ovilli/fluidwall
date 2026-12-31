#include "music.h"
#include <glib.h>
#ifndef HAVE_PULSE
void fw_music_start(void (*beat)(float)) { (void)beat; g_printerr("fluidwall: built without music support\n"); }
void fw_music_stop(void) {}
#else
#include <math.h>
#include <pulse/error.h>
#include <pulse/simple.h>

// PipeWire runs the whole output at a rate that suits its streams, and stays
// there. Asking for a low one made everything that was playing sound muffled.
#define RATE  48000
#define BLOCK 2400   // 50 ms

static void (*on_beat)(float);
static GThread *thread;
static gint stop;

static gboolean deliver(gpointer strength) {
    if (thread) on_beat(GPOINTER_TO_INT(strength) / 1000.f);
    return G_SOURCE_REMOVE;
}

static gpointer listen_loop(gpointer u) {
    (void)u;
    static const pa_sample_spec spec = { .format = PA_SAMPLE_S16LE, .rate = RATE, .channels = 1 };
    static const pa_buffer_attr attr = { (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, BLOCK * 2 };
    while (!g_atomic_int_get(&stop)) {
        int err = 0;
        // The monitor of the default output, i.e. what is being played; never a microphone.
        pa_simple *pa = pa_simple_new(NULL, "Fluid wallpaper", PA_STREAM_RECORD, "@DEFAULT_MONITOR@",
                                      "Beat detection", &spec, NULL, &attr, &err);
        float low = 0, average = 0;
        int rest = 0;
        gint16 buf[BLOCK];
        while (pa && !g_atomic_int_get(&stop) && pa_simple_read(pa, buf, sizeof buf, &err) >= 0) {
            float energy = 0;
            for (int i = 0; i < BLOCK; i++) {
                low += .0156f * (buf[i] / 32768.f - low);   // one-pole low pass, about 120 Hz
                energy += low * low;
            }
            energy = sqrtf(energy / BLOCK);
            if (rest > 0) rest--;
            else if (energy > .02f && energy > 1.35f * average) {
                g_idle_add(deliver, GINT_TO_POINTER((int)(1000 * fminf(1, energy * 4))));
                rest = 4;   // at most five beats a second
            }
            average += .06f * (energy - average);
        }
        if (pa) pa_simple_free(pa);
        for (int i = 0; i < 50 && !g_atomic_int_get(&stop); i++) g_usleep(100000);   // sound server gone: retry
    }
    return NULL;
}

void fw_music_start(void (*beat)(float)) {
    if (thread) return;
    on_beat = beat;
    g_atomic_int_set(&stop, 0);
    thread = g_thread_new("music", listen_loop, NULL);
}

void fw_music_stop(void) {
    if (!thread) return;
    g_atomic_int_set(&stop, 1);
    GThread *t = thread;
    thread = NULL;
    g_thread_join(t);
}
#endif
