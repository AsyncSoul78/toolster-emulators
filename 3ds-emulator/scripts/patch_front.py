# Правки прослойки emu_web.cpp: ввод текста с клавиатуры страницы, свои папки. Повторный запуск безопасен.
import sys
from pathlib import Path
f = Path(sys.argv[1]) / 'emu_web.cpp'
t = f.read_text(encoding='utf-8')


def sub(old, new, all=False):
    global t
    if new in t and not all:
        return
    if old not in t:
        raise SystemExit(f'нет: {old[:70]!r}')
    t = t.replace(old, new)


if '/gaemboy/3ds' in t:
    t = t.replace('{"/gaemboy", "/gaemboy/3ds", "/gaemboy/3ds/system", "/gaemboy/3ds/saves"}', '{"/console", "/console/system", "/console/saves"}').replace('/gaemboy/3ds/', '/console/')
sub('#include "core/frontend/camera/factory.h"\n', '#include "core/frontend/applets/swkbd.h"\n#include "core/frontend/camera/factory.h"\n')
sub('void SetMessage(const char* msg) {', '''// Text entry: the page shows its own field and answers through gb3ds_keyboard().
EM_JS(void, gb3ds_ask_text, (const char* hint, int max, int multi, const char* buttons, const char* error), {
    self.postMessage({
        type: 'keyboard',
        hint: UTF8ToString(hint),
        max: max,
        multiline: !!multi,
        buttons: UTF8ToString(buttons).split("\\n"),
        error: UTF8ToString(error)
    });
});

class WebKeyboard final : public Frontend::SoftwareKeyboard {
public:
    void Execute(const Frontend::KeyboardConfig& config_) override {
        SoftwareKeyboard::Execute(config_);
        Ask("");
    }
    void ShowError(const std::string& error) override {
        Ask(error);
    }
    int Answer(const std::string& text, int button) {
        return static_cast<int>(Finalize(text, static_cast<u8>(button)));
    }

private:
    void Ask(const std::string& error) {
        std::string buttons;
        for (const auto& b : config.button_text) buttons += b + "\\n";
        gb3ds_ask_text(config.hint_text.c_str(), config.max_text_length, config.multiline_mode,
                       (std::to_string(static_cast<int>(config.button_config)) + "\\n" + buttons).c_str(),
                       error.c_str());
    }
};
std::shared_ptr<WebKeyboard> g_keyboard;

void SetMessage(const char* msg) {''')
sub('// Canvas size and the place of both screens', '''// The text typed on the page; 0 = accepted, otherwise the console's rule that refused it.
EMSCRIPTEN_KEEPALIVE int gb3ds_keyboard(const char* text, int button) {
    return g_keyboard ? g_keyboard->Answer(text ? text : "", button) : -1;
}

// Canvas size and the place of both screens''')
sub('    retro_init();\n', '''    retro_init();
    g_keyboard = std::make_shared<WebKeyboard>();
    Core::System::GetInstance().RegisterSoftwareKeyboard(g_keyboard);
''')
f.write_text(t, encoding='utf-8', newline='\n')
# Папка карты памяти назначается ДО первого обращения к файлам: позже движок её уже не меняет, и сохранения уходили мимо.
t = f.read_text(encoding='utf-8')
if 'FileUtil::SetUserPath("/console/saves/Azahar/")' not in t:
    a = '    bool use_sw = false;\n    bool io_selftest = false;\n'
    assert t.count(a) == 1
    t = t.replace(a, '    mkdir("/console/saves/Azahar", 0755);\n    FileUtil::SetUserPath("/console/saves/Azahar/");\n' + a)
    f.write_text(t, encoding='utf-8', newline='\n')
