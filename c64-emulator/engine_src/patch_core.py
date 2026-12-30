# Правки ядра для работы без потоков: кадр считает страница, а не отдельный поток.  python patch_core.py <VCCore>
import sys, io, os
R = sys.argv[1]
def sub(f, a, b):
    p = os.path.join(R, f); s = io.open(p, encoding='utf-8', newline='').read()
    if '\r\n' in s: a, b = a.replace('\n', '\r\n'), b.replace('\n', '\r\n')
    if b in s: return
    assert s.count(a) == 1, (f, a, s.count(a))
    io.open(p, 'w', encoding='utf-8', newline='').write(s.replace(a, b))
sub('corelib/Thread.h', 'bool isLaunched() const { return thread.joinable(); }', 'bool isLaunched() const { return isInitialized(); }  // toolster: no threads')
sub('corelib/Thread.h', 'bool isEmulatorThread() const { return std::this_thread::get_id() == thread.get_id(); }', 'bool isEmulatorThread() const { return true; }  // toolster: no threads')
sub('corelib/Thread.h', 'bool isUserThread() const { return std::this_thread::get_id() != thread.get_id(); }', 'bool isUserThread() const { return true; }  // toolster: no threads')
sub('corelib/Thread.cpp', 'thread = std::thread(&Thread::runLoop, this);', 'initialize();  // toolster: no threads')
sub('Infrastructure/Emulator.h', 'public:\n\n    Emulator();', 'public:\n\n    // toolster: computes one frame on the calling thread\n    bool stepFrame();\n\n    Emulator();')
sub('Infrastructure/Emulator.cpp', '    // Refuse to wait if the command would never be carried out\n    if (isEmulatorThread()) {', '    // toolster: no threads, the command is carried out right here\n    { auto done = send(cmd, str); update(); done.get(); return; }\n\n    if (isEmulatorThread()) {')
sub('Infrastructure/Emulator.cpp', 'void\nEmulator::call(const std::function', 'bool\nEmulator::stepFrame()\n{\n    update();\n    if (!isRunning()) return false;\n    try { computeFrame(); } catch (StateChangeException &exc) { switchState((ExecState)exc.payload); return false; }\n    return true;\n}\n\nvoid\nEmulator::call(const std::function')
sub('vcconfig.h', 'RUN_AHEAD_FRAMES   = 7;', 'RUN_AHEAD_FRAMES   = 0;')
