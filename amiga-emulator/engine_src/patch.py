# Правки ядра PUAE для браузера (без потоков): python patch.py <puae>. Повторный запуск безопасен.
import sys, io; sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding="utf-8")
S = sys.argv[1].rstrip('/\\') + '/'
def fix(f, pairs):
    p = S + f; t = io.open(p, encoding='latin-1', newline='').read(); crlf = '\r\n' in t; t = t.replace('\r\n', '\n')
    for a, b in pairs:
        if b in t: continue
        assert t.count(a) == 1, (f, t.count(a), a[:80]); t = t.replace(a, b)
    io.open(p, 'w', encoding='latin-1', newline='').write(t.replace('\n', '\r\n') if crlf else t)
# 1. Семафоры пустые: поток один, ждать некого
fix('retrodep/threaddep/thread.h', [('#else /* WIN32 */\n\n#ifdef WIIU\n', '''#elif defined(__EMSCRIPTEN__)
/* toolster: one thread, services are called directly */
typedef struct { void *sem; } uae_sem_t;
typedef int uae_thread_id;
#define BAD_THREAD 0
STATIC_INLINE void uae_sem_init (uae_sem_t *s, int a, unsigned int b) { s->sem = s; }
STATIC_INLINE void uae_sem_destroy (uae_sem_t *s) { s->sem = 0; }
STATIC_INLINE void uae_sem_post (uae_sem_t *s) {}
STATIC_INLINE void uae_sem_unpost (uae_sem_t *s) {}
STATIC_INLINE void uae_sem_wait (uae_sem_t *s) {}
STATIC_INLINE int uae_sem_trywait_delay (uae_sem_t *s, int ms) { return 0; }
STATIC_INLINE int uae_sem_trywait (uae_sem_t *s) { return 0; }
STATIC_INLINE int uae_sem_getvalue (uae_sem_t *s, int *v) { *v = 1; return 0; }
#include "commpipe.h"
STATIC_INLINE int uae_start_thread (const char *name, void (*f)(void *), void *arg, uae_thread_id *t) { return 0; }
STATIC_INLINE int uae_start_thread_fast (void (*f)(void *), void *arg, uae_thread_id *t) { return 0; }
STATIC_INLINE int uae_wait_thread (uae_thread_id t) { return 0; }
STATIC_INLINE void uae_kill_thread (uae_thread_id *t) {}
STATIC_INLINE uae_thread_id uae_thread_get_id (void) { return 1; }
STATIC_INLINE void uae_end_thread (uae_thread_id *t) {}
STATIC_INLINE void uae_set_thread_priority (uae_thread_id *t, int pri) {}

#else /* WIN32 */

#ifdef WIIU
''')])
# 2. Жёсткий диск: запрос выполняется сразу
fix('sources/src/hardfile.c', [
 ('	uae_start_thread (_T("hardfile"), hardfile_thread, hfpd, NULL);\n', '	hfpd->thread_running = 1; /* toolster: no thread */\n'),
 ('		write_comm_pipe_u32(&hfpd->requests, 0, 1);\n', '		write_comm_pipe_u32(&hfpd->requests, 0, 1);\n		hardfile_thread(hfpd);\n'),
 ('		write_comm_pipe_u32(&hfpd->requests, request, 1);\n', '		write_comm_pipe_u32(&hfpd->requests, request, 1);\n		hardfile_thread(hfpd);\n'),
 ('	uae_set_thread_priority (NULL, 1);\n	hfpd->thread_running = 1;\n	uae_sem_post (&hfpd->sync_sem);\n	for (;;) {\n', '	while (comm_pipe_has_data(&hfpd->requests)) {\n')])
fix('sources/src/ide.c', [
 ('	write_comm_pipe_u32 (&ide->its->requests, ide->num, 1);\n', '	do_process_rw_command (ide); /* toolster: no thread */\n'),
 ('	write_comm_pipe_u32 (&ide->its->requests, ide->num | 0x8000, 1);\n', '	do_process_packet_command (ide);\n'),
 ('static void process_rw_command (struct ide_hdf *ide)\n{', 'static void do_process_rw_command (struct ide_hdf *ide);\nstatic void do_process_packet_command (struct ide_hdf *ide);\nstatic void process_rw_command (struct ide_hdf *ide)\n{'),
 ('		init_comm_pipe (&its->requests, 100, 1);\n		uae_start_thread (_T("ide"), ide_thread, its, NULL);\n', ''),
 ('		write_comm_pipe_u32 (&its->requests, 0xffffffff, 1);\n		while(its->state == 0)\n			sleep_millis (10);\n', '')])
# 3. Заглушки с другими типами, чем в заголовках: WebAssembly такой вызов останавливает
fix('sources/src/misc.c', [('void x86_update_sound(double clk) {}', 'void x86_update_sound(float clk) {}'), ('bool inprec_realtime (bool stopstart) { return false; }', 'bool inprec_realtime (void) { return false; }')])
fix('sources/src/sndboard.c', [('void update_sndboard_sound (double clk) {}', 'void update_sndboard_sound (float clk) {}')])
fix('retrodep/stubs/inputrecord.c', [('void inprec_recorddebug_cpu (int mode)', 'void inprec_recorddebug_cpu (int mode, uae_u16 data)'), ('void inprec_playdebug_cpu (int mode)', 'void inprec_playdebug_cpu (int mode, uae_u16 data)')])
# 4. В ядро вложены файлы AmigaOS (авторские права Commodore) для WHDLoad: раздавать их нельзя, вместо архива пустышка, запуск .lha выключен
for f, n in (('WHDLoad_files.zip.c', 'whdload_WHDLoad_files_zip'), ('WHDLoad_prefs.gz.c', 'whdload_WHDLoad_prefs_gz')): open(S + 'retrodep/' + f, 'w').write('unsigned char %s[] = { 0 };\nunsigned int %s_len = 0;\n' % (n, n))
fix('libretro/libretro-core.c', [('uint8_t opt_use_whdload = 1;', 'uint8_t opt_use_whdload = 0;')])
# 5. Прошивка AROS: свежая вместо встроенной 2022 года. Дополнительная часть (E00000), за ней основная (F80000), вместе 1 МБ в gzip
import os, gzip
if len(sys.argv) > 2:
    b = open(sys.argv[2], 'rb').read() + open(sys.argv[3], 'rb').read(); assert len(b) == 1048576; z = gzip.compress(b, 9, mtime=0)
    open(S + 'sources/src/aros.rom.c', 'w').write('unsigned char arosrom[] = {' + ','.join(map(str, z)) + '};\nunsigned int arosrom_len = %d;\n' % len(z)); print('AROS', len(z))
print('правки на месте')
