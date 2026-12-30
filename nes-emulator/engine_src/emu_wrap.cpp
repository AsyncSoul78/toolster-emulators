// Прослойка между страницей Toolster и ядром Nestopia JG (GPL-2.0-or-later). Правка ядра одна - flush.patch: отдать сохранение, не выключая приставку.
// Кнопки: A 1, B 2, Select 4, Start 8, вправо 16, влево 32, вверх 64, вниз 128. Сборка - build.sh рядом.
#include "emu_common.h"
#include <sstream>
#include <string>
#include "api/NstApiEmulator.hpp"
#include "api/NstApiMachine.hpp"
#include "api/NstApiVideo.hpp"
#include "api/NstApiSound.hpp"
#include "api/NstApiInput.hpp"
#include "api/NstApiUser.hpp"
#include "api/NstApiCartridge.hpp"
#include "api/NstApiCheats.hpp"

using namespace Nes::Api;
extern const unsigned char nst_db[]; extern const unsigned nst_db_size;

static const int W = 256, FULL_H = 240, H = 224, TOP = 8;
static Emulator* nes;
static Video::Output vout; static Sound::Output sout; static Input::Controllers ctl;
static uint32_t video[W * FULL_H], frame[W * H];
static int16_t coreAudio[4096]; static float floatAudio[8192];
static bool loaded, gunIn;
static int gunX, gunY, gunFire;
static uint32_t pads[2]; static std::string rom; static std::vector<uint8_t> sram;
static uint32_t saveMark; static int tick, console;
static Resampler rs;

static void NST_CALLBACK onFile(void*, User::File& f) {
	switch (f.GetAction()) {
		case User::File::LOAD_BATTERY: case User::File::LOAD_EEPROM: case User::File::LOAD_TURBOFILE:
			if (!sram.empty()) { f.SetContent(sram.data(), sram.size()); }
			break;
		case User::File::SAVE_BATTERY: case User::File::SAVE_EEPROM: case User::File::SAVE_TURBOFILE: {
			const void* d = 0; unsigned long n = 0;
			f.GetContent(d, n);
			if (d && n) { sram.assign((const uint8_t*) d, (const uint8_t*) d + n); }
			break;
		}
		default: break;
	}
}
static bool NST_CALLBACK lockVideo(void*, Video::Output& v) { v.pixels = video; v.pitch = W * 4; return true; }
static void NST_CALLBACK unlockVideo(void*, Video::Output&) {}
static bool NST_CALLBACK pollPad(void*, Input::Controllers::Pad& p, unsigned port) {
	typedef Input::Controllers::Pad P;
	static const unsigned map[8] = { P::A, P::B, P::SELECT, P::START, P::RIGHT, P::LEFT, P::UP, P::DOWN };
	unsigned b = 0, k = port < 2 ? pads[port] : 0;
	for (int i = 0; i < 8; ++i) { if (k >> i & 1) { b |= map[i]; } }
	p.buttons = b;
	return true;
}
static bool NST_CALLBACK pollGun(void*, Input::Controllers::Zapper& z) {
	z.fire = gunFire;
	z.x = gunX < 0 ? ~0U : gunX; z.y = gunX < 0 ? ~0U : gunY;
	return true;
}
static void boot() {
	nes = new Emulator;
	std::istringstream db(std::string((const char*) nst_db, nst_db_size));
	Cartridge::Database base(*nes);
	base.Load(db);
	base.Enable(true);
	Video::Output::lockCallback.Set(lockVideo, 0);
	Video::Output::unlockCallback.Set(unlockVideo, 0);
	User::fileIoCallback.Set(onFile, 0);
	Input::Controllers::Pad::callback.Set(pollPad, 0);
	Input::Controllers::Zapper::callback.Set(pollGun, 0);
}
static void connectInput(int gun) {
	Input in(*nes);
	in.AutoSelectAdapter();
	in.ConnectController(0, Input::PAD1);
	in.AutoSelectController(1);
	bool own = in.GetConnectedController(1) == Input::ZAPPER;
	gunIn = gun < 0 ? own : gun > 0;
	in.ConnectController(1, gunIn ? Input::ZAPPER : Input::PAD2);
}
static int start() {
	Machine m(*nes);
	std::istringstream s(rom);
	// console: 0 - решает база игр, 1 - NES, 2 - PAL, 3 - Famicom, 4 - Денди
	m.SetSystemForced(console != 0);
	Machine::FavoredSystem sys = (Machine::FavoredSystem) (console ? console - 1 : 0);
	Nes::Result r = m.Load(s, sys);
	if (NES_FAILED(r)) { return r == Nes::RESULT_ERR_MISSING_BIOS ? -3 : r == Nes::RESULT_ERR_UNSUPPORTED_MAPPER ? -2 : -1; }
	m.SetMode(console ? (((int) sys & 1) ? Machine::PAL : Machine::NTSC) : m.GetDesiredMode());
	connectInput(-1);
	m.SetRamPowerState(0);
	Video v(*nes);
	v.GetPalette().SetMode(Video::Palette::MODE_YUV);
	v.SetDecoder(Video::DECODER_CONSUMER);
	Video::RenderState st;
	st.bits.mask.r = 0xFF; st.bits.mask.g = 0xFF00; st.bits.mask.b = 0xFF0000; st.bits.count = 32;
	st.filter = Video::RenderState::FILTER_NONE; st.width = W; st.height = FULL_H;
	v.SetRenderState(st);
	Sound a(*nes);
	a.Mute(false); a.SetSampleRate(CORE_RATE); a.SetSpeed(Sound::DEFAULT_SPEED); a.SetVolume(Sound::ALL_CHANNELS, 100); a.SetFilter(true);
	m.Power(true);
	loaded = true;
	rs.clear();
	saveMark = fingerprint(sram.data(), sram.size());
	return 0;
}
static void drop() {
	if (loaded) { Machine m(*nes); m.Power(false); m.Unload(); }
	loaded = false;
}

API int emu_load(uint8_t* p, size_t n, const uint8_t* save, size_t saveSize) {
	if (!nes) { boot(); }
	drop();
	rom.assign((const char*) p, n);
	std::free(p);
	sram.assign(save, save + saveSize);
	return start();
}
API void emu_console(int c) { console = c; }
API int emu_gun(int on) { if (loaded && on >= 0) { connectInput(on); } return gunIn; }
API void emu_aim(int x, int y, int fire) { gunX = x; gunY = y + TOP; gunFire = fire; }
API void emu_unload(void) { drop(); }
API void emu_reset(void) { if (loaded) { Machine(*nes).Reset(true); } }
API int emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	if (!loaded) { return 0; }
	pads[0] = k1; pads[1] = k2;
	sout.samples[0] = coreAudio; sout.length[0] = 1600; sout.samples[1] = 0; sout.length[1] = 0;
	nes->Execute(draw ? &vout : 0, &sout, &ctl);
	int n = sout.length[0];
	for (int i = 0; i < n; ++i) { floatAudio[i * 2] = floatAudio[i * 2 + 1] = coreAudio[i] / 32768.f; }
	return rs.run(floatAudio, n, CORE_RATE * speed / outRate);
}
API int emu_width(void) { return W; }
API int emu_height(void) { return H; }
static bool pal() { return loaded && Machine(*nes).GetMode() == Machine::PAL; }
API double emu_aspect(void) { return 256.0 * (pal() ? 7375000.0 / 5320342.5 : 8.0 / 7) / 224; }
API uint32_t* emu_video(void) {
	const uint32_t* s = video + TOP * W;
	for (int i = 0; i < W * H; ++i) { frame[i] = s[i] | 0xFF000000u; }
	return frame;
}
API double emu_fps(void) { return pal() ? 50.0069789 : 60.0988139; }
API int emu_save_dirty(void) {
	if (!loaded || ++tick % 20) { return 0; }
	nes->Flush();
	uint32_t m = fingerprint(sram.data(), sram.size());
	if (m == saveMark) { return 0; }
	saveMark = m;
	return 1;
}
API int emu_save_get(void) { if (!loaded) { return 0; } nes->Flush(); blobData = sram; return (int) blobData.size(); }
API int emu_save_put(const uint8_t* d, size_t n) {
	if (!loaded) { return 0; }
	nes->Flush();
	if (sram.empty()) { return 0; }
	std::vector<uint8_t> copy(d, d + n);
	drop();
	sram = copy;
	return start() == 0;
}
API int emu_state_get(void) {
	if (!loaded) { return 0; }
	std::ostringstream o;
	if (NES_FAILED(Machine(*nes).SaveState(o, Machine::NO_COMPRESSION))) { return 0; }
	std::string s = o.str();
	blobData.assign(s.begin(), s.end());
	return (int) blobData.size();
}
API int emu_state_put(const uint8_t* d, size_t n) {
	if (!loaded) { return 0; }
	std::istringstream s(std::string((const char*) d, n));
	return !NES_FAILED(Machine(*nes).LoadState(s));
}
API void emu_cheats_clear(void) { if (nes) { Cheats(*nes).ClearCodes(); } }
// Строки через \n: Game Genie (6 или 8 букв) или AAAA:VV, AAAA?CC:VV.
API int emu_cheat_add(char* lines) {
	int ok = 0;
	for (char* l = std::strtok(lines, "\n"); l && loaded; l = std::strtok(0, "\n")) {
		Cheats ch(*nes);
		Cheats::Code c;
		unsigned a, v, k; char rest;
		if (std::sscanf(l, "%4x:%2x%c", &a, &v, &rest) == 2) { c.address = a; c.value = v; c.useCompare = false; }
		else if (std::sscanf(l, "%4x?%2x:%2x%c", &a, &k, &v, &rest) == 3) { c.address = a; c.value = v; c.compare = k; c.useCompare = true; }
		else if (NES_FAILED(ch.GameGenieDecode(l, c))) { continue; }
		if (!NES_FAILED(ch.SetCode(c))) { ++ok; }
	}
	return ok;
}
