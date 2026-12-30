# Правки ядра (список - ниже): потоки -> волокна, исключение страничного сбоя не держит волокно внутри try. python patch.py <исходники>
import sys
S = sys.argv[1]
def sub(f, a, b):
    p = S + '/' + f; s = open(p, encoding='latin-1').read()
    if b in s: return
    assert s.count(a) == 1, (f, a[:60], s.count(a)); open(p, 'w', encoding='latin-1', newline='\n').write(s.replace(a, b))
sub('include/dbp_threads.h', '#define DBP_STACK_SIZE (2*1024*1024) //2 MB', '''#define DBP_STACK_SIZE (2*1024*1024) //2 MB
#ifdef __EMSCRIPTEN__
// Toolster: no threads in the browser build. The DOS side runs in a fiber, a semaphore that is not signalled hands control to the other side.
#include <stddef.h>
void DBP_FiberStart(void* (*func)(void*), void* p);
void DBP_FiberSwitch();
#define THREAD_CC
struct Thread { typedef void* RET_t; typedef RET_t (THREAD_CC *FUNC_t)(void*); static void StartDetached(FUNC_t f, void* p = NULL) { DBP_FiberStart(f, p); } };
struct Mutex { __inline void Lock() {} __inline void Unlock() {} };
struct Semaphore { __inline Semaphore() : v(0) {} __inline void Post() { v = 1; } __inline void Wait() { while (!v) DBP_FiberSwitch(); v = 0; } private:volatile int v;Semaphore(const Semaphore&);Semaphore& operator=(const Semaphore&);};
#else''')
p = S + '/include/dbp_threads.h'; s = open(p, encoding='latin-1').read()
if '#endif // __EMSCRIPTEN__' not in s: open(p, 'w', encoding='latin-1', newline='\n').write(s.rstrip() + '\n#endif // __EMSCRIPTEN__\n')
sub('src/dosbox.cpp', 'static Bitu Normal_Loop(void) {\n', '''#ifdef __EMSCRIPTEN__
// Toolster: a fiber cannot be suspended inside a try block, so only the CPU core itself is guarded (guarded_core.cpp) and never suspends.
enum { CORE_PAGE_FAULT = -0x7FFFFFF0 };
extern Bitu core_fault_code;
extern Bits (*volatile Guarded_Core)(void);
#endif
static Bitu Normal_Loop(void) {
''')
sub('src/dosbox.cpp', '			ret = (*cpudecoder)();\n			if (GCC_UNLIKELY(ret<0)) return 1;\n			if (ret>0) {\n				if (GCC_UNLIKELY(ret >= CB_MAX)) return 0;\n				paging_prevent', '''#ifdef __EMSCRIPTEN__
			ret = Guarded_Core();
			if (GCC_UNLIKELY(ret == CORE_PAGE_FAULT)) {
				paging_prevent_exception_jump = true;
				CPU_Exception(EXCEPTION_PF, core_fault_code);
				paging_prevent_exception_jump = false;
				continue;
			}
#else
			ret = (*cpudecoder)();
#endif
			if (GCC_UNLIKELY(ret<0)) return 1;
			if (ret>0) {
				if (GCC_UNLIKELY(ret >= CB_MAX)) return 0;
				paging_prevent''')
sub('src/dosbox.cpp', '	PAGE_FAULT_TRY\n	Bitu ret;', '#ifndef __EMSCRIPTEN__\n	PAGE_FAULT_TRY\n#endif\n	Bitu ret;')
sub('src/dosbox.cpp', '	} while (!ret);\n	PAGE_FAULT_CATCH\n', '	} while (!ret);\n#ifndef __EMSCRIPTEN__\n	PAGE_FAULT_CATCH\n#endif\n')
sub('dosbox_pure_libretro.cpp', '	if (!render.src.fps || !render.src.width) return;\n', '''	#ifdef __EMSCRIPTEN__
	return; // Toolster: files are in memory, nothing is slow enough to suspend the DOS fiber in the middle of a drive call
	#endif
	if (!render.src.fps || !render.src.width) return;
''')
sub('dosbox_pure_run.h', "		const char* cpath = (autostrlen ? NULL : strrchr(dbp_content_path.c_str(), '#'));\n", '''		#ifdef __EMSCRIPTEN__
		extern std::string toolster_run; // Toolster: the program chosen on the page; the '#' suffix of the path cannot name a file in a subfolder
		if (!toolster_run.empty() && toolster_run.size() < sizeof(buf)) autostrlen = (Bit16u)sprintf(buf, "%s", toolster_run.c_str());
		#endif
		const char* cpath = (autostrlen ? NULL : strrchr(dbp_content_path.c_str(), '#'));
''')
# Синтезаторы, которым нужны прошивки Roland: раздавать их нельзя, посетителю они не помогут
sub('include/config.h', '#define C_DBP_SUPPORT_MIDI_MT32\n#define C_DBP_SUPPORT_MIDI_SC55\n', '#ifndef __EMSCRIPTEN__\n#define C_DBP_SUPPORT_MIDI_MT32\n#define C_DBP_SUPPORT_MIDI_SC55\n#endif\n')
sub('src/gui/midi.cpp', 'if (midi.handler != &Midi_tsf && midi.handler != &Midi_mt32 && midi.handler != &Midi_sc55)', 'if (midi.handler != &Midi_tsf)')
# Надписи на экране DOS: посетителю - DOS, а не название движка (оно в лицензиях)
sub('src/shell/shell.cpp', 'MSG_Add("SHELL_STARTUP_SUB","\\n\\n\\033[32;1mDOSBox %s Command Shell\\033[0m\\n\\n");', 'MSG_Add("SHELL_STARTUP_SUB","\\n");')
sub('src/shell/shell.cpp', '"DOSBox version %s. Reported DOS version %d.%02d.\\n"', '"%.0sDOS version %d.%02d\\n"')
sub('dosbox_pure_osd.h', '"DOSBOX PURE START MENU"', '"START MENU"')
sub('src/dos/drives.h', '\tstruct unionDriveImpl* impl;\n', '\tstruct unionDriveImpl* impl;\n\tfriend void DBP_FlushSave(DOS_Drive* drive);\n')
# Записать файлы игры сейчас, а не через секунду с лишним: перед перезапуском и скачиванием
p = S + '/src/dos/drive_union.cpp'; s = open(p, encoding='latin-1').read()
if 'DBP_FlushSave' not in s: open(p, 'w', encoding='latin-1', newline='\n').write(s.rstrip() + '''

#ifdef __EMSCRIPTEN__
void DBP_FlushSave(DOS_Drive* drive) // Toolster: write the pending files now
{
	unionDrive* u = dynamic_cast<unionDrive*>(drive);
	if (!u || !u->impl->dirty || u->impl->save_file.empty()) return;
	PIC_RemoveSpecificEvents(unionDriveImpl::WriteSaveFile, (Bitu)u->impl);
	unionDriveImpl::WriteSaveFile((Bitu)u->impl);
}
#endif
''')
print('правки на месте')
