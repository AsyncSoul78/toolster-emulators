/* Access to the insides of the core: this file replaces src/libretro.c in the build and includes it whole. */
#include "src/libretro.c"
#include <tape.h>
#include <timer/timer.h>
#include <z80/z80.h>
#include <memory_pages.h>
#include <event.h>
#include <compat.h>
#include <display.h>
#include <peripherals/joystick.h>

static uint16_t index_palette[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

int zx_start(void)
{
   palette = index_palette;                         /* the picture keeps colour numbers, the wrapper paints them */
   if (!retro_load_game(NULL)) return 0;
   settings_current.joy_kempston = 1;
   settings_current.joystick_1_output = 2;
   periph_update();
   return 1;
}
int zx_identify(const char *path, const unsigned char *data, size_t size)
{
   libspectrum_id_t type; libspectrum_class_t cls;
   if (libspectrum_identify_file(&type, path, data, size) || type == LIBSPECTRUM_ID_UNKNOWN) return 0;
   if (libspectrum_identify_class(&cls, type)) return 0;
   return cls == LIBSPECTRUM_CLASS_TAPE ? 1 : cls == LIBSPECTRUM_CLASS_SNAPSHOT ? 2 : cls == LIBSPECTRUM_CLASS_DISK_TRDOS ? 3 :
          cls == LIBSPECTRUM_CLASS_DISK_PLUS3 || cls == LIBSPECTRUM_CLASS_DISK_GENERIC ? 4 : 9;
}
int zx_open(const char *path, int run, int tracks)
{
   libspectrum_id_t type;
   int error;
   if (tracks > 40) { settings_current.drive_plus3a_type = utils_safe_strdup("Double-sided 80 track"); specplus3_765_reset(); }
   fuse_emulation_pause();
   error = utils_open_file(path, run, &type);
   display_refresh_all();
   fuse_emulation_unpause();
   return error == 0;
}
int zx_fast(void) { return settings_current.fastload && timer_fastloading_active(); }
int zx_tape(void) { return tape_is_playing(); }
int zx_tape_block(void) { return tape_present() ? tape_get_current_block() : -1; }
void zx_tape_go(int n) { if (tape_present() && n >= 0) tape_select_block(n); }
void zx_tape_play(void) { if (tape_present() && !tape_is_playing()) tape_do_play(0); }
void zx_speed_tape(int on)
{
   settings_current.fastload = settings_current.accelerate_loader = settings_current.tape_traps = settings_current.slt_traps = on;
}
int zx_machine(void) { return machine_current->machine; }
int zx_60hz(void) { return machine_id_is_60hz(machine_current->machine); }
double zx_rate(void) { return (double) machine_current->timings.processor_speed / machine_current->timings.tstates_per_frame; }
unsigned zx_line(void) { return hard_width; }
const uint16_t *zx_picture(void) { return image_buffer + first_pixel; }
void zx_key(int key, int down) { if (down) keyboard_press(key); else keyboard_release(key); }
void zx_stick(int button, int down) { joystick_press(0, button, down); }
int zx_peek(int a) { return readbyte_internal(a); }

/* One frame of the machine. While a tape is loading fast there is no sound, so the end of the frame is told by the picture. */
void zx_frame(void)
{
   int guard = 10000;
   if (periph_needs_update) { periph_needs_update = periph_needs_reset = 0; periph_update(); }
   if (!sound_enabled) sound_unpause();
   total_time_ms += 1000.0 / zx_rate();
   show_frame = some_audio = 0;
   do { z80_do_opcodes(); event_do_events(); } while (!some_audio && !(show_frame && !sound_enabled) && --guard > 0);
}
