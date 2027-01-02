// Прослойка между страницей Toolster и ядром PUAE (GPL-2.0-or-later).
#include "emu_common.h"
extern "C" {
#include "libretro.h"
}
#include <string>
#include <map>
#include <cstdarg>
#include <cstdio>
#include <sys/stat.h>

extern "C" void retro_sleep(unsigned) {}                          // поток один: ждать некого
static std::string lastError, text, note;
static std::map<std::string, std::string> opts;
static bool optsDirty; static double gameRate = 50, speedNow = 1, gameAspect = 4.0 / 3, coreRate = 44100;
static const uint32_t* pic; static int picW, picH; static size_t picPitch; static std::vector<uint32_t> rgba;
static std::vector<float> fbuf; static Resampler resamp;
static uint32_t pads[2]; static int mouseX, mouseY, mouseBtn;
static bool keysDown[RETROK_LAST];
static retro_keyboard_event_t keyEvent; static retro_disk_control_ext_callback disks;

static void onVideo(const void* d, unsigned w, unsigned h, size_t pitch) { if (d) { pic = (const uint32_t*) d; picW = w; picH = h; picPitch = pitch; } }
static size_t onSound(const int16_t* d, size_t n) { for (size_t i = 0; i < n * 2; ++i) { fbuf.push_back(d[i] / 32768.f); } return n; }
static void onSample(int16_t l, int16_t r) { int16_t v[2] = { l, r }; onSound(v, 1); }
static void onPoll() {}
static int16_t onInput(unsigned port, unsigned dev, unsigned index, unsigned id) {
	dev &= RETRO_DEVICE_MASK;
	if (dev == RETRO_DEVICE_JOYPAD && port < 2) { return id == RETRO_DEVICE_ID_JOYPAD_MASK ? (int16_t) pads[port] : id < 16 ? pads[port] >> id & 1 : 0; }
	if (port) { return 0; }
	if (dev == RETRO_DEVICE_KEYBOARD) { return id < RETROK_LAST && keysDown[id]; }
	if (dev == RETRO_DEVICE_MOUSE) {
		if (id == RETRO_DEVICE_ID_MOUSE_X) { int v = mouseX; mouseX = 0; return v; }
		if (id == RETRO_DEVICE_ID_MOUSE_Y) { int v = mouseY; mouseY = 0; return v; }
		return id == RETRO_DEVICE_ID_MOUSE_LEFT ? mouseBtn & 1 : id == RETRO_DEVICE_ID_MOUSE_RIGHT ? mouseBtn >> 1 & 1 : id == RETRO_DEVICE_ID_MOUSE_MIDDLE ? mouseBtn >> 2 & 1 : 0;
	}
	return 0;
}
static void onLog(retro_log_level level, const char* fmt, ...) {
	char b[1500]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
	if (level == RETRO_LOG_ERROR) { lastError = b; }
	EM_ASM({ if (Module.print) { Module.print(UTF8ToString($0)); } }, b);
}
static void setAv(const retro_system_av_info* i) { gameRate = i->timing.fps; coreRate = i->timing.sample_rate; if (i->geometry.aspect_ratio > 0) { gameAspect = i->geometry.aspect_ratio; } }
static bool onEnv(unsigned cmd, void* d) {
	switch (cmd) {
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((retro_log_callback*) d)->log = onLog; return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(retro_pixel_format*) d == RETRO_PIXEL_FORMAT_XRGB8888;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char**) d = "/sys"; return true;
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char**) d = "/save"; return true;
	case RETRO_ENVIRONMENT_GET_CONTENT_DIRECTORY: *(const char**) d = "/game"; return true;
	case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		retro_variable* v = (retro_variable*) d; auto it = opts.find(v->key);
		v->value = it == opts.end() ? nullptr : it->second.c_str(); return v->value != nullptr;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool*) d = optsDirty; optsDirty = false; return true;
	case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK: keyEvent = ((const retro_keyboard_callback*) d)->callback; return true;
	case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION: *(unsigned*) d = 1; return true;
	case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE: disks = *(const retro_disk_control_ext_callback*) d; return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE: note = ((const retro_message*) d)->msg; onLog(RETRO_LOG_INFO, "[сообщение] %s", note.c_str()); return true;
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: setAv((const retro_system_av_info*) d); return true;
	case RETRO_ENVIRONMENT_SET_GEOMETRY: { double r = ((const retro_game_geometry*) d)->aspect_ratio; if (r > 0) { gameAspect = r; } return true; }
	}
	return false;
}

API void emu_opt(const char* k, const char* v) { std::string& s = opts[std::string("puae_") + k]; if (s != v) { s = v; optsDirty = true; } }
API int emu_put(const char* path, const uint8_t* p, size_t n) {
	mkdir("/game", 0777); mkdir("/save", 0777); mkdir("/sys", 0777);
	FILE* f = fopen(path, "wb"); if (!f) { return 0; }
	bool ok = fwrite(p, 1, n, f) == n; return fclose(f) == 0 && ok;
}
API int emu_load(const char* path) {                                // пустой путь - машина без диска
	mkdir("/game", 0777); mkdir("/save", 0777); mkdir("/sys", 0777);
	retro_set_environment(onEnv); retro_set_video_refresh(onVideo); retro_set_audio_sample_batch(onSound); retro_set_audio_sample(onSample); retro_set_input_poll(onPoll); retro_set_input_state(onInput);
	retro_init();
	retro_game_info g = { path, nullptr, 0, nullptr };
	if (!retro_load_game(*path ? &g : nullptr)) { return -1; }
	for (int i = 0; i < 2; ++i) { retro_set_controller_port_device(i, RETRO_DEVICE_JOYPAD); }   // без этого ядро кнопки пульта не читает
	retro_system_av_info av; retro_get_system_av_info(&av); setAv(&av);
	return 0;
}
API int emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	pads[0] = k1; pads[1] = k2; speedNow = speed; fbuf.clear();
	retro_run();
	return resamp.run(fbuf.data(), (int) fbuf.size() / 2, coreRate * speed / outRate);
}
API void emu_key(int code, int down) { if (code < 0 || code >= RETROK_LAST) { return; } keysDown[code] = down; if (keyEvent) { keyEvent(down, code, 0, 0); } }
API void emu_mouse(int dx, int dy, int buttons) { mouseX += dx; mouseY += dy; mouseBtn = buttons; }
API int emu_width(void) { return picW; }
API int emu_height(void) { return picH; }
API double emu_aspect(void) { return gameAspect; }
API double emu_fps(void) { return gameRate; }
API uint32_t* emu_video(void) {
	size_t n = (size_t) picW * picH; rgba.resize(n ? n : 1); uint32_t* o = rgba.data();
	for (int y = 0; y < picH; ++y) { const uint32_t* s = (const uint32_t*) ((const char*) pic + y * picPitch); for (int x = 0; x < picW; ++x) { uint32_t c = s[x]; *o++ = 0xFF000000u | (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16; } }
	return rgba.data();
}
API const char* emu_error(void) { return lastError.c_str(); }
API const char* emu_note(void) { text = note; note.clear(); return text.c_str(); }
API int emu_images(void) { return disks.get_num_images ? disks.get_num_images() : 0; }
API int emu_image_now(void) { return disks.get_image_index ? disks.get_image_index() : 0; }
API const char* emu_image_name(int i) { static char b[300]; b[0] = 0; if (disks.get_image_label) { disks.get_image_label(i, b, sizeof b); } return b; }
API void emu_image(int i) { if (disks.set_eject_state) { disks.set_eject_state(true); disks.set_image_index(i); disks.set_eject_state(false); } }
// Ещё одна дискета в набор, игра не останавливается. Ответ - её номер или -1
API int emu_image_add(const char* path) {
	if (!disks.add_image_index || !disks.add_image_index()) { return -1; }
	int i = disks.get_num_images() - 1; retro_game_info g = { path, nullptr, 0, nullptr };
	disks.set_eject_state(true); bool ok = disks.replace_image_index(i, &g); disks.set_eject_state(false);
	return ok ? i : -1;
}
API void emu_reset(void) { retro_reset(); }
API int emu_state_get(void) {
	std::vector<uint8_t>().swap(blobData); size_t n = retro_serialize_size(); if (!n) { return 0; }
	blobData.resize(n); if (!retro_serialize(blobData.data(), n)) { std::vector<uint8_t>().swap(blobData); return 0; }
	return (int) n;
}
API int emu_state_put(const uint8_t* p, size_t n) { resamp.clear(); return retro_unserialize(p, n); }
