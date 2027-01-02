# Свободная раскладка двух экранов: страница сама задаёт размер холста и место каждого экрана (emu_view в emu_web.cpp).
import sys
from pathlib import Path
root = Path(sys.argv[1]); here = Path(sys.argv[2])


def sub(path, old, new):
    t = path.read_text(encoding='utf-8')
    if new in t:
        return
    if t.count(old) != 1:
        raise SystemExit(f'{path}: {t.count(old)} x {old[:60]!r}')
    path.write_text(t.replace(old, new), encoding='utf-8', newline='\n')


w = root / 'src/citra_libretro/emu_window/libretro_window.cpp'
sub(w, 'LayoutGeometry ComputeLayoutGeometry() {\n', '''#ifdef __EMSCRIPTEN__
// Set by the page between frames: canvas size, rectangles of both screens, picture scale.
WebView g_web_view{};

void ApplyWebView() {
    const WebView& v = g_web_view;
    auto& s = Settings::values;
    s.layout_option = Settings::LayoutOption::CustomLayout;
    s.custom_top_x = static_cast<u16>(v.top[0]);
    s.custom_top_y = static_cast<u16>(v.top[1]);
    s.custom_top_width = static_cast<u16>(v.top[2]);
    s.custom_top_height = static_cast<u16>(v.top[3]);
    s.custom_bottom_x = static_cast<u16>(v.bottom[0]);
    s.custom_bottom_y = static_cast<u16>(v.bottom[1]);
    s.custom_bottom_width = static_cast<u16>(v.bottom[2]);
    s.custom_bottom_height = static_cast<u16>(v.bottom[3]);
    s.resolution_factor = static_cast<u32>(v.scale);
}
#endif

LayoutGeometry ComputeLayoutGeometry() {
#ifdef __EMSCRIPTEN__
    if (g_web_view.width > 0) {
        ApplyWebView();
        return {static_cast<unsigned>(g_web_view.width), static_cast<unsigned>(g_web_view.height),
                true};
    }
#endif
''')
h = root / 'src/citra_libretro/emu_window/libretro_window.h'
t = h.read_text(encoding='utf-8')
if 'struct WebView' not in t:
    k = t.index('struct LayoutGeometry')
    t = t[:k] + '''#ifdef __EMSCRIPTEN__
struct WebView {
    int width, height;
    int top[4];
    int bottom[4];
    int scale;
    bool changed;
};
extern WebView g_web_view;
#endif

''' + t[k:]
    h.write_text(t, encoding='utf-8', newline='\n')

c = root / 'src/citra_libretro/citra_libretro.cpp'
sub(c, '''    // Poll microphone input from the frontend and buffer it for the emulator
''', '''#ifdef __EMSCRIPTEN__
    if (g_web_view.changed) {
        g_web_view.changed = false;
        emu_instance->emu_window->UpdateLayout();
        Core::System::GetInstance().ApplySettings();
    }
#endif

    // Poll microphone input from the frontend and buffer it for the emulator
''')

f = here / 'emu_web.cpp'
sub(f, '''// The name other players see in local multiplayer, at most 10 characters.
''', '''// Canvas size and the place of both screens on it, in canvas pixels; scale = internal resolution.
EMSCRIPTEN_KEEPALIVE void gb3ds_view(int w, int h, int tx, int ty, int tw, int th, int bx, int by,
                                     int bw, int bh, int scale) {
    g_web_view = {w, h, {tx, ty, tw, th}, {bx, by, bw, bh}, std::clamp(scale, 1, 8), true};
}

// The name other players see in local multiplayer, at most 10 characters.
''')
sub(f, '#include "citra_libretro/', '#include "citra_libretro/') if False else None
