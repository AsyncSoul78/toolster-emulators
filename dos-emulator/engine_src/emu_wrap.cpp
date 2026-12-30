// Прослойка между страницей Toolster и ядром DOSBox Pure (GPL-2.0-or-later). Ядро включено целиком: так видны его внутренние части, править его не нужно.
// DOS живёт в волокне, поэтому возвращаемые значения функций, которые ждут DOS, верить нельзя: ответ всегда берётся из emu_ret().
#include "emu_common.h"
#include <string>
std::string toolster_run;
#include "dosbox_pure_libretro.cpp"
#include <emscripten/fiber.h>
#include <map>
#include <sys/stat.h>

// ---- два волокна: страница и DOS -------------------------------------------------------------------------------------
static emscripten_fiber_t mainFiber, dosFiber;
alignas(16) static char mainAsync[128 * 1024], dosAsync[512 * 1024];
static char* dosStack; static bool inDos;
static void* (*dosFunc)(void*); static void* dosArg;
static void dosEntry(void*) { dosFunc(dosArg); for (;;) { DBP_FiberSwitch(); } }
void DBP_FiberStart(void* (*func)(void*), void* p) {
	if (!dosStack) { dosStack = (char*) aligned_alloc(16, DBP_STACK_SIZE); emscripten_fiber_init_from_current_context(&mainFiber, mainAsync, sizeof mainAsync); }
	dosFunc = func; dosArg = p;
	emscripten_fiber_init(&dosFiber, dosEntry, nullptr, dosStack, DBP_STACK_SIZE, dosAsync, sizeof dosAsync);
}
void DBP_FiberSwitch() {
	if (inDos) { inDos = false; emscripten_fiber_swap(&dosFiber, &mainFiber); }
	else { inDos = true; emscripten_fiber_swap(&mainFiber, &dosFiber); }
}

// ---- что ядро спрашивает у страницы ------------------------------------------------------------------------------------
static int ret; static std::string lastError, text;
static std::map<std::string, std::string> opts;
static bool optsDirty; static double gameRate = 70, speedNow = 1;
static const uint32_t* pic; static int picW, picH; static std::vector<uint32_t> rgba; static bool picNew;
static std::vector<float> fbuf; static Resampler resamp;
static uint32_t pads[2]; static int mouseX, mouseY, mouseAbsX, mouseAbsY, mouseBtn;
static std::vector<std::string> padText; static bool keysDown[RETROK_LAST];
static retro_keyboard_event_t keyEvent; static retro_disk_control_ext_callback disks;

static void onVideo(const void* d, unsigned w, unsigned h, size_t) { if (d) { pic = (const uint32_t*) d; picW = w; picH = h; picNew = true; } }
static size_t onSound(const int16_t* d, size_t n) { for (size_t i = 0; i < n * 2; ++i) { fbuf.push_back(d[i] / 32768.f); } return n; }
static void onPoll() {}
static int16_t onInput(unsigned port, unsigned dev, unsigned index, unsigned id) {
	if (dev == RETRO_DEVICE_JOYPAD && port < 2 && id < 16) { return pads[port] >> id & 1; }
	if (port) { return 0; }
	if (dev == RETRO_DEVICE_KEYBOARD) { return id < RETROK_LAST && keysDown[id]; }   // ядро каждый кадр сверяется и неподтверждённую клавишу отпускает
	if (dev == RETRO_DEVICE_MOUSE) {
		if (id == RETRO_DEVICE_ID_MOUSE_X) { int v = mouseX; mouseX = 0; return v; }
		if (id == RETRO_DEVICE_ID_MOUSE_Y) { int v = mouseY; mouseY = 0; return v; }
		return id == RETRO_DEVICE_ID_MOUSE_LEFT ? mouseBtn & 1 : id == RETRO_DEVICE_ID_MOUSE_RIGHT ? mouseBtn >> 1 & 1 : id == RETRO_DEVICE_ID_MOUSE_MIDDLE ? mouseBtn >> 2 & 1 : 0;
	}
	if (dev == RETRO_DEVICE_POINTER && !index) { return id == RETRO_DEVICE_ID_POINTER_X ? mouseAbsX : id == RETRO_DEVICE_ID_POINTER_Y ? mouseAbsY : 0; }
	return 0;
}
static void onLog(retro_log_level level, const char* fmt, ...) {
	char b[1200]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
	EM_ASM({ if (Module.print) { Module.print(UTF8ToString($0)); } }, b);
}
static bool onEnv(unsigned cmd, void* d) {
	switch (cmd) {
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((retro_log_callback*) d)->log = onLog; return true;
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(retro_pixel_format*) d == RETRO_PIXEL_FORMAT_XRGB8888;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char**) d = "/sys"; return true;
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char**) d = "/save"; return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		retro_variable* v = (retro_variable*) d; auto it = opts.find(v->key);
		v->value = it == opts.end() ? nullptr : it->second.c_str(); return v->value != nullptr;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool*) d = optsDirty; optsDirty = false; return true;
	case RETRO_ENVIRONMENT_SET_VARIABLES: return true;
	case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK: keyEvent = ((const retro_keyboard_callback*) d)->callback; return true;
	case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE: disks = *(const retro_disk_control_ext_callback*) d; return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE_EXT: { const retro_message_ext* m = (const retro_message_ext*) d; if (m->level == RETRO_LOG_ERROR) { lastError = m->msg; } onLog(m->level, "[сообщение] %s", m->msg); return true; }
	case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: gameRate = ((const retro_system_av_info*) d)->timing.fps; return true;
	case RETRO_ENVIRONMENT_SET_GEOMETRY: return true;
	case RETRO_ENVIRONMENT_GET_THROTTLE_STATE: {
		retro_throttle_state* t = (retro_throttle_state*) d;
		t->mode = speedNow > 1 ? RETRO_THROTTLE_FAST_FORWARD : RETRO_THROTTLE_NONE; t->rate = (float) (gameRate * speedNow); return true;
	}
	case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
		padText.assign(32, "");
		for (const retro_input_descriptor* i = (const retro_input_descriptor*) d; i->description; ++i) { if (i->device == RETRO_DEVICE_JOYPAD && i->port < 2 && i->id < 16) { padText[i->port * 16 + i->id] = i->description; } }
		return true;
	}
	return false;
}

// ---- для страницы ------------------------------------------------------------------------------------------------------
API int emu_ret(void) { return ret; }
API void emu_opt(const char* k, const char* v) { std::string& s = opts[std::string("dosbox_pure_") + k]; if (s != v) { s = v; optsDirty = true; } }
API int emu_put(const char* path, const uint8_t* p, size_t n) {   // файл в память движка: игра, сохранения
	mkdir("/game", 0777); mkdir("/save", 0777); mkdir("/sys", 0777);
	FILE* f = fopen(path, "wb"); if (!f) { return 0; }
	bool ok = fwrite(p, 1, n, f) == n; return fclose(f) == 0 && ok;
}
// run: программа внутри ("GAME.EXE", "D:\\SETUP.EXE"), пусто - показать, что есть, и ждать у меню ядра. Ответ в ret: 0 - идёт, -1 - не открылось
API void emu_load(const char* path, const char* run) {
	mkdir("/save", 0777); mkdir("/sys", 0777);
	retro_set_environment(onEnv); retro_set_video_refresh(onVideo); retro_set_audio_sample_batch(onSound); retro_set_input_poll(onPoll); retro_set_input_state(onInput);
	retro_init();
	toolster_run = run;
	retro_game_info g = { path, nullptr, 0, nullptr };
	ret = -1;
	if (!retro_load_game(&g)) { return; }
	retro_system_av_info av; retro_get_system_av_info(&av); gameRate = av.timing.fps;
	ret = lastError.empty() ? 0 : -1;
}
API void emu_frame(uint32_t k1, uint32_t k2, double outRate, double speed, int draw) {
	pads[0] = k1; pads[1] = k2; speedNow = speed; fbuf.clear();
	retro_run();
	ret = resamp.run(fbuf.data(), (int) fbuf.size() / 2, 48000 * speed / outRate);
}
API void emu_key(int code, int down) { if (code < 0 || code >= RETROK_LAST) { return; } keysDown[code] = down; if (keyEvent) { keyEvent(down, code, 0, 0); } }
API void emu_mouse(int dx, int dy, int ax, int ay, int buttons) { mouseX += dx; mouseY += dy; mouseAbsX = ax; mouseAbsY = ay; mouseBtn = buttons; }
API int emu_width(void) { return picW; }
API int emu_height(void) { return picH; }
API double emu_aspect(void) { return dbp_buffers[buffer_active].ratio > 0 ? dbp_buffers[buffer_active].ratio : 4.0 / 3; }
API double emu_fps(void) { return gameRate; }
API uint32_t* emu_video(void) {
	size_t n = (size_t) picW * picH; rgba.resize(n ? n : 1);
	for (size_t i = 0; i < n; ++i) { uint32_t c = pic[i]; rgba[i] = 0xFF000000u | (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16; }
	return rgba.data();
}
API int emu_running(void) { return dbp_state == DBPSTATE_EXITED || dbp_state == DBPSTATE_SHUTDOWN ? -1 : dbp_game_running ? 1 : 0; }
API int emu_cycles(void) { return CPU_CycleMax; }
API int emu_graphics(void) { return CurMode && CurMode->type != M_TEXT; }
API int emu_mouse_used(void) { return DBP_UseDirectMouse(); }
API const char* emu_error(void) { return lastError.c_str(); }
extern const char* RunningProgram;
API const char* emu_program(void) { return RunningProgram; }
// Имена кнопок пульта, как их понимает игра: 32 строки через перевод строки
API const char* emu_pad_text(void) { text.clear(); for (const std::string& s : padText) { text += s; text += '\n'; } return text.c_str(); }
// Программы на дисках: "C:\\GAME\\GAME.EXE<TAB>размер" построчно; последними - образы дисков "*номер<TAB>имя<TAB>вставлен"
API const char* emu_list(void) {
	text.clear();
	struct Local { static void each(const char* path, bool dir, Bit32u size, Bit16u, Bit16u, Bit8u, Bitu drive) {
		const char* e = strrchr(path, '.');
		if (dir || !e || (strcasecmp(e, ".EXE") && strcasecmp(e, ".COM") && strcasecmp(e, ".BAT"))) { return; }
		text += (char) ('A' + drive); text += ":\\"; text += path; text += '\t'; text += std::to_string(size); text += '\n';
	} };
	static const int order[] = { 'C', 'D', 'A' };
	for (int d : order) { if (Drives[d - 'A']) { DriveFileIterator(Drives[d - 'A'], Local::each, d - 'A', 4000); } }
	for (size_t i = 0; i < dbp_images.size(); ++i) { text += '*'; text += std::to_string(i); text += '\t'; text += DBP_Image_Label(dbp_images[i]); text += dbp_images[i].mounted ? "\t1\n" : "\t0\n"; }
	return text.c_str();
}
// Что запустилось бы само: DOS.YML в архиве или прошлый выбор
API const char* emu_auto(void) { text = DBP_Run::startup.mode == DBP_Run::RUN_EXEC ? DBP_Run::startup.exec : DBP_Run::autoboot.use ? DBP_Run::autoboot.startup.exec : ""; return text.c_str(); }
API void emu_image(int i) { if (disks.set_eject_state) { disks.set_eject_state(true); disks.set_image_index(i); disks.set_eject_state(false); } ret = 1; }

API void emu_state_get(void) {                                     // момент: ret - размер, байты в emu_blob
	ret = 0; std::vector<uint8_t>().swap(blobData);
	size_t n = retro_serialize_size(); if (!n) { return; }
	blobData.resize(n);
	if (!retro_serialize(blobData.data(), n)) { std::vector<uint8_t>().swap(blobData); return; }
	ret = (int) n;
}
API void emu_state_put(const uint8_t* p, size_t n) { ret = retro_unserialize(p, n) ? 1 : 0; resamp.clear(); }
// Файлы, которые игра записала на диск C: ядро держит их архивом. ret - размер, 0 - ничего не записано
void DBP_FlushSave(DOS_Drive* drive);
API void emu_save_get(void) {
	if (dbp_state == DBPSTATE_RUNNING && Drives['C' - 'A']) { DBP_FlushSave(Drives['C' - 'A']); }
	ret = 0; std::vector<uint8_t>().swap(blobData);
	std::string dir = "/save/";
	FILE* f = fopen((dir + dbp_content_name + ".pure.zip").c_str(), "rb"); if (!f) { return; }
	fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); blobData.resize(n);
	ret = fread(blobData.data(), 1, n, f) == (size_t) n ? (int) n : 0; fclose(f);
}
API int emu_save_time(void) { struct stat s; return stat(("/save/" + dbp_content_name + ".pure.zip").c_str(), &s) ? 0 : (int) (s.st_size ^ (int) (s.st_mtim.tv_nsec >> 10) ^ (int) s.st_mtim.tv_sec); }
API void emu_unload(void) { retro_unload_game(); ret = 1; }
