// Тонкая прослойка между страницей Toolster и ядром melonDS (правка ядра - patches/speed.patch). GPL-3.0-or-later.
// Собирается build.sh рядом. Всё общение со страницей - через функции emu_*. Без потоков, без файлов, без сети.
#include <emscripten.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <optional>
#include <string>
#include "Args.h"
#include "NDS.h"
#include "NDSCart.h"
#include "GPU.h"
#include "GPU_Soft.h"
#include "Platform.h"
#include "Savestate.h"
#include "SPI.h"
#include "SPI_Firmware.h"
#include "RTC.h"
#include "WasmJit.h"

using namespace melonDS;

static constexpr int W = 256, H = 192;
static constexpr int AUDIO_CAP = 8192;
static constexpr u32 STATE_START = 12 * 1024 * 1024;

static std::unique_ptr<NDS> nds;
static u32 frame[W * H * 2];
static s16 audio[AUDIO_CAP * 2];
static double audioRate;
static int saveDirty, stopped, micBlow, rumble;
static void* blob;
static size_t blobSize;
static std::string title;
static std::unique_ptr<u8[]> plainStart;     // начало кода домашней программы, см. boot()

static void setBlob(const void* data, size_t size) {
    free(blob);
    blob = nullptr;
    blobSize = 0;
    if (data && size) {
        blob = malloc(size);
        memcpy(blob, data, size);
        blobSize = size;
    }
}

// ---------------------------------------------------------------- то, что ядро просит у программы
namespace melonDS::Platform {
void SignalStop(StopReason, void*) { stopped = 1; }
std::string GetLocalFilePath(const std::string& f) { return f; }
FileHandle* OpenFile(const std::string&, FileMode) { return nullptr; }
FileHandle* OpenLocalFile(const std::string&, FileMode) { return nullptr; }
bool FileExists(const std::string&) { return false; }
bool LocalFileExists(const std::string&) { return false; }
bool CheckFileWritable(const std::string&) { return false; }
bool CheckLocalFileWritable(const std::string&) { return false; }
bool CloseFile(FileHandle*) { return true; }
bool IsEndOfFile(FileHandle*) { return true; }
bool FileReadLine(char*, int, FileHandle*) { return false; }
u64 FilePosition(FileHandle*) { return 0; }
bool FileSeek(FileHandle*, s64, FileSeekOrigin) { return false; }
void FileRewind(FileHandle*) {}
u64 FileRead(void*, u64, u64, FileHandle*) { return 0; }
bool FileFlush(FileHandle*) { return false; }
u64 FileWrite(const void*, u64, u64, FileHandle*) { return 0; }
u64 FileWriteFormatted(FileHandle*, const char*, ...) { return 0; }
u64 FileLength(FileHandle*) { return 0; }
void Log(LogLevel, const char*, ...) {}
Thread* Thread_Create(std::function<void()>) { return nullptr; }
void Thread_Free(Thread*) {}
void Thread_Wait(Thread*) {}
Semaphore* Semaphore_Create() { return nullptr; }
void Semaphore_Free(Semaphore*) {}
void Semaphore_Reset(Semaphore*) {}
void Semaphore_Wait(Semaphore*) {}
bool Semaphore_TryWait(Semaphore*, int) { return true; }
void Semaphore_Post(Semaphore*, int) {}
Mutex* Mutex_Create() { return nullptr; }
void Mutex_Free(Mutex*) {}
void Mutex_Lock(Mutex*) {}
void Mutex_Unlock(Mutex*) {}
bool Mutex_TryLock(Mutex*) { return true; }
void Sleep(u64) {}
u64 GetMSCount() { return (u64) emscripten_get_now(); }
u64 GetUSCount() { return (u64) (emscripten_get_now() * 1000); }
void WriteNDSSave(const u8*, u32, u32, u32, void*) { saveDirty = 1; }
void WriteGBASave(const u8*, u32, u32, u32, void*) {}
void WriteFirmware(const Firmware&, u32, u32, void*) {}
void WriteDateTime(int, int, int, int, int, int, void*) {}
void MP_Begin(void*) {}
void MP_End(void*) {}
int MP_SendPacket(u8*, int, u64, void*) { return 0; }
int MP_RecvPacket(u8*, u64*, void*) { return 0; }
int MP_SendCmd(u8*, int, u64, void*) { return 0; }
int MP_SendReply(u8*, int, u64, u16, void*) { return 0; }
int MP_SendAck(u8*, int, u64, void*) { return 0; }
int MP_RecvHostPacket(u8*, u64*, void*) { return 0; }
u16 MP_RecvReplies(u8*, u64, u16, void*) { return 0; }
int Net_SendPacket(u8*, int, void*) { return 0; }
int Net_RecvPacket(u8*, void*) { return 0; }
void Camera_Start(int, void*) {}
void Camera_Stop(int, void*) {}
void Camera_CaptureFrame(int, u32*, int, int, bool, void*) {}
void Mic_Start(void*) {}
void Mic_Stop(void*) {}
// «Подуть в микрофон»: шум, пока кнопка нажата. Настоящий микрофон странице не нужен.
int Mic_ReadInput(s16* data, int maxlength, void*) {
    static u32 seed = 0x2F6E2B1;
    for (int i = 0; i < maxlength; i++) {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        data[i] = micBlow ? (s16) ((int) (seed & 0x7FFF) - 0x4000) : 0;
    }
    return maxlength;
}
AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder*) {}
bool AAC_Configure(AACDecoder*, int, int) { return false; }
bool AAC_DecodeFrame(AACDecoder*, const void*, int, void*, int) { return false; }
bool Addon_KeyDown(KeyType, void*) { return false; }
void Addon_RumbleStart(u32 len, void*) { rumble = (int) len; }
void Addon_RumbleStop(void*) {}
float Addon_MotionQuery(MotionQueryType, void*) { return 0; }
DynamicLibrary* DynamicLibrary_Load(const char*) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary*) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary*, const char*) { return nullptr; }
}

// Обычный программный рендер, который умеет пропустить кадр. Захват экрана (игры с 3D на обоих экранах) рисуется всегда.
class WebRenderer : public SoftRenderer {
public:
    explicit WebRenderer(melonDS::NDS& n) : SoftRenderer(n) {}
    bool skip = false;          // этот кадр не рисуем
    bool lazy = false;          // устройство не успевает: 3D считаем, только когда кадр точно понадобился
    void DrawScanline(u32 line) override {
        if (line == 0) { lineSkip = skip && !GPU.CaptureEnable; if (!lineSkip) { draw3D(); } }
        if (!lineSkip) { SoftRenderer::DrawScanline(line); }
    }
    void DrawSprites(u32 line) override {
        if (line == 0 || !lineSkip) { SoftRenderer::DrawSprites(line); }
    }
    void Start3DRendering() override {
        if (pending) { lost = true; }      // прошлый кадр 3D так и не понадобился
        pending = true;
        if (!lazy) { draw3D(); }
    }
    void Reset() override { pending = lost = lineSkip = false; SoftRenderer::Reset(); }
private:
    bool pending = false, lost = false, lineSkip = false;
    void draw3D() {
        if (!pending) { return; }
        pending = false;
        if (lost) { GPU.GPU3D.RenderFrameIdentical = false; lost = false; }     // «такой же, как прошлый» - но прошлого у нас нет
        Rend3D->RenderFrame();
    }
};
static WebRenderer* web = nullptr;

static void setClock() {
    time_t now = time(nullptr);
    tm* t = localtime(&now);
    nds->RTC.SetDateTime(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
}

static void boot() {
    nds->Reset();
    setClock();
    if (nds->NeedsDirectBoot()) { nds->SetupDirectBoot("game.nds"); }
    // Ядро считает начало кода по адресу 0x4000 зашифрованным. У домашних программ оно открытое: кладём как есть.
    if (plainStart) {
        u32 to = nds->NDSCartSlot.GetCart()->GetHeader().ARM9RAMAddress;
        for (u32 i = 0; i < 0x800; i += 4) { nds->ARM9Write32(to + i, *(u32*) &plainStart[i]); }
    }
    nds->Start();
    stopped = 0;
}

extern "C" {

// Память игры: страница пишет ROM сюда и отдаёт указатель в emu_load.
EMSCRIPTEN_KEEPALIVE u8* emu_alloc(size_t size) { return new (std::nothrow) u8[size]; }

// lang: язык консоли (0 яп., 1 англ., 2 фр., 3 нем., 4 ит., 5 исп.). romPtr после вызова принадлежит движку.
EMSCRIPTEN_KEEPALIVE int emu_load(u8* romPtr, size_t romSize, const u8* savePtr, size_t saveSize, int lang) {
    std::unique_ptr<u8[]> rom(romPtr);
    nds.reset();
    saveDirty = stopped = 0;
    title.clear();
    plainStart.reset();
    if (romSize < 0x1000) { return -1; }
    if (rom[0x12] == 3) { return -3; }                       // только для DSi: нужна её прошивка
    u32 start = *(u32*) &rom[0x20];
    if (start >= 0x4000 && start < 0x8000 && start + 0x800 <= romSize && *(u32*) &rom[start] != 0xE7FFDEFF) {
        // Зашифрованные байты случайны: есть почти все 256 значений, а команд ARM с кодом 0xE - одна из шестнадцати.
        bool seen[256] = {};
        int kinds = 0, arm = 0;
        for (int i = 0; i < 0x800; i++) {
            u8 b = rom[start + i];
            kinds += !seen[b];
            seen[b] = true;
            arm += (i & 3) == 3 && (b >> 4) == 0xE;
        }
        bool home = kinds < 240 || arm > 128;
        if (!home) { return -2; }                            // копия с зашифрованным началом: ключа у нас нет
        plainStart = std::make_unique<u8[]>(0x800);
        memcpy(plainStart.get(), &rom[start], 0x800);
    }
    auto cart = NDSCart::ParseROM(std::move(rom), romSize, nullptr);
    if (!cart) { return -1; }
    char name[13] = {};
    memcpy(name, cart->GetHeader().GameTitle, 12);
    title = name;

    NDSArgs args;
    args.JIT = std::nullopt;
    Firmware fw(0);
    auto& user = fw.GetEffectiveUserData();
    user.Settings &= ~Firmware::Language::Reserved;
    user.Settings |= (Firmware::Language) lang;
    // Имя владельца приставки: его показывают игры.
    static const char16_t owner[] = u"Player";
    memset(user.Nickname, 0, sizeof(user.Nickname));
    memcpy(user.Nickname, owner, 6 * 2);
    user.NameLength = 6;
    memset(user.Message, 0, sizeof(user.Message));
    user.MessageLength = 0;
    fw.UpdateChecksums();
    args.Firmware = std::move(fw);
    nds = std::make_unique<NDS>(std::move(args), nullptr);
    auto renderer = std::make_unique<WebRenderer>(*nds);
    web = renderer.get();
    nds->GPU.SetRenderer(std::move(renderer));
    nds->SetNDSCart(std::move(cart));
    if (saveSize) { nds->SetNDSSave(savePtr, saveSize); }
    audioRate = 0;
    boot();
    saveDirty = 0;
    return 1;
}

EMSCRIPTEN_KEEPALIVE void emu_unload() { nds.reset(); }
EMSCRIPTEN_KEEPALIVE void emu_reset() { if (nds) { boot(); } }

// Один кадр. keys: биты 0-9 A B Select Start Right Left Up Down R L, 10 X, 11 Y; 1 = нажата.
// touchX < 0 - стилуса нет. draw: 1 - рисовать, 0 - пропустить картинку, 2 - рисовать, но следующий кадр может быть пропущен.
EMSCRIPTEN_KEEPALIVE int emu_frame(u32 keys, int touchX, int touchY, double outRate, double speed, int draw) {
    if (!nds || stopped) { return 0; }
    web->skip = !draw;
    web->lazy = draw != 1;
    double rate = outRate / speed;
    if (audioRate == 0 || fabs(audioRate - rate) > rate * 0.05) {
        audioRate = rate;
        nds->SPU.SetOutputSampleRate(rate);
        nds->SPU.SetOutputSkew(1.0);
    } else {
        nds->SPU.SetOutputSkew(audioRate / rate);     // мелкая подстройка без сброса очереди
    }
    nds->SetKeyMask(~keys & 0xFFF);
    if (touchX >= 0) { nds->TouchScreen(touchX, touchY); } else { nds->ReleaseScreen(); }
    nds->RunFrame();
    WasmJit::Compile(6);        // горячий код игры - в wasm, не дольше 6 мс за кадр
    return nds->SPU.ReadOutput(audio, AUDIO_CAP);
}

// Для проверок: on - пользоваться ли переводом, exact - останавливаться там же, где интерпретатор, idle - пропускать ли холостые циклы.
EMSCRIPTEN_KEEPALIVE void emu_jit(int on, int exact, int idle) { WasmJit::Enabled = on; WasmJit::Exact = exact; WasmJit::NoIdle = !idle; }
EMSCRIPTEN_KEEPALIVE void emu_jit_mask(u32 t, u32 a) { WasmJit::SkipT = t; WasmJit::SkipA = a; }
EMSCRIPTEN_KEEPALIVE u32* emu_jit_stats() { static u32 s[8]; WasmJit::Stats(s); return s; }

EMSCRIPTEN_KEEPALIVE int emu_stopped() { return stopped; }
EMSCRIPTEN_KEEPALIVE void emu_blow(int on) { micBlow = on; }
EMSCRIPTEN_KEEPALIVE void emu_lid(int closed) { if (nds) { nds->SetLidClosed(closed); } }
EMSCRIPTEN_KEEPALIVE s16* emu_audio() { return audio; }

// Оба экрана подряд, RGBA: верхний, затем нижний.
EMSCRIPTEN_KEEPALIVE u32* emu_video() {
    void *top = nullptr, *bottom = nullptr;
    if (nds && nds->GPU.GetFramebuffers(&top, &bottom) && top && bottom) {
        const u32* src[2] = { (const u32*) top, (const u32*) bottom };
        for (int s = 0; s < 2; s++) {
            u32* dst = frame + s * W * H;
            for (int i = 0; i < W * H; i++) {
                u32 c = src[s][i];
                dst[i] = 0xFF000000 | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
            }
        }
    }
    return frame;
}

EMSCRIPTEN_KEEPALIVE double emu_fps() { return 33513982.0 / (355.0 * 6 * 263); }
EMSCRIPTEN_KEEPALIVE int emu_save_dirty() { int d = saveDirty; saveDirty = 0; return d; }
EMSCRIPTEN_KEEPALIVE void* emu_blob() { return blob; }
EMSCRIPTEN_KEEPALIVE int emu_blob_size() { return (int) blobSize; }
EMSCRIPTEN_KEEPALIVE void emu_blob_free() { setBlob(nullptr, 0); }

EMSCRIPTEN_KEEPALIVE int emu_save_get() {
    if (!nds) { return 0; }
    setBlob(nds->GetNDSSave(), nds->GetNDSSaveLength());
    return (int) blobSize;
}

EMSCRIPTEN_KEEPALIVE int emu_save_put(const u8* data, size_t size) {
    if (!nds || !nds->GetNDSSaveLength()) { return 0; }
    nds->SetNDSSave(data, size);
    boot();
    return 1;
}

// Снимок состояния. Файлы несовместимы с настольной программой: у движка свой формат версии 14.
EMSCRIPTEN_KEEPALIVE int emu_state_get() {
    if (!nds) { return 0; }
    Savestate st(STATE_START);
    if (st.Error || !nds->DoSavestate(&st) || st.Error) { return 0; }
    setBlob(st.Buffer(), st.Length());
    return (int) blobSize;
}

EMSCRIPTEN_KEEPALIVE int emu_state_put(u8* data, size_t size) {
    if (!nds) { return 0; }
    Savestate st(data, size, false);
    if (st.Error || !nds->DoSavestate(&st) || st.Error) { return 0; }
    stopped = 0;
    saveDirty = 1;
    return 1;
}

EMSCRIPTEN_KEEPALIVE void emu_cheats_clear() { if (nds) { nds->AREngine.Cheats.clear(); } }

// Код Action Replay: строки XXXXXXXX YYYYYYYY. Возвращает число принятых строк, 0 - код не подошёл.
EMSCRIPTEN_KEEPALIVE int emu_cheat_add(const char* text) {
    if (!nds) { return 0; }
    std::vector<u32> code;
    u32 value = 0;
    int digits = 0;
    for (const char* p = text; ; p++) {
        int d = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10 : -1;
        if (d >= 0) {
            value = (value << 4) | d;
            if (++digits == 8) { code.push_back(value); value = 0; digits = 0; }
        } else if (*p && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') { return 0; }
        else if (digits) { return 0; }
        if (!*p) { break; }
    }
    if (code.empty() || (code.size() & 1)) { return 0; }
    ARCode ar { nullptr, "", "", true, code };
    nds->AREngine.Cheats.push_back(ar);
    return (int) code.size() / 2;
}

EMSCRIPTEN_KEEPALIVE const char* emu_title() { return title.c_str(); }

}
