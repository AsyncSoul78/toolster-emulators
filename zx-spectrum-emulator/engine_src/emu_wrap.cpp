// Прослойка между страницей Toolster и ядром Fuse (GPL-2.0-or-later, сборка fuse-libretro). Правок ядра нет: доступ внутрь - zx_glue.c.
// Биты пульта: огонь 1, вправо 16, влево 32, вверх 64, вниз 128. Клавиши 0..39 - ряды клавиатуры: 1..0, Q..P, A..Enter, Caps Shift..Space.
#include "emu_common.h"
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <libretro.h>

extern "C" {
	int zx_start(void); int zx_identify(const char*, const unsigned char*, size_t); int zx_open(const char*, int, int); int zx_fast(void); int zx_tape(void);
	int zx_tape_block(void); void zx_tape_go(int); void zx_tape_play(void); void zx_speed_tape(int); int zx_machine(void); double zx_rate(void); unsigned zx_line(void);
	const uint16_t* zx_picture(void); void zx_key(int, int); void zx_stick(int, int); void zx_frame(void); int zx_peek(int);
	extern void* snapshot_buffer; extern size_t snapshot_size; int snapshot_update(void);
	extern const unsigned char fuse_roms_48_rom[];
}
static const double RATE = 44100;
static const int W = 320, H = 240;
static uint32_t frame[W * H];
static float fbuf[16384]; static int fcount;
static Resampler resamp;
static bool inited, loaded, fastTape = true;
static int busy, stick, keysDown[40]; static uint32_t padWas[2];
static std::string mediaPath, model = "Spectrum 48K"; static int mediaTracks;
// Порядок клавиш - как на самой машине
static const int KEY[40] = { '1','2','3','4','5','6','7','8','9','0', 'q','w','e','r','t','y','u','i','o','p', 'a','s','d','f','g','h','j','k','l',0x100, 0x101,'z','x','c','v','b','n','m',0x102,' ' };
enum { SHIFT = 30, SYM = 38, ENTER = 29 };
static const char* MODELS[] = { "Spectrum 48K", "Spectrum 128K", "Spectrum +2", "Spectrum +2A", "Spectrum +3", "Pentagon 128K" };
enum { M48, M128, MP2, MP2A, MP3, MPENT };

static void video(const void*, unsigned, unsigned, size_t) {}
static void onePoll(void) {}
static int16_t noInput(unsigned, unsigned, unsigned, unsigned) { return 0; }
static void oneSample(int16_t, int16_t) {}
static size_t sound(const int16_t* d, size_t n) {
	for (size_t i = 0; i < n && fcount < 8192; ++i, ++fcount) { fbuf[fcount * 2] = d[i * 2] / 32768.f; fbuf[fcount * 2 + 1] = d[i * 2 + 1] / 32768.f; }
	return n;
}
static bool env(unsigned cmd, void* data) {
	if (cmd == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) { return true; }
	if (cmd == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY) { *(const char**) data = "/sys"; return true; }
	if (cmd == RETRO_ENVIRONMENT_GET_VARIABLE) {
		retro_variable* v = (retro_variable*) data;
		std::string k = v->key;
		v->value = k == "fuse_machine" ? model.c_str() : k == "fuse_fast_load" ? (fastTape ? "enabled" : "disabled") : k == "fuse_load_sound" || k == "fuse_auto_load" || k == "fuse_auto_size_savestate" ? "enabled" : nullptr;
		return v->value != nullptr;
	}
	return false;
}
static bool writeFile(const std::string& p, const void* d, size_t n) {
	FILE* f = std::fopen(p.c_str(), "wb");
	if (!f) { return false; }
	bool ok = std::fwrite(d, 1, n, f) == n;
	return std::fclose(f) == 0 && ok;
}
static bool haveTrdos() { struct stat s; return stat("/sys/fuse/trdos.rom", &s) == 0; }
extern "C" int zx_builtin(const char* name, unsigned char* to, int max);
static void boot() {
	mkdir("/sys", 0777); mkdir("/sys/fuse", 0777);
	// Пентагону нужны свои прошивки; их основа - те же, что у Spectrum 128
	static unsigned char b[16384];
	if (zx_builtin("128-0.rom", b, sizeof b)) { writeFile("/sys/fuse/128p-0.rom", b, sizeof b); }
	if (zx_builtin("128-1.rom", b, sizeof b)) { writeFile("/sys/fuse/128p-1.rom", b, sizeof b); }
	retro_set_environment(env); retro_set_video_refresh(video); retro_set_audio_sample(oneSample); retro_set_audio_sample_batch(sound);
	retro_set_input_poll(onePoll); retro_set_input_state(noInput);
	retro_init();
	inited = true;
}
static void releaseAll() {
	for (int i = 0; i < 40; ++i) { keysDown[i] = 0; zx_key(KEY[i], 0); }
	for (int b = 0; b < 5; ++b) { zx_stick(b, 0); }
	padWas[0] = padWas[1] = 0;
}
static int start() {
	fcount = 0; resamp.clear(); busy = 0;
	if (!zx_start()) { return -3; }
	releaseAll();
	// Без файла машина две секунды проверяет память и клавиш не слышит: проходим это сразу
	for (int i = 0, n = mediaPath.empty() ? 120 : 3; i < n; ++i) { zx_frame(); }
	if (!mediaPath.empty() && !zx_open(mediaPath.c_str(), 1, mediaTracks)) { return -1; }
	fcount = 0;
	loaded = true;
	return 0;
}
// Ленте для 128 КБ нужен порт 7FFD: команда LD BC,7FFD видна в её байтах. Иначе хватает 48 КБ - на них работает больше старых игр.
static bool wants128(const uint8_t* p, size_t n) { for (size_t i = 0; i + 2 < n; ++i) { if (p[i] == 0x01 && p[i + 1] == 0xFD && p[i + 2] == 0x7F) { return true; } } return false; }

// want: -1 - выбрать самим, иначе номер модели. Ответ: 0 - идёт, -1 - файл не разобран, -3 - машина не включилась, -4 - нужна прошивка TR-DOS
API int emu_load(uint8_t* p, size_t n, const char* ext, int want) {
	if (!inited) { boot(); }
	loaded = false; mediaPath.clear(); mediaTracks = 0;
	int m = want < 0 ? M48 : want;
	if (p) {
		mediaPath = std::string("/game.") + ext;
		int kind = zx_identify(mediaPath.c_str(), p, n);
		bool ok = kind >= 1 && kind <= 4 && writeFile(mediaPath, p, n);
		if (kind == 3) { m = MPENT; }
		if (kind == 4) { m = MP3; if (n > 0x30) { mediaTracks = p[0x30]; } }
		if (kind == 1 && want < 0 && wants128(p, n)) { m = M128; }
		std::free(p);
		if (!ok) { mediaPath.clear(); return -1; }
		if (kind == 3 && !haveTrdos()) { return -4; }
	}
	if (m == MPENT && !haveTrdos()) { return -4; }
	model = MODELS[m];
	return start();
}
API int emu_rom(const uint8_t* p, size_t n) {                  // прошивка TR-DOS посетителя; n = 0 - убрать
	if (!inited) { boot(); }
	if (!n) { std::remove("/sys/fuse/trdos.rom"); return 1; }
	return n == 16384 && writeFile("/sys/fuse/trdos.rom", p, n);
}
API int emu_insert(uint8_t* p, size_t n, const char* ext) {    // другая кассета или дискета, не останавливая игру
	if (!loaded) { return 0; }
	std::string path = std::string("/swap.") + ext;
	int kind = zx_identify(path.c_str(), p, n);
	bool ok = (kind == 1 || (kind == 3 && zx_machine() == 4) || (kind == 4 && zx_machine() == 6)) && writeFile(path, p, n);
	std::free(p);
	ok = ok && zx_open(path.c_str(), 0, 0);
	if (ok && kind == 1) { mediaPath = path; }
	return ok;
}
API void emu_reset(void) { if (loaded) { start(); } }
API void emu_unload(void) { loaded = false; }
API void emu_fast(int on) { fastTape = on; if (loaded) { zx_speed_tape(on); } }
API void emu_play(void) { if (loaded) { zx_tape_play(); } }
API int emu_machine(void) { return zx_machine(); }
static void key(int nr, int d) {                               // одну клавишу могут держать и пульт, и клавиатура
	int was = keysDown[nr];
	keysDown[nr] = was + d < 0 ? 0 : was + d;
	if (!was != !keysDown[nr]) { zx_key(KEY[nr], keysDown[nr] > 0); }
}
API void emu_key(int nr, int down) { if (loaded && nr >= 0 && nr < 40) { key(nr, down ? 1 : -1); } }

// Пульт: 0 Kempston, 1 Sinclair 1 (6 7 8 9 0), 2 Sinclair 2 (1 2 3 4 5), 3 Cursor (5 6 7 8 0), 4 клавиши Q A O P и пробел. Порядок: огонь, вправо, влево, вверх, вниз
static const int MAP[5][5] = { { 0 }, { 9, 6, 5, 8, 7 }, { 4, 1, 0, 3, 2 }, { 9, 7, 4, 6, 5 }, { 39, 19, 18, 10, 20 } };
static const uint32_t BITS[5] = { 1, 16, 32, 64, 128 };
static const int KEMP[5] = { 4, 1, 0, 2, 3 };                  // JOYSTICK_BUTTON_*: LEFT RIGHT UP DOWN FIRE
static void pad(int mode, uint32_t now, uint32_t& was) {
	uint32_t d = now ^ was;
	for (int i = 0; i < 5; ++i) { if (d & BITS[i]) { bool on = now & BITS[i]; if (mode) { key(MAP[mode][i], on ? 1 : -1); } else { zx_stick(KEMP[i], on); } } }
	was = now;
}
API void emu_stick(int mode) {
	if (loaded) { pad(stick, 0, padWas[0]); pad(stick == 1 ? 2 : 1, 0, padWas[1]); }
	stick = mode < 0 || mode > 4 ? 0 : mode;
}
API int emu_busy(void) { return busy; }
API int emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	if (!loaded) { return 0; }
	pad(stick, k1, padWas[0]);
	pad(stick == 1 ? 2 : 1, k2, padWas[1]);
	fcount = 0;
	zx_frame();
	busy = zx_fast() || zx_tape();
	if (zx_fast()) {                                               // лента идёт минутами: гоним без звука, пока хватает времени кадра
		double end = emscripten_get_now() + 12;
		while (zx_fast() && emscripten_get_now() < end) { zx_frame(); }
		fcount = 0;
		return 0;
	}
	int n = resamp.run(fbuf, fcount, RATE * speed / outRate);
	fcount = 0;
	return n;
}
API int emu_width(void) { return W; }
API int emu_height(void) { return H; }
API double emu_aspect(void) { return 4.0 / 3; }
API double emu_fps(void) { return loaded ? zx_rate() : 50; }
API uint32_t* emu_video(void) {
	static uint32_t pal[16];
	if (!pal[1]) { for (int i = 0; i < 16; ++i) { uint32_t v = i < 8 ? 0xD0 : 0xFF; pal[i] = 0xFF000000u | (i & 1 ? v << 16 : 0) | (i & 2 ? v : 0) | (i & 4 ? v << 8 : 0); } }
	const uint16_t* s = zx_picture(); unsigned line = zx_line();
	for (int y = 0; y < H; ++y) { for (int x = 0; x < W; ++x) { frame[y * W + x] = pal[s[y * line + x] & 15]; } }
	return frame;
}
API int emu_peek(int a) { return zx_peek(a & 0xFFFF); }

// Снимок в формате SZX. Для момента в хвост кладём место на ленте: в самом формате его нет.
struct Tail { char mark[4]; int32_t block; };
API int emu_snap_get(void) {
	if (!loaded || snapshot_update() || !snapshot_size) { return 0; }
	blobData.assign((uint8_t*) snapshot_buffer, (uint8_t*) snapshot_buffer + snapshot_size);
	return (int) blobData.size();
}
API int emu_state_get(void) {
	if (!emu_snap_get()) { return 0; }
	Tail t = { { 'Z', 'X', 'T', '1' }, zx_tape_block() };
	blobData.insert(blobData.end(), (uint8_t*) &t, (uint8_t*) (&t + 1));
	return (int) blobData.size();
}
API int emu_state_put(const uint8_t* d, size_t n) {
	Tail t = { { 0 }, -1 };
	if (n > sizeof t) { std::memcpy(&t, d + n - sizeof t, sizeof t); if (!std::memcmp(t.mark, "ZXT1", 4)) { n -= sizeof t; } else { t.block = -1; } }
	if (n < 8 || std::memcmp(d, "ZXST", 4)) { return 0; }
	if (!loaded) { mediaPath.clear(); if (start()) { return 0; } }
	if (!retro_unserialize(d, n)) { return 0; }
	releaseAll();
	if (t.block >= 0) { zx_tape_go(t.block); }
	resamp.clear(); fcount = 0;
	return 1;
}
