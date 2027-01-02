/*
 * Small libretro host between the page and the Beetle Saturn core (changes to the core itself: patches/). GPL-2.0-or-later.
 * Everything goes through the emu_* functions. No threads, no network; disc files are mounted by the worker under /disc.
 */
#include <emscripten.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "libretro.h"

#define MAX_W 1024
#define MAX_H 1024
#define AUDIO_CAP 16384

static uint32_t frame[MAX_W * MAX_H];
static unsigned width = 320, height = 240;
static double aspect = 4.0 / 3.0, fps = 60, sampleRate = 44100;
static int16_t in[AUDIO_CAP * 2], out[AUDIO_CAP * 2];
static int inCount;
static double phase;
static enum retro_pixel_format format = RETRO_PIXEL_FORMAT_0RGB1555;
#define PORTS 2
#define DEV_PAD RETRO_DEVICE_JOYPAD
#define DEV_3D RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 0)
#define DEV_GUN RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_LIGHTGUN, 0)
static uint32_t buttons[PORTS];
static int16_t sticks[PORTS][2], triggers[PORTS][2];
static unsigned device[PORTS] = { DEV_PAD, DEV_PAD };
static int16_t gunX, gunY;
static int gunKeys;                       /* 1 trigger, 2 start, 4 aimed past the screen */
static bool ready, loaded, skipVideo;
static struct retro_disk_control_ext_callback disk;
static bool hasDisk;
static void *blob;
static size_t blobSize;

/* Options given by emu_option() first, then the settings of the page. */
static char optKey[16][48], optVal[16][32];
static int optCount;
EMSCRIPTEN_KEEPALIVE void emu_option(const char *key, const char *value) {
	int i = 0;
	while (i < optCount && strcmp(optKey[i], key)) { ++i; }
	if (i == 16) { return; }
	if (i == optCount) { ++optCount; }
	strncpy(optKey[i], key, 47);
	strncpy(optVal[i], value, 31);
}
static const char *option(const char *key) {
	for (int i = 0; i < optCount; ++i) { if (!strcmp(optKey[i], key)) { return optVal[i]; } }
	if (!strcmp(key, "beetle_saturn_autortc")) { return "enabled"; }
	if (!strcmp(key, "beetle_saturn_virtuagun_crosshair")) { return "Off"; }
	if (!strcmp(key, "beetle_saturn_save_method")) { return "libretro"; }
	if (!strcmp(key, "beetle_saturn_display_area")) { return "active"; }
	return NULL;                          /* the core uses its default */
}

static int logging;
EMSCRIPTEN_KEEPALIVE void emu_log(int on) { logging = on; }
static void onLog(enum retro_log_level level, const char *fmt, ...) {
	if (!logging || level < RETRO_LOG_INFO) { return; }
	va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a);
}
static bool onEnv(unsigned cmd, void *data) {
	switch (cmd) {
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *) data)->log = onLog; return true;
	case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *) data = true; return true;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **) data = "/sys"; return true;
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **) data = "/save"; return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: format = *(const enum retro_pixel_format *) data; return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		struct retro_variable *v = data;
		v->value = option(v->key);
		return v->value != NULL;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *) data = false; return true;
	case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
	case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE: *(int *) data = skipVideo ? RETRO_AV_ENABLE_AUDIO : RETRO_AV_ENABLE_AUDIO | RETRO_AV_ENABLE_VIDEO; return true;
	case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION: *(unsigned *) data = 1; return true;
	case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE: disk = *(struct retro_disk_control_ext_callback *) data; hasDisk = true; return true;
	case RETRO_ENVIRONMENT_SET_GEOMETRY: aspect = ((struct retro_game_geometry *) data)->aspect_ratio; return true;
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: {
		struct retro_system_av_info *a = data;
		aspect = a->geometry.aspect_ratio;
		fps = a->timing.fps;
		sampleRate = a->timing.sample_rate;
		return true;
	}
	}
	return false;
}

static void onVideo(const void *data, unsigned w, unsigned h, size_t pitch) {
	if (!data || !w || !h || w > MAX_W || h > MAX_H) { return; }
	width = w;
	height = h;
	if (skipVideo) { return; }
	for (unsigned y = 0; y < h; ++y) {
		uint32_t *dst = frame + y * w;
		if (format == RETRO_PIXEL_FORMAT_XRGB8888) {
			const uint32_t *src = (const uint32_t *) ((const uint8_t *) data + y * pitch);
			for (unsigned x = 0; x < w; ++x) { uint32_t c = src[x]; dst[x] = 0xFF000000 | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); }
		} else {
			const uint16_t *src = (const uint16_t *) ((const uint8_t *) data + y * pitch);
			for (unsigned x = 0; x < w; ++x) {
				uint32_t c = src[x], r = c >> 11, g = (c >> 5) & 63, b = c & 31;
				dst[x] = 0xFF000000 | ((b << 3 | b >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (r << 3 | r >> 2);
			}
		}
	}
}

static size_t onAudio(const int16_t *data, size_t frames) {
	size_t n = frames;
	if (inCount + n > AUDIO_CAP) { n = AUDIO_CAP - inCount; }
	memcpy(in + inCount * 2, data, n * 4);
	inCount += n;
	return frames;
}
static void onSample(int16_t l, int16_t r) { int16_t s[2] = { l, r }; onAudio(s, 1); }
static void onPoll(void) {}
static int16_t onInput(unsigned port, unsigned dev, unsigned index, unsigned id) {
	if (port >= PORTS) { return 0; }
	switch (dev & RETRO_DEVICE_MASK) {
	case RETRO_DEVICE_JOYPAD: return id == RETRO_DEVICE_ID_JOYPAD_MASK ? (int16_t) buttons[port] : (buttons[port] >> id) & 1;
	case RETRO_DEVICE_ANALOG:
		if (index == RETRO_DEVICE_INDEX_ANALOG_BUTTON) { return id == RETRO_DEVICE_ID_JOYPAD_L2 ? triggers[port][0] : id == RETRO_DEVICE_ID_JOYPAD_R2 ? triggers[port][1] : 0; }
		return index == 0 && id < 2 ? sticks[port][id] : 0;
	case RETRO_DEVICE_LIGHTGUN:
		switch (id) {
		case RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X: return gunX;
		case RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y: return gunY;
		case RETRO_DEVICE_ID_LIGHTGUN_TRIGGER: return gunKeys & 1;
		case RETRO_DEVICE_ID_LIGHTGUN_START: return (gunKeys >> 1) & 1;
		case RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN: return (gunKeys >> 2) & 1;
		}
	}
	return 0;
}

bool DiscIsSaturn(void);       /* the core, disc.c */

static void setBlob(void *data, size_t size) {
	free(blob);
	blob = data;
	blobSize = data ? size : 0;
}

/* Straight-line resampler: the core gives 44100 Hz, the page asks for its own rate and small corrections. */
static int resample(double rate) {
	double step = sampleRate / rate, p = phase;
	int n = 0;
	static int16_t last[2];
	while (n < AUDIO_CAP) {
		int i = (int) p;
		if (i >= inCount) { break; }
		double f = p - i;
		for (int c = 0; c < 2; ++c) {
			double a = i ? in[(i - 1) * 2 + c] : last[c], b = in[i * 2 + c];
			out[n * 2 + c] = (int16_t) (a + (b - a) * f);
		}
		++n;
		p += step;
	}
	if (inCount) { last[0] = in[(inCount - 1) * 2]; last[1] = in[(inCount - 1) * 2 + 1]; }
	phase = p - inCount;
	if (phase < 0) { phase = 0; }
	inCount = 0;
	return n;
}

EMSCRIPTEN_KEEPALIVE void emu_unload(void) {
	if (loaded) { retro_unload_game(); }
	if (ready) { retro_deinit(); }
	loaded = ready = hasDisk = false;
}

/* path: the disc or playlist; /sys already holds the boot program. save: internal memory followed by nothing else, or NULL. */
EMSCRIPTEN_KEEPALIVE int emu_load(const char *path, const uint8_t *save, size_t saveSize) {
	emu_unload();
	inCount = 0;
	phase = 0;
	memset(buttons, 0, sizeof(buttons));
	memset(sticks, 0, sizeof(sticks));
	memset(triggers, 0, sizeof(triggers));
	gunKeys = 0;
	skipVideo = false;
	memset(frame, 0, sizeof(frame));
	retro_set_environment(onEnv);
	retro_set_video_refresh(onVideo);
	retro_set_audio_sample(onSample);
	retro_set_audio_sample_batch(onAudio);
	retro_set_input_poll(onPoll);
	retro_set_input_state(onInput);
	retro_init();
	ready = true;
	struct retro_game_info info = { .path = path };
	if (!retro_load_game(&info)) { emu_unload(); return -1; }
	loaded = true;
	if (!DiscIsSaturn()) { emu_unload(); return -2; }          /* a disc, but not a Saturn one */
	struct retro_system_av_info av;
	memset(&av, 0, sizeof(av));
	retro_get_system_av_info(&av);
	fps = av.timing.fps;
	sampleRate = av.timing.sample_rate;
	aspect = av.geometry.aspect_ratio;
	for (int i = 0; i < PORTS; ++i) { retro_set_controller_port_device(i, device[i]); }
	void *ram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
	size_t size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
	if (ram && save && saveSize == size) { memcpy(ram, save, size); }
	return 1;
}

EMSCRIPTEN_KEEPALIVE void emu_reset(void) { if (loaded) { retro_reset(); } }

/* type: 0 control pad, 1 pad with a stick, 2 light gun, 3 nothing plugged in. */
EMSCRIPTEN_KEEPALIVE void emu_port(int port, int type) {
	static const unsigned types[] = { DEV_PAD, DEV_3D, DEV_GUN, RETRO_DEVICE_NONE };
	device[port] = types[type];
	if (loaded) { retro_set_controller_port_device(port, device[port]); }
}
/* keys: bits of RETRO_DEVICE_ID_JOYPAD_*. Stick: -32767..32767, triggers: 0..32767. Set before emu_frame. */
EMSCRIPTEN_KEEPALIVE void emu_pad(int port, uint32_t keys, int x, int y, int l, int r) {
	buttons[port] = keys;
	sticks[port][0] = x; sticks[port][1] = y;
	triggers[port][0] = l; triggers[port][1] = r;
}
EMSCRIPTEN_KEEPALIVE void emu_gun(int x, int y, int keys) { gunX = x; gunY = y; gunKeys = keys; }

/* draw = 0 computes the frame without drawing it. */
EMSCRIPTEN_KEEPALIVE int emu_frame(double rate, double speed, int draw) {
	if (!loaded) { return 0; }
	skipVideo = !draw;
	retro_run();
	return resample(rate / speed);
}

EMSCRIPTEN_KEEPALIVE int emu_width(void) { return width; }
EMSCRIPTEN_KEEPALIVE int emu_height(void) { return height; }
EMSCRIPTEN_KEEPALIVE double emu_aspect(void) { return aspect > 0 ? aspect : 4.0 / 3.0; }
EMSCRIPTEN_KEEPALIVE double emu_fps(void) { return fps; }
EMSCRIPTEN_KEEPALIVE uint32_t *emu_video(void) { return frame; }
EMSCRIPTEN_KEEPALIVE int16_t *emu_audio(void) { return out; }

EMSCRIPTEN_KEEPALIVE void *emu_blob(void) { return blob; }
EMSCRIPTEN_KEEPALIVE int emu_blob_size(void) { return blobSize; }
EMSCRIPTEN_KEEPALIVE void emu_blob_free(void) { setBlob(NULL, 0); }

EMSCRIPTEN_KEEPALIVE int emu_save_get(void) {
	void *ram = loaded ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
	size_t size = ram ? retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) : 0;
	if (!size) { return 0; }
	void *copy = malloc(size);
	memcpy(copy, ram, size);
	setBlob(copy, size);
	return size;
}
/* Cheap look at the card: the worker compares it with the previous value to notice a save. */
EMSCRIPTEN_KEEPALIVE uint32_t emu_save_sum(void) {
	const uint32_t *ram = loaded ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
	size_t n = ram ? retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) / 4 : 0;
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; ++i) { h = (h ^ ram[i]) * 16777619u; }
	return h;
}
EMSCRIPTEN_KEEPALIVE int emu_save_put(const uint8_t *data, size_t size) {
	void *ram = loaded ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
	if (!ram || size != retro_get_memory_size(RETRO_MEMORY_SAVE_RAM)) { return 0; }
	memcpy(ram, data, size);
	retro_reset();
	return 1;
}

EMSCRIPTEN_KEEPALIVE int emu_state_get(void) {
	size_t size = loaded ? retro_serialize_size() : 0;
	if (!size) { return 0; }
	void *data = calloc(1, size);
	if (!data || !retro_serialize(data, size)) { free(data); return 0; }
	setBlob(data, size);
	return size;
}
EMSCRIPTEN_KEEPALIVE int emu_state_put(const uint8_t *data, size_t size) {
	return loaded && retro_unserialize(data, size);
}

EMSCRIPTEN_KEEPALIVE int emu_discs(void) { return loaded && hasDisk && disk.get_num_images ? (int) disk.get_num_images() : 1; }
EMSCRIPTEN_KEEPALIVE int emu_disc(void) { return loaded && hasDisk && disk.get_image_index ? (int) disk.get_image_index() : 0; }
EMSCRIPTEN_KEEPALIVE void emu_tray(int open) { if (loaded && hasDisk) { disk.set_eject_state(open != 0); } }
EMSCRIPTEN_KEEPALIVE int emu_disc_set(int i) { return loaded && hasDisk && disk.set_image_index(i); }

EMSCRIPTEN_KEEPALIVE void emu_cheats_clear(void) { if (loaded) { retro_cheat_reset(); } }
EMSCRIPTEN_KEEPALIVE void emu_cheat_add(int index, const char *code) { if (loaded) { retro_cheat_set(index, true, code); } }
