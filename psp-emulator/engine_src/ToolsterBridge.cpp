// Bridge between the web page and PPSSPP: buttons, stick, save states, speed, volume, "game has ended".
// Part of toolster-emulators, GPL-3.0-or-later. Everything here runs on the browser main thread.
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <algorithm>
#include <string>

#include "Core/Config.h"
#include "Core/CoreParameter.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/SaveState.h"
#include "Core/System.h"

int g_tlsSpeed = 1;          // both are read by the main loop in SDLMain.cpp
bool g_tlsPaused = false;

EM_JS(void, tls_answer, (int id, int ok), {
	if (Module["tlsAnswer"]) { Module["tlsAnswer"](id, ok); }
});

static bool Running() {
	return GetUIState() == UISTATE_INGAME && PSP_IsInited();
}

static void Answer(int id, SaveState::Status status) {
	tls_answer(id, status == SaveState::Status::FAILURE ? 0 : 1);
}

extern "C" {

// 0 menu, 1 pause menu, 2 in game, 3 exit, 4 exception (GlobalUIState).
EMSCRIPTEN_KEEPALIVE int tls_state() { return (int)GetUIState(); }

// buttons: CTRL_* bits held right now. x, y: left stick, -1..1, y up.
EMSCRIPTEN_KEEPALIVE void tls_pad(unsigned buttons, float x, float y) {
	if (!Running()) return;
	const unsigned all = CTRL_SQUARE | CTRL_TRIANGLE | CTRL_CIRCLE | CTRL_CROSS | CTRL_UP | CTRL_DOWN | CTRL_LEFT | CTRL_RIGHT |
		CTRL_START | CTRL_SELECT | CTRL_LTRIGGER | CTRL_RTRIGGER;
	__CtrlUpdateButtons(buttons & all, all & ~buttons);
	__CtrlSetAnalogXY(CTRL_STICK_LEFT, x, y);
}

EMSCRIPTEN_KEEPALIVE void tls_pause(int on) { g_tlsPaused = on != 0; }

EMSCRIPTEN_KEEPALIVE int tls_save(const char *path, int id) {
	if (!Running()) return 0;
	SaveState::Save(Path(std::string(path)), -1, [id](SaveState::Status s, std::string_view) { Answer(id, s); });
	return 1;
}

EMSCRIPTEN_KEEPALIVE int tls_load(const char *path, int id) {
	if (!Running()) return 0;
	SaveState::Load(Path(std::string(path)), -1, [id](SaveState::Status s, std::string_view) { Answer(id, s); });
	return 1;
}

EMSCRIPTEN_KEEPALIVE void tls_speed(int times) {
	g_tlsSpeed = std::clamp(times, 1, 4);
	g_Config.iFpsLimit1 = 60 * g_tlsSpeed;
	PSP_CoreParameter().fpsLimit = g_tlsSpeed == 1 ? FPSLimit::NORMAL : FPSLimit::CUSTOM1;
}

// 0..100
EMSCRIPTEN_KEEPALIVE void tls_volume(int v) { g_Config.iGameVolume = std::clamp(v, 0, 100); }

}
#endif
