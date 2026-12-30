// Прослойка между страницей Toolster и ядром VirtualC64 (MPL-2.0; звук reSID - GPL-2.0-or-later). Правки ядра - patches/core.patch: работа без потоков.
// Кнопки джойстика: огонь 1, вправо 16, влево 32, вверх 64, вниз 128. Клавиши - номера C64Key (0..65). Сборка - build.py рядом.
#include "vcconfig.h"
#include "VirtualC64.h"
#include "Emulator.h"
#include "C64.h"
#include "emu_common.h"
#include "roms.h"
#include <cstdio>
#include <string>

using namespace vc64;
static VirtualC64* vm; static C64* c64;
static const int W = 384;
static uint32_t frame[W * 312];
static float fbuf[8192];
static const float GAIN = 1 / 0.15f;                           // ядро в сборке для браузера приглушает звук до 15%
static bool loaded, fastLoad = true;
static uint32_t padWas[2]; static int joyPort = 2, busy, tick; static bool runTape;
static std::string romOwn[4];                                  // прошивки посетителя вместо встроенных: basic, kernal, chargen, dos
static std::string mediaPath; static int mediaKind = -1; static uint32_t diskMark;
static Resampler resamp;
enum { PRG, D64, G64, T64, TAP, CRT, P00 };
static const char* EXT[] = { "prg", "d64", "g64", "t64", "tap", "crt", "p00" };

static bool pal() { return c64->vic.pal(); }
static int rows() { return pal() ? 272 : 240; }
static int top() { return pal() ? 16 : 28; }

static bool writeFile(const std::string& p, const void* d, size_t n) {
	FILE* f = std::fopen(p.c_str(), "wb");
	if (!f) { return false; }
	bool ok = std::fwrite(d, 1, n, f) == n;
	return std::fclose(f) == 0 && ok;
}
static void readBlob(const std::string& p) {
	blobData.clear();
	FILE* f = std::fopen(p.c_str(), "rb");
	if (!f) { return; }
	std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
	blobData.resize(n);
	if (std::fread(blobData.data(), 1, n, f) != (size_t) n) { blobData.clear(); }
	std::fclose(f);
}
static void putRoms() {
	const std::string* o = romOwn;
	auto at = [](const std::string& own, const unsigned char* free) { return own.empty() ? free : (const unsigned char*) own.data(); };
	std::memcpy(c64->mem.rom + 0xA000, at(o[0], rom_basic), 0x2000);
	std::memcpy(c64->mem.rom + 0xE000, at(o[1], rom_kernal), 0x2000);
	std::memcpy(c64->mem.rom + 0xD000, at(o[2], rom_chargen), 0x1000);
	const unsigned char* dos = at(o[3], rom_dos1541);
	c64->drive8.mem.loadRom((const u8*) dos, 0x4000);
}
static void boot() {
	vm = new VirtualC64;
	vm->launch();
	c64 = &vm->getC64();
	vm->set(Opt::HOST_SAMPLE_RATE, CORE_RATE);
	vm->set(Opt::AUD_ASR, 0);
	vm->set(Opt::DRV_CONNECT, 0, 1);
	for (Opt o : { Opt::DRV_POWER_VOL, Opt::DRV_STEP_VOL, Opt::DRV_INSERT_VOL, Opt::DRV_EJECT_VOL }) { vm->set(o, 0); }
}
static bool step() { return vm->getEmulator().stepFrame(); }
static void hush() { c64->audioPort.stream.clear(); }
static int screenHas(const char* s) {                          // сколько раз слово стоит на экране бейсика (экранные коды: A = 1)
	size_t n = std::strlen(s);
	const u8* m = c64->mem.ram + 0x400;
	int found = 0;
	for (int i = 0; i + (int) n <= 1000; ++i) {
		size_t k = 0;
		while (k < n && m[i + k] == (s[k] >= 'A' && s[k] <= 'Z' ? s[k] - 64 : s[k])) { ++k; }
		if (k == n) { ++found; }
	}
	return found;
}
static bool toReady() {
	for (int i = 0; i < 400; ++i) { step(); if (i > 20 && screenHas("READY.")) { for (int k = 0; k < 10; ++k) { step(); } hush(); return true; } }
	hush();
	return false;
}
static void typeLine(const char* s) { vm->keyboard.autoType(s); }

// 0 - идёт, -1 - файл не разобран, -2 - картридж такого типа не поддержан, -3 - приставка не дошла до READY
static int start() {
	vm->powerOff();
	c64->expansionport.detachCartridge();
	c64->datasette.ejectTape();
	c64->drive8.ejectDisk();
	putRoms();
	bool disk = mediaKind == D64 || mediaKind == G64;
	vm->set(Opt::DRV_CONNECT, disk || mediaKind == PRG || mediaKind == T64 || mediaKind == P00, 0);
	vm->set(Opt::DAT_CONNECT, mediaKind == TAP);
	padWas[0] = padWas[1] = 0;
	resamp.clear();
	runTape = false;
	try {
		if (mediaKind == CRT) {
			try { c64->expansionport.attachCartridge(mediaPath, false); } catch (...) { return -2; }
			vm->run();
			loaded = true;
			return 0;
		}
		vm->run();
		if (!toReady()) { return -3; }
		if (mediaKind < 0) { loaded = true; return 0; }
		if (disk) {
			c64->drive8.insertDisk(mediaPath, false);
			for (int i = 0; i < 60; ++i) { step(); }
			typeLine("load\"*\",8,1\nrun\n");
		} else if (mediaKind == TAP) {
			c64->datasette.insertTape(mediaPath);
			typeLine("load\n");
			for (int i = 0; i < 60; ++i) { step(); }
			c64->datasette.pressPlay();
			runTape = true;
		} else {
			vm->c64.flash(mediaPath);
			c64->mem.ram[0xBA] = 8;                                    // «последний накопитель»: по нему игры догружают свои части
			typeLine("run\n");
		}
		hush();
	} catch (std::exception& e) { std::printf("start: %s\n", e.what()); return -1; }
	loaded = true;
	return 0;
}

API int emu_load(uint8_t* p, size_t n, int kind) {
	if (!vm) { boot(); }
	loaded = false;
	mediaKind = kind;
	if (kind >= 0) { mediaPath = std::string("/game.") + EXT[kind]; if (!writeFile(mediaPath, p, n)) { return -1; } }
	std::free(p);
	int r = start();
	diskMark = 0;
	return r;
}
API int emu_rom(int which, const uint8_t* p, size_t n) {       // 0 basic, 1 kernal, 2 chargen, 3 dos; n = 0 - вернуть встроенную
	static const size_t need[] = { 0x2000, 0x2000, 0x1000, 0x4000 };
	if (which < 0 || which > 3 || (n && n != need[which])) { return 0; }
	romOwn[which].assign((const char*) p, n);
	return 1;
}
API int emu_disk(uint8_t* p, size_t n, int kind) {             // сменить дискету, не останавливая игру
	if (!loaded) { return 0; }
	std::string path = std::string("/swap.") + EXT[kind];
	bool ok = writeFile(path, p, n);
	std::free(p);
	try { vm->set(Opt::DRV_CONNECT, 1, 0); c64->drive8.insertDisk(path, false); } catch (...) { return 0; }
	return ok;
}
API void emu_reset(void) { if (loaded) { start(); } }
API void emu_unload(void) { if (vm) { vm->powerOff(); } loaded = false; }
API void emu_fast(int on) { fastLoad = on; }
API void emu_port(int p) { joyPort = p == 1 ? 1 : 2; }
API void emu_ntsc(int on) { if (!vm) { boot(); } vm->powerOff(); vm->set(on ? ModelPreset::NTSC : ModelPreset::PAL); }
API void emu_key(int nr, int down) { if (loaded) { if (down) { c64->keyboard.press(C64Key(nr)); } else { c64->keyboard.release(C64Key(nr)); } } }
API void emu_type(const char* s) { if (loaded) { typeLine(s); } }

static void pad(Joystick& j, uint32_t now, uint32_t& was) {
	if (now == was) { return; }
	uint32_t d = now ^ was;
	if (d & 1) { j.trigger(now & 1 ? GamePadAction::PRESS_FIRE : GamePadAction::RELEASE_FIRE); }
	if (d & 48) { j.trigger(now & 16 ? GamePadAction::PULL_RIGHT : now & 32 ? GamePadAction::PULL_LEFT : GamePadAction::RELEASE_X); }
	if (d & 192) { j.trigger(now & 64 ? GamePadAction::PULL_UP : now & 128 ? GamePadAction::PULL_DOWN : GamePadAction::RELEASE_Y); }
	was = now;
}
API int emu_busy(void) { return busy; }
API int emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	if (!loaded) { return 0; }
	pad(joyPort == 2 ? c64->port2.joystick : c64->port1.joystick, k1, padWas[0]);
	pad(joyPort == 2 ? c64->port1.joystick : c64->port2.joystick, k2, padWas[1]);
	++tick;
	step();
	auto loading = [] { return c64->iec.isTransferring() || (c64->datasette.getMotor() && c64->datasette.getPlayKey()); };
	busy = loading();
	if (busy && fastLoad) {                                       // дискета и кассета грузятся минутами: гоним без звука, пока хватает времени кадра
		double end = emscripten_get_now() + 12;
		while (emscripten_get_now() < end && loading()) { step(); }
		hush();
		return 0;
	}
	// Лента прочитана, бейсик снова ждёт: программу запускаем сами. Игра со своим автозапуском сюда не приходит: второго READY нет.
	if (runTape && !busy && tick % 10 == 0 && screenHas("READY.") > 1) { runTape = false; typeLine("run\n"); }
	int n = (int) c64->audioPort.stream.count();
	if (n > 4000) { n = 4000; }
	c64->audioPort.copyInterleaved(fbuf, n);
	for (int i = 0; i < n * 2; ++i) { fbuf[i] *= GAIN; }
	return resamp.run(fbuf, n, CORE_RATE * speed / outRate);
}
API int emu_width(void) { return W; }
API int emu_height(void) { return rows(); }
API double emu_aspect(void) { return pal() ? 384 * 0.9365 / 272 : 384 * 0.75 / 240; }
API double emu_fps(void) { return c64->refreshRate(); }
API uint32_t* emu_video(void) {
	const u32* s = vm->videoPort.getTexture() + top() * Tex::width + 104;
	for (int y = 0; y < rows(); ++y) { for (int x = 0; x < W; ++x) { frame[y * W + x] = s[y * Tex::width + x] | 0xFF000000u; } }
	return frame;
}
API int emu_peek(int a) { return c64->mem.ram[a & 0xFFFF]; }
// Сохранение - дискета с записанными на неё данными
API int emu_save_get(void) {
	if (!loaded || !c64->drive8.hasDisk()) { return 0; }
	try { vm->drive8.save("/save.d64"); } catch (...) { return 0; }
	readBlob("/save.d64");
	return (int) blobData.size();
}
API int emu_save_dirty(void) {
	if (!loaded || tick % 50 || !c64->drive8.hasModifiedDisk() || c64->iec.isTransferring()) { return 0; }
	int n = emu_save_get();
	uint32_t m = fingerprint(blobData.data(), n);
	if (!n || m == diskMark) { return 0; }
	diskMark = m;
	return 1;
}
API int emu_state_get(void) {
	if (!loaded) { return 0; }
	auto s = c64->takeSnapshot(Compressor::NONE);
	const u8* d = (const u8*) s->getData();
	blobData.assign(d, d + s->getSize());
	return (int) blobData.size();
}
API int emu_state_put(const uint8_t* d, size_t n) {
	if (!vm) { boot(); putRoms(); }
	try {
		if (!Snapshot::isCompatible(d, n)) { return 0; }
		vm->c64.loadSnapshot(Snapshot(d, n));
		if (!vm->isRunning()) { vm->run(); }
	} catch (...) { return 0; }
	hush(); loaded = true; runTape = false; padWas[0] = padWas[1] = 0;
	return 1;
}
