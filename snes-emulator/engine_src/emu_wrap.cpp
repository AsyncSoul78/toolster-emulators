// Прослойка между страницей Toolster и ядром bsnes-jg (GPL-3.0, ядро не изменено). Сборка - build.sh рядом.
// Кнопки: A 1, B 2, Select 4, Start 8, вправо 16, влево 32, вверх 64, вниз 128, R 256, L 512, X 1024, Y 2048.
#include "emu_common.h"
#include <istream>
#include <string>
#include "bsnes.hpp"

static uint32_t video[512 * 512], frame[512 * 480];
static float coreAudio[8192];
static int coreSamples, picW = 256, picH = 224;
static bool loaded;
static uint32_t pads[2];
static std::vector<uint8_t> rom, sram, stateBuf;
static uint32_t saveMark; static int tick;
static Resampler rs;

static bool openFile(void*, std::string name, std::vector<uint8_t>& v) {
	if (name == "save.ram" && !sram.empty()) { v = sram; return true; }
	return false;
}
static bool openMsu(void*, std::string, std::istream**) { return false; }
static void writeFile(void*, std::string name, const uint8_t* d, unsigned n) { if (name == "save.ram") { sram.assign(d, d + n); } }
static void logLine(void*, int, std::string&) {}
static bool loadRom(void*, unsigned id) {
	if (id != Bsnes::GameType::SuperFamicom || rom.size() < 0x8000) { return false; }
	Bsnes::setRomSuperFamicom(rom);
	return true;
}
static void onAudio(const void*, size_t n) { coreSamples = (int) n; }
static void onVideo(const void*, unsigned w, unsigned h, unsigned pitch) {
	int k = h / 240, top = 8 * k;
	picH = h - 16 * k;
	// Ядро всегда отдаёт 512 точек в строке. Двойная ширина нужна редким играм: у остальных соседние точки равны, отдаём 256.
	bool wide = false;
	for (int y = 0; y < picH && !wide; ++y) {
		const uint32_t* s = video + (y + top) * pitch;
		uint32_t diff = 0;
		for (unsigned x = 0; x < w; x += 2) { diff |= s[x] ^ s[x + 1]; }
		wide = diff != 0;
	}
	if (!wide && w == 512) {
		picW = 256;
		for (int y = 0; y < picH; ++y) {
			const uint32_t* s = video + (y + top) * pitch;
			uint32_t* d = frame + y * 256;
			for (int x = 0; x < 256; ++x) { uint32_t c = s[x * 2]; d[x] = 0xFF000000u | (c & 0xFF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16); }
		}
		return;
	}
	picW = w;
	for (int y = 0; y < picH; ++y) {
		const uint32_t* s = video + (y + top) * pitch;
		uint32_t* d = frame + y * picW;
		for (int x = 0; x < picW; ++x) { uint32_t c = s[x]; d[x] = 0xFF000000u | (c & 0xFF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16); }
	}
}
static int poll(const void*, unsigned port, unsigned) {
	if (port > 1) { return 0; }
	using namespace Bsnes::Input;
	static const unsigned map[12] = { Gamepad::A, Gamepad::B, Gamepad::Select, Gamepad::Start, Gamepad::Right, Gamepad::Left, Gamepad::Up, Gamepad::Down, Gamepad::R, Gamepad::L, Gamepad::X, Gamepad::Y };
	int b = 0;
	for (int i = 0; i < 12; ++i) { if (pads[port] >> i & 1) { b |= map[i]; } }
	return b;
}
static void drop() { if (loaded) { Bsnes::unload(); } loaded = false; }
static void grabSave() { sram.clear(); Bsnes::save(); }
static uint32_t mark() { auto m = Bsnes::getMemoryRaw(Bsnes::Memory::CartRAM); return m.first ? fingerprint((const uint8_t*) m.first, m.second) : 0; }

static bool start() {
	Bsnes::setOpenFileCallback(nullptr, openFile);
	Bsnes::setOpenMsuCallback(nullptr, openMsu);
	Bsnes::setLogCallback(nullptr, logLine);
	Bsnes::setRomLoadCallback(nullptr, loadRom);
	Bsnes::setWriteCallback(nullptr, writeFile);
	Bsnes::setCoprocDelayedSync(true);
	Bsnes::setCoprocPreferHLE(true);
	Bsnes::setHotfixes(true);
	Bsnes::setVideoColourParams(100, 100, 120);
	Bsnes::setSpcInterpolation(0);
	Bsnes::setDIPSwitches(3);
	if (!Bsnes::load()) { return false; }
	loaded = true;
	Bsnes::power();
	Bsnes::setVideoSpec({ video, nullptr, onVideo });
	Bsnes::setAudioSpec({ double(CORE_RATE), 0, coreAudio, nullptr, onAudio });
	Bsnes::setInputSpec({ 0, Bsnes::Input::Device::Gamepad, nullptr, poll });
	Bsnes::setInputSpec({ 1, Bsnes::Input::Device::Gamepad, nullptr, poll });
	rs.clear();
	saveMark = mark();
	return true;
}

API int emu_load(uint8_t* p, size_t n, const uint8_t* save, size_t saveSize) {
	drop();
	size_t skip = (n & 0x7fff) == 512 ? 512 : 0;      // заголовок копира
	rom.assign(p + skip, p + n);
	std::free(p);
	sram.assign(save, save + saveSize);
	return start() ? 0 : -1;
}
API void emu_unload(void) { drop(); }
API void emu_reset(void) { if (loaded) { Bsnes::reset(); } }
API int emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	if (!loaded) { return 0; }
	(void) draw;
	pads[0] = k1; pads[1] = k2; coreSamples = 0;
	Bsnes::run();
	return rs.run(coreAudio, coreSamples / 2, CORE_RATE * speed / outRate);
}
API int emu_width(void) { return picW; }
API int emu_height(void) { return picH; }
API double emu_aspect(void) { return 256.0 * (Bsnes::getRegion() == Bsnes::Region::PAL ? 7375000.0 / 5320342.5 : 8.0 / 7) / 224; }
API uint32_t* emu_video(void) { return frame; }
API double emu_fps(void) { return Bsnes::getRegion() == Bsnes::Region::PAL ? 50.0069789 : 60.0988139; }
API int emu_save_dirty(void) {
	if (!loaded || ++tick % 20) { return 0; }
	uint32_t m = mark();
	if (m == saveMark) { return 0; }
	saveMark = m;
	return 1;
}
API int emu_save_get(void) { if (!loaded) { return 0; } grabSave(); blobData = sram; return (int) blobData.size(); }
API int emu_save_put(const uint8_t* d, size_t n) {
	if (!loaded) { return 0; }
	auto m = Bsnes::getMemoryRaw(Bsnes::Memory::CartRAM);
	if (!m.first || !m.second || n < 512) { return 0; }
	drop();
	sram.assign(d, d + n);
	return start();
}
API int emu_state_get(void) {
	if (!loaded) { return 0; }
	stateBuf.resize(Bsnes::serializeSize() + 65536);
	unsigned n = Bsnes::serialize(stateBuf.data());
	blobData.assign(stateBuf.begin(), stateBuf.begin() + n);
	return (int) n;
}
API int emu_state_put(const uint8_t* d, size_t n) { return loaded && Bsnes::unserialize(d, (unsigned) n); }
API void emu_cheats_clear(void) { if (loaded) { Bsnes::cheatsClear(); } }
// Строки через \n: Game Genie XXXX-XXXX или Pro Action Replay XXXXXXXX.
API int emu_cheat_add(char* lines) {
	int ok = 0;
	for (char* l = std::strtok(lines, "\n"); l && loaded; l = std::strtok(nullptr, "\n")) {
		std::string s(l);
		bool gg = s.size() == 9 && s[4] == '-', par = s.size() == 8;
		for (size_t i = 0; i < s.size(); ++i) { if (!(gg && i == 4) && !std::isxdigit((unsigned char) s[i])) { gg = par = false; } }
		if (gg || par) { Bsnes::cheatsSetCheat(s); ++ok; }
	}
	return ok;
}
