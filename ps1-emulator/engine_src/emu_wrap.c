/*
 * Small libretro host between the page and the PCSX ReARMed core (changes to the core itself: patches/speed.patch). GPL-2.0-or-later.
 * Everything goes through the emu_* functions. No threads, no network; disc files are mounted by the worker under /disc.
 */
#include <emscripten.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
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
static uint32_t buttons;
static int16_t sticks[2][2];
static bool ready, loaded, skipVideo;
static retro_audio_buffer_status_callback_t audioStatus;     /* the core skips drawing when told that sound is running out */
static int rumble;
static struct retro_disk_control_ext_callback disk;
static bool hasDisk;
static void *blob;
static size_t blobSize;
static int ownBios;                       /* 1: /sys holds a BIOS given by the visitor */

static const char *option(const char *key) {
	if (!strcmp(key, "pcsx_rearmed_bios")) { return ownBios ? "auto" : "HLE"; }
	if (!strcmp(key, "pcsx_rearmed_memcard1")) { return "libretro"; }
	if (!strcmp(key, "pcsx_rearmed_show_overscan")) { return "disabled"; }
	if (!strcmp(key, "pcsx_rearmed_rgb32_output")) { return "enabled"; }
	if (!strcmp(key, "pcsx_rearmed_vibration")) { return "enabled"; }
	if (!strcmp(key, "pcsx_rearmed_frameskip_type")) { return "auto"; }
	if (!strcmp(key, "pcsx_rearmed_frameskip_interval")) { return "4"; }
	return NULL;                          /* the core uses its default */
}

static void onLog(enum retro_log_level level, const char *fmt, ...) { (void) level; (void) fmt; }
static bool onRumble(unsigned port, enum retro_rumble_effect effect, uint16_t strength) {
	(void) effect;
	if (port == 0 && strength > rumble) { rumble = strength; }
	return true;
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
	case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: audioStatus = data ? ((struct retro_audio_buffer_status_callback *) data)->callback : NULL; return true;
	case RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE: ((struct retro_rumble_interface *) data)->set_rumble_state = onRumble; return true;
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
static int16_t onInput(unsigned port, unsigned device, unsigned index, unsigned id) {
	if (port) { return 0; }
	switch (device & RETRO_DEVICE_MASK) {
	case RETRO_DEVICE_JOYPAD: return id == RETRO_DEVICE_ID_JOYPAD_MASK ? (int16_t) buttons : (buttons >> id) & 1;
	case RETRO_DEVICE_ANALOG: return index < 2 && id < 2 ? sticks[index][id] : 0;
	}
	return 0;
}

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

/* path: the disc, playlist or program. save: memory card (128 KB) or NULL. */
EMSCRIPTEN_KEEPALIVE int emu_load(const char *path, const uint8_t *save, size_t saveSize, int bios) {
	emu_unload();
	ownBios = bios;
	inCount = 0;
	phase = 0;
	buttons = 0;
	memset(sticks, 0, sizeof(sticks));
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
	struct retro_system_av_info av;
	memset(&av, 0, sizeof(av));
	retro_get_system_av_info(&av);
	fps = av.timing.fps;
	sampleRate = av.timing.sample_rate;
	aspect = av.geometry.aspect_ratio;
	retro_set_controller_port_device(0, RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 1));     /* DualShock */
	void *ram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
	size_t size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
	if (ram && save && saveSize == size) { memcpy(ram, save, size); }
	return 1;
}

EMSCRIPTEN_KEEPALIVE void emu_reset(void) { if (loaded) { retro_reset(); } }

/* keys: bits of RETRO_DEVICE_ID_JOYPAD_*. sticks: -32767..32767. draw = 0 skips drawing. */
EMSCRIPTEN_KEEPALIVE int emu_frame(uint32_t keys, int lx, int ly, int rx, int ry, double rate, double speed, int draw) {
	if (!loaded) { return 0; }
	buttons = keys;
	sticks[0][0] = lx; sticks[0][1] = ly; sticks[1][0] = rx; sticks[1][1] = ry;
	skipVideo = !draw;
	if (audioStatus) { audioStatus(true, draw ? 50 : 0, !draw); }
	retro_run();
	return resample(rate / speed);
}

EMSCRIPTEN_KEEPALIVE int emu_width(void) { return width; }
EMSCRIPTEN_KEEPALIVE int emu_height(void) { return height; }
EMSCRIPTEN_KEEPALIVE double emu_aspect(void) { return aspect > 0 ? aspect : 4.0 / 3.0; }
EMSCRIPTEN_KEEPALIVE double emu_fps(void) { return fps; }
EMSCRIPTEN_KEEPALIVE uint32_t *emu_video(void) { return frame; }
EMSCRIPTEN_KEEPALIVE int16_t *emu_audio(void) { return out; }
EMSCRIPTEN_KEEPALIVE int emu_rumble(void) { int r = rumble; rumble = 0; return r; }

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
